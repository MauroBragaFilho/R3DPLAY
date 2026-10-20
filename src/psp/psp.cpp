/**
 * @file src/psp/psp.cpp
 * @brief R3D PLAY / PSP: cola com o Sunshine (fase P1: quadro de teste; captura real na fase P2).
 */
#include "psp.h"

#include <atomic>
#include <thread>

#include "pad_mapper.h"
#include "psp_server.h"
#include "src/platform/common.h"
#include "src/config.h"
#include "src/globals.h"
#include "src/logging.h"
#include "test_pattern.h"

#ifdef _WIN32
  #include <memory>

  #include "audio_wasapi.h"
  #include "capture_dxgi.h"
#endif

using namespace std::literals;

namespace r3d::psp {
  namespace {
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
  }  // namespace

  void start() {
    if (!config::sunshine.psp_stream) {
      BOOST_LOG(info) << "PSP: streaming para o PSP desligado (psp_stream = disabled)"sv;
      return;
    }

    options_t opt;
    opt.port = config::sunshine.psp_port;
    opt.pin = config::sunshine.psp_pin;
    opt.max_kbps = config::sunshine.psp_max_kbps;
    opt.log = [](const std::string &s) {
      BOOST_LOG(info) << "PSP: "sv << s;
    };

    server_t server {opt};
#ifdef _WIN32
    // P2: captura do desktop (DXGI + mipmaps na GPU). Se não abrir (sem acesso à tela), cai no quadro de teste.
    auto cap = std::make_shared<desktop_capture_t>();
    auto warned = std::make_shared<bool>(false);
    server.set_video_source([cap, warned](const frame_ctx_t &ctx, std::vector<std::uint8_t> &rgb) {
      if (!cap->width() && !cap->open()) {
        if (!*warned) {
          BOOST_LOG(warning) << "PSP: captura do desktop indisponivel ("sv << cap->error() << "); usando o quadro de teste"sv;
          *warned = true;
        }
        return test_pattern(ctx, rgb);
      }
      bool changed = false;
      return cap->grab(ctx.w, ctx.h, rgb, changed, 8);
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
    server.set_session_hook([bridge](bool started) {
      if (started) {
        bridge->start();
      } else {
        bridge->stop();
      }
    });
    server.set_input_sink([bridge](const input_t &in) {
      bridge->apply(in);
    });

    std::atomic<bool> stop {false};
    auto shutdown_event = mail::man->event<bool>(mail::shutdown);
    std::thread waiter {[&]() {
      shutdown_event->view();
      stop = true;
    }};
    server.run(stop);
    waiter.join();
  }
}  // namespace r3d::psp
