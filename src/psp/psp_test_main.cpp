/**
 * @file src/psp/psp_test_main.cpp
 * @brief R3D PLAY / PSP: executável de teste do servidor (fase P1), sem Sunshine: serve o quadro de teste.
 *        Uso: r3d_psp_test [--port 48100] [--bind 0.0.0.0] [--pin 0000] [--seconds N]
 */
#include <atomic>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <thread>
#include <vector>

#include "psp_server.h"
#include "test_pattern.h"
#include "jpeg_encoder.h"
#ifdef _WIN32
  #include "capture_dxgi.h"
#endif

int main(int argc, char **argv) {
  r3d::psp::options_t opt;
  int seconds = 0, bench = 0;
  bool desktop = false;
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--port") && i + 1 < argc) {
      opt.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
    } else if (!std::strcmp(argv[i], "--pin") && i + 1 < argc) {
      opt.pin = argv[++i];
    } else if (!std::strcmp(argv[i], "--bind") && i + 1 < argc) {
      opt.bind_address = argv[++i];
    } else if (!std::strcmp(argv[i], "--source") && i + 1 < argc) {
      desktop = !std::strcmp(argv[++i], "desktop");
    } else if (!std::strcmp(argv[i], "--bench") && i + 1 < argc) {
      bench = std::atoi(argv[++i]);
    } else if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) {
      seconds = std::atoi(argv[++i]);
    }
  }
  opt.log = [](const std::string &s) {
    std::cout << s << std::endl;
  };
#ifdef _WIN32
  r3d::psp::desktop_capture_t cap;
  if (bench > 0) {
    // Mede captura + reducao + JPEG sem rede e SEM gravar/mostrar a imagem (so numeros).
    if (!cap.open()) {
      std::cout << "captura indisponivel: " << cap.error() << std::endl;
      return 1;
    }
    std::vector<std::uint8_t> rgb;
    double t_grab = 0, t_jpg = 0, bytes = 0, luma = 0;
    int frames = 0, changed_n = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < bench; i++) {
      bool changed = false;
      auto a = std::chrono::steady_clock::now();
      if (!cap.grab(480, 272, rgb, changed, 33)) {
        continue;
      }
      auto b = std::chrono::steady_clock::now();
      auto jpg = r3d::psp::encode_jpeg(rgb.data(), 480, 272, 50);
      auto c = std::chrono::steady_clock::now();
      t_grab += std::chrono::duration<double, std::milli>(b - a).count();
      t_jpg += std::chrono::duration<double, std::milli>(c - b).count();
      bytes += static_cast<double>(jpg.size());
      changed_n += changed ? 1 : 0;
      for (std::size_t k = 0; k < rgb.size(); k += 97 * 3) {
        luma += rgb[k] * 0.3 + rgb[k + 1] * 0.59 + rgb[k + 2] * 0.11;
      }
      frames++;
    }
    double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    double tm[3];
    cap.timings(tm);
    std::cout << "tela " << cap.width() << "x" << cap.height() << ": " << frames << " quadros em " << total << " s (" << frames / total << " fps), " << changed_n << " com mudanca" << std::endl;
    std::cout << "  captura+reducao medio " << t_grab / std::max(1, frames) << " ms (aquisicao " << tm[0] << ", GPU " << tm[1] << ", CPU " << tm[2] << ")" << std::endl;
    std::cout << "  jpeg medio " << t_jpg / std::max(1, frames) << " ms, " << bytes / std::max(1, frames) << " bytes/quadro (q=50)" << std::endl;
    std::cout << "  luminancia media amostrada " << luma / std::max(1.0, frames * (480.0 * 272 * 3 / (97 * 3))) << std::endl;
    return 0;
  }
#endif
  r3d::psp::server_t srv(opt);
#ifdef _WIN32
  if (desktop) {
    srv.set_video_source([&](const r3d::psp::frame_ctx_t &c, std::vector<std::uint8_t> &rgb) {
      if (cap.error().empty() && !cap.width() && !cap.open()) {
        return false;
      }
      bool changed;
      return cap.grab(c.w, c.h, rgb, changed, 8);
    });
  } else
#endif
  {
    srv.set_video_source(r3d::psp::test_pattern);
  }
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
