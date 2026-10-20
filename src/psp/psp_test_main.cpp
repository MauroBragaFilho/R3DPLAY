/**
 * @file src/psp/psp_test_main.cpp
 * @brief R3D PLAY / PSP: executável de teste do servidor (fase P1), sem Sunshine: serve o quadro de teste.
 *        Uso: r3d_psp_test [--port 48100] [--bind 0.0.0.0] [--pin 0000] [--seconds N]
 */
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>

#include "psp_server.h"
#include "test_pattern.h"

int main(int argc, char **argv) {
  r3d::psp::options_t opt;
  int seconds = 0;
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--port") && i + 1 < argc) {
      opt.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
    } else if (!std::strcmp(argv[i], "--pin") && i + 1 < argc) {
      opt.pin = argv[++i];
    } else if (!std::strcmp(argv[i], "--bind") && i + 1 < argc) {
      opt.bind_address = argv[++i];
    } else if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) {
      seconds = std::atoi(argv[++i]);
    }
  }
  opt.log = [](const std::string &s) {
    std::cout << s << std::endl;
  };
  r3d::psp::server_t srv(opt);
  srv.set_video_source(r3d::psp::test_pattern);
  if (!srv.open()) {
    return 1;
  }
  std::atomic<bool> stop {false};
  std::thread killer;
  if (seconds > 0) {
    killer = std::thread([&] {
      std::this_thread::sleep_for(std::chrono::seconds(seconds));
      stop = true;
    });
  }
  srv.run(stop);
  if (killer.joinable()) {
    killer.join();
  }
  return 0;
}
