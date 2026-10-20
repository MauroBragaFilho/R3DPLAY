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
    server.set_video_source(test_pattern);  // P1; a captura do desktop (P2) substitui esta fonte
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
