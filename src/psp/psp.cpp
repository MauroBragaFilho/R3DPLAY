/**
 * @file src/psp/psp.cpp
 * @brief R3D PLAY / PSP: cola com o Sunshine (fase P1: quadro de teste; captura real na fase P2).
 */
#include "psp.h"

#include <atomic>
#include <thread>

#include "psp_server.h"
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
