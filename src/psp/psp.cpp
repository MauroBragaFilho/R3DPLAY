/**
 * @file src/psp/psp.cpp
 * @brief R3D PLAY / PSP: cola com o Sunshine (fase P1: quadro de teste; captura real na fase P2).
 */
#include "psp.h"

#include <atomic>
#include <mutex>
#include <optional>
#include <thread>

#include "pad_mapper.h"
#include "psp_server.h"
#include "src/platform/common.h"
#include "src/process.h"
#include "src/config.h"
#include "src/globals.h"
#include "src/logging.h"
#include "test_pattern.h"

#ifdef _WIN32
  #include <windows.h>

  #include <memory>

  #include "audio_wasapi.h"
  #include "capture_dxgi.h"
#endif

using namespace std::literals;

namespace r3d::psp {
  namespace {
    // servidor em execução (para status_json); protegido por mutex porque o /r3d/stats roda em outra thread
    std::mutex g_srv_mtx;
    server_t *g_srv = nullptr;

    /**
     * Ponte de entrada: aplica o que o PSP envia na camada de entrada virtual do R3D PLAY (a mesma do Moonlight:
     * ViGEm via platf::gamepad_update; mouse via platf::move_mouse). Usa o último slot de controle para não colidir
     * com os do Moonlight. O PSP não tem vibração: a fila de retorno é criada e simplesmente ignorada.
     */
    struct input_bridge_t {
      static constexpr int SLOT = platf::MAX_GAMEPADS - 1;
      platf::input_t input;
      std::shared_ptr<safe::mail_raw_t> mail;
      platf::feedback_queue_t feedback;
      pad_mapper_t mapper;
      bool pad_ok = false, was_mouse = false;
      std::uint8_t mouse_btn = 0;

      void neutral() {
        if (pad_ok) {
          platf::gamepad_update(input, SLOT, platf::gamepad_state_t {});
        }
      }

      void release_mouse() {
        static const int ids[3] = {1, 3, 2};  // bits: esquerdo, direito, meio -> BUTTON_LEFT/RIGHT/MIDDLE do Moonlight
        for (int i = 0; i < 3; i++) {
          if (mouse_btn & (1 << i)) {
            platf::button_mouse(input, ids[i], true);
          }
        }
        mouse_btn = 0;
      }

      void start() {
        mapper.reset();
        was_mouse = false;
        mouse_btn = 0;
        input = platf::input();
        mail = std::make_shared<safe::mail_raw_t>();
        feedback = mail->queue<platf::gamepad_feedback_msg_t>(mail::gamepad_feedback);
        pad_ok = platf::alloc_gamepad(input, {SLOT, 0}, {}, feedback) == 0;
        if (!pad_ok) {
          BOOST_LOG(warning) << "PSP: nao foi possivel criar o controle virtual (driver ViGEm instalado?)"sv;
        } else {
          BOOST_LOG(info) << "PSP: controle virtual criado (slot "sv << SLOT << ")"sv;
        }
      }

      void stop() {
        if (!input) {
          return;
        }
        release_mouse();
        neutral();
        if (pad_ok) {
          platf::free_gamepad(input, SLOT);
          pad_ok = false;
        }
        input = platf::input_t {};
        feedback = {};
        mail.reset();
      }

      void apply(const input_t &in) {
        if (!input) {
          return;
        }
        auto o = mapper.update(in, std::chrono::steady_clock::now());
        if (o.mouse_mode != was_mouse) {  // trocou de modo: solta tudo do modo anterior
          release_mouse();
          neutral();
          was_mouse = o.mouse_mode;
          BOOST_LOG(info) << "PSP: modo "sv << (o.mouse_mode ? "mouse"sv : "controle"sv);
        }
        if (o.mouse_mode) {
          if (o.mouse_dx || o.mouse_dy) {
            platf::move_mouse(input, o.mouse_dx, o.mouse_dy);
          }
          static const int ids[3] = {1, 3, 2};
          for (int i = 0; i < 3; i++) {
            bool now = o.mouse_buttons & (1 << i), before = mouse_btn & (1 << i);
            if (now != before) {
              platf::button_mouse(input, ids[i], !now);
            }
          }
          mouse_btn = o.mouse_buttons;
          if (o.scroll) {
            platf::scroll(input, o.scroll * 120);
          }
        } else if (pad_ok) {
          platf::gamepad_state_t st {};
          st.buttonFlags = o.flags;
          st.lt = o.lt;
          st.rt = o.rt;
          st.lsX = o.lsx;
          st.lsY = o.lsy;
          st.rsX = o.rsx;
          st.rsY = o.rsy;
          platf::gamepad_update(input, SLOT, st);
        }
      }
    };
    /**
     * Apps/jogos do PC: usa a MESMA lista e o MESMO caminho de execução do Moonlight (proc::proc). O id enviado ao PSP é o `id`
     * numérico do app no R3D PLAY (estável mesmo se a lista for editada). O PSP nunca manda comandos, só o id; ao fim da sessão
     * só é fechado o app que o próprio PSP abriu.
     */
    struct app_bridge_t {
      std::mutex mtx;  ///< serializa launch/encerramento do PSP (as chamadas vêm da thread do servidor e de um worker)
      bool started_by_psp = false;
      int app_id = 0;
      std::thread closer;

      ~app_bridge_t() {
        if (closer.joinable()) {
          closer.join();
        }
      }

      std::vector<app_entry_t> list() {
        std::vector<app_entry_t> out;
        for (const auto &a : proc::proc.get_apps()) {
          if (a.uuid == REMOTE_INPUT_UUID || a.uuid == TERMINATE_APP_UUID || a.uuid == VIRTUAL_DISPLAY_UUID) {
            continue;  // entradas técnicas do Moonlight
          }
          std::uint32_t id = 0;
          try {
            id = static_cast<std::uint32_t>(std::stoul(a.id));
          } catch (...) {
            continue;
          }
          if (id) {
            out.push_back({id, a.name});
          }
        }
        return out;
      }

      int launch(std::uint32_t id) {
        std::lock_guard<std::mutex> lk(mtx);
        if (closer.joinable()) {
          closer.join();  // um fechamento anterior ainda em andamento termina antes de abrir outro
        }
        std::optional<proc::ctx_t> found;  // cópia: a lista pode ser recarregada por outra thread durante o execute
        for (const auto &a : proc::proc.get_apps()) {
          if (a.uuid == REMOTE_INPUT_UUID || a.uuid == TERMINATE_APP_UUID || a.uuid == VIRTUAL_DISPLAY_UUID) {
            continue;
          }
          try {
            if (static_cast<std::uint32_t>(std::stoul(a.id)) == id) {
              found = a;
              break;
            }
          } catch (...) {}
        }
        if (!found) {
          return 4;  // app desconhecido
        }
        int running = proc::proc.running();
        if (running == static_cast<int>(id)) {
          BOOST_LOG(info) << "PSP: app ["sv << found->name << "] ja esta em execucao; so transmitindo"sv;
          return 0;  // não é nosso: não será fechado ao sair
        }
        if (running != 0 && running != proc::input_only_app_id) {
          BOOST_LOG(warning) << "PSP: outro app esta em execucao ("sv << running << "); recusando ["sv << found->name << "]"sv;
          return 3;
        }
        // Sessão de lançamento sintética (sem RTSP/criptografia): só o necessário para o proc_t::execute
        auto ls = std::make_shared<rtsp_stream::launch_session_t>();
        static std::uint32_t counter = 0x50530000;
        ls->id = ++counter;
        ls->host_audio = true;  // o som continua tocando no PC (o PSP capta por loopback)
        ls->device_name = "PSP";
        ls->unique_id = "00000000-5053-5000-8000-000000000001";
        ls->surround_info = 196610;  // estéreo
        ls->scale_factor = 100;
        ls->fps = 60000;
        ls->width = 1920;
        ls->height = 1080;
  #ifdef _WIN32
        if (int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN); w > 0 && h > 0) {
          ls->width = w;
          ls->height = h;
        }
  #endif
        BOOST_LOG(info) << "PSP: abrindo o app ["sv << found->name << "] (id "sv << id << ")"sv;
        int err = proc::proc.execute(*found, ls);
        if (err) {
          BOOST_LOG(error) << "PSP: falha ao iniciar o app ["sv << found->name << "] (erro "sv << err << ")"sv;
          return 5;
        }
        started_by_psp = true;
        app_id = static_cast<int>(id);
        return 0;
      }

      void session_ended() {
        std::lock_guard<std::mutex> lk(mtx);
        if (!started_by_psp) {
          return;
        }
        started_by_psp = false;
        const int mine = app_id;
        app_id = 0;
        if (rtsp_stream::session_count() > 0) {
          BOOST_LOG(info) << "PSP: sessao encerrada, mas ha uma sessao do Moonlight ativa; o app continua aberto"sv;
          return;
        }
        BOOST_LOG(info) << "PSP: sessao encerrada; fechando o app aberto pelo PSP"sv;
        if (closer.joinable()) {
          closer.join();
        }
        closer = std::thread([mine] {
          if (proc::proc.running() == mine) {  // só se ainda for o app que o PSP abriu
            proc::proc.terminate();  // pode levar alguns segundos (exit-timeout do app): fora da thread do servidor
          }
        });
      }
    };
  }  // namespace

  void start() {
    if (!config::sunshine.psp_stream) {
      BOOST_LOG(info) << "PSP: streaming para o PSP desligado (psp_stream = disabled)"sv;
      return;
    }

    options_t opt;
    opt.port = config::sunshine.psp_port;
    opt.bind_address = config::sunshine.psp_bind;
    opt.pin = config::sunshine.psp_pin;
    opt.max_kbps = config::sunshine.psp_max_kbps;
    opt.log = [](const std::string &s) {
      BOOST_LOG(info) << "PSP: "sv << s;
    };

    server_t server {opt};
#ifdef _WIN32
    // P2: captura do desktop (DXGI + mipmaps na GPU). Se não abrir (sem acesso à tela), cai no quadro de teste.
    auto cap = std::make_shared<desktop_capture_t>();
    auto retry_at = std::make_shared<std::chrono::steady_clock::time_point>();
    auto failing = std::make_shared<bool>(false);
    server.set_video_source([cap, retry_at, failing](const frame_ctx_t &ctx, std::vector<std::uint8_t> &rgb) {
      auto now = std::chrono::steady_clock::now();
      if (!cap->width()) {
        if (now < *retry_at || !cap->open()) {
          if (now >= *retry_at) {  // a abertura acabou de falhar: tenta de novo em 5 s (e não a cada quadro)
            *retry_at = now + 5s;
            BOOST_LOG(warning) << "PSP: captura do desktop indisponivel ("sv << cap->error() << "); usando o quadro de teste e tentando de novo em 5 s"sv;
          }
          return test_pattern(ctx, rgb);
        }
        *failing = false;
      }
      bool changed = false;
      if (cap->grab(ctx.w, ctx.h, rgb, changed, 8)) {
        *failing = false;
        return true;
      }
      if (!*failing) {  // tela bloqueada/UAC/troca de modo: a duplicação é refeita sozinha; mostra o quadro de teste enquanto isso
        *failing = true;
        BOOST_LOG(warning) << "PSP: captura do desktop falhou ("sv << cap->error() << "); tentando de novo"sv;
      }
      return test_pattern(ctx, rgb);
    });
    // P3: áudio do sistema (WASAPI loopback -> 24 kHz estéreo -> ADPCM). Sem dispositivo, o PSP recebe só vídeo.
    auto audio = std::make_shared<audio_capture_t>();
    if (audio->start()) {
      BOOST_LOG(info) << "PSP: audio do sistema: "sv << audio->format_text();
      server.set_audio_source([audio](std::uint8_t *blk) {
        return audio->pop_block(blk);
      });
    } else {
      BOOST_LOG(warning) << "PSP: audio do sistema indisponivel ("sv << audio->error() << "); transmitindo so video"sv;
    }
#else
    server.set_video_source(test_pattern);
#endif
    if (!server.open()) {
      return;
    }

    // P4: botões do PSP -> controle virtual / mouse (camada de entrada do R3D PLAY)
    auto bridge = std::make_shared<input_bridge_t>();
    auto apps = std::make_shared<app_bridge_t>();
    server.set_app_provider(
      [apps]() {
        return apps->list();
      },
      [apps](std::uint32_t id) {
        return apps->launch(id);
      }
    );
    server.set_session_hook([bridge, apps](bool started) {
      if (started) {
        bridge->start();
      } else {
        bridge->stop();
        apps->session_ended();
      }
    });
    server.set_input_sink([bridge](const input_t &in) {
      bridge->apply(in);
    });

    {
      std::lock_guard<std::mutex> lk(g_srv_mtx);
      g_srv = &server;
    }
    std::atomic<bool> stop {false};
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);
    std::thread waiter {[&]() {
      shutdown_event->view();
      stop = true;
    }};
    server.run(stop);
    {
      std::lock_guard<std::mutex> lk(g_srv_mtx);
      g_srv = nullptr;
    }
    waiter.join();
  }

  nlohmann::json status_json() {
    nlohmann::json j = {
      {"enabled", config::sunshine.psp_stream},
      {"listening", false},
      {"port", config::sunshine.psp_port},
      {"connected", false},
    };
    std::lock_guard<std::mutex> lk(g_srv_mtx);
    if (g_srv) {
      auto st = g_srv->status();
      j["listening"] = st.listening;
      j["connected"] = st.client_connected;
      if (st.client_connected) {
        j["client"] = st.client_addr.substr(0, st.client_addr.rfind(':'));  // só o IP
        j["w"] = st.w;
        j["h"] = st.h;
        j["fps"] = st.fps;
        j["sent_fps"] = st.sent_fps;
        j["sent_kbps"] = st.sent_kbps;
        j["target_kbps"] = st.kbps_target;
        j["psp_fps"] = st.psp_fps;
        j["loss_permille"] = st.psp_loss_permille;
        j["rtt_ms"] = st.psp_rtt_ms;
        j["audio"] = st.audio;
      }
    }
    return j;
  }
}  // namespace r3d::psp
