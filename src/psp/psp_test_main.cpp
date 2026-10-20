/**
 * @file src/psp/psp_test_main.cpp
 * @brief R3D PLAY / PSP: executável de teste do servidor (fase P1), sem Sunshine: serve o quadro de teste.
 *        Uso: r3d_psp_test [--port 48100] [--bind 0.0.0.0] [--pin 0000] [--seconds N] [--source pattern|desktop]
 *                       [--audio tone|loopback|none] [--bench N] [--bench-audio S] [--adpcm-vector]
 */
#include <atomic>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <iostream>
#include <thread>
#include <vector>

#include "psp_server.h"
#include "test_pattern.h"
#include "adpcm.h"
#include "jpeg_encoder.h"
#ifdef _WIN32
  #include "audio_wasapi.h"
  #include "capture_dxgi.h"
#endif

int main(int argc, char **argv) {
  r3d::psp::options_t opt;
  int seconds = 0, bench = 0, bench_audio = 0;
  bool desktop = false, adpcm_vec = false;
  std::string audio_mode = "tone";
  for (int i = 1; i < argc; i++) {
    if (!std::strcmp(argv[i], "--port") && i + 1 < argc) {
      opt.port = static_cast<std::uint16_t>(std::atoi(argv[++i]));
    } else if (!std::strcmp(argv[i], "--pin") && i + 1 < argc) {
      opt.pin = argv[++i];
    } else if (!std::strcmp(argv[i], "--bind") && i + 1 < argc) {
      opt.bind_address = argv[++i];
    } else if (!std::strcmp(argv[i], "--source") && i + 1 < argc) {
      desktop = !std::strcmp(argv[++i], "desktop");
    } else if (!std::strcmp(argv[i], "--audio") && i + 1 < argc) {
      audio_mode = argv[++i];
    } else if (!std::strcmp(argv[i], "--bench-audio") && i + 1 < argc) {
      bench_audio = std::atoi(argv[++i]);
    } else if (!std::strcmp(argv[i], "--adpcm-vector")) {
      adpcm_vec = true;
    } else if (!std::strcmp(argv[i], "--bench") && i + 1 < argc) {
      bench = std::atoi(argv[++i]);
    } else if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) {
      seconds = std::atoi(argv[++i]);
    }
  }
  opt.log = [](const std::string &s) {
    std::cout << s << std::endl;
  };
  if (adpcm_vec) {
    // vetor deterministico (so inteiros) para comparar byte a byte com tools/stream_server.py
    std::int16_t sig[480];
    for (int i = 0; i < 480; i++) {
      sig[i] = static_cast<std::int16_t>(((i * 37) % 2001 - 1000) * 8);
    }
    std::uint8_t blk[244];
    r3d::psp::adpcm_encode_block(sig, blk);
    for (int i = 0; i < 244; i++) {
      std::printf("%02x", blk[i]);
    }
    std::printf("\n");
    // ida e volta: SNR do decoder sobre uma senoide
    std::int16_t in[480], back[480];
    for (int i = 0; i < 480; i++) {
      in[i] = static_cast<std::int16_t>(12000 * std::sin(2 * 3.14159265358979 * 440 * i / 24000.0));
    }
    r3d::psp::adpcm_encode_block(in, blk);
    r3d::psp::adpcm_decode_block(blk, back);
    double sig_e = 0, err_e = 0;
    for (int i = 0; i < 480; i++) {
      sig_e += double(in[i]) * in[i];
      err_e += double(in[i] - back[i]) * (in[i] - back[i]);
    }
    std::printf("SNR ida e volta: %.1f dB\n", 10 * std::log10(sig_e / std::max(1.0, err_e)));
    return 0;
  }
#ifdef _WIN32
  if (bench_audio > 0) {
    // Mede o loopback por N segundos e mostra so numeros (formato, blocos, pico). Nada e gravado.
    r3d::psp::audio_capture_t ac;
    if (!ac.start()) {
      std::cout << "audio indisponivel: " << ac.error() << std::endl;
      return 1;
    }
    std::cout << "loopback: " << ac.format_text() << std::endl;
    std::uint8_t blk[r3d::psp::AUDIO_BLOCK_BYTES];
    int popped = 0;
    float peak_all = 0;
    for (int i = 0; i < bench_audio * 10; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      while (ac.pop_block(blk)) {
        popped++;
      }
      peak_all = std::max(peak_all, ac.peak_recent());
    }
    std::cout << "blocos gerados " << ac.blocks_made() << " em " << bench_audio << " s (esperado ~" << bench_audio * 50 << "), pico " << peak_all << std::endl;
    return 0;
  }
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
  {
    // fonte de audio: tom de teste (1 s com som, 1 s mudo; 440 Hz esquerda, 660 Hz direita) ou loopback do sistema
    static std::chrono::steady_clock::time_point tstart = std::chrono::steady_clock::now();
    static std::uint64_t blocks = 0;
    if (audio_mode == "tone") {
      srv.set_audio_source([](std::uint8_t *out) {
        auto el = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - tstart).count();
        if (static_cast<std::uint64_t>(el / 20) <= blocks) {
          return false;
        }
        bool on = (blocks / 50) % 2 == 0;
        std::int16_t L[480], R[480];
        for (int i = 0; i < 480; i++) {
          double t = (blocks * 480 + i) / 24000.0;
          L[i] = on ? static_cast<std::int16_t>(12000 * std::sin(2 * 3.14159265358979 * 440 * t)) : 0;
          R[i] = on ? static_cast<std::int16_t>(12000 * std::sin(2 * 3.14159265358979 * 660 * t)) : 0;
        }
        r3d::psp::adpcm_encode_block(L, out);
        r3d::psp::adpcm_encode_block(R, out + 244);
        blocks++;
        return true;
      });
    }
#ifdef _WIN32
    static r3d::psp::audio_capture_t loop;
    if (audio_mode == "loopback") {
      if (loop.start()) {
        std::cout << "audio do sistema: " << loop.format_text() << std::endl;
        srv.set_audio_source([](std::uint8_t *out) {
          return loop.pop_block(out);
        });
      } else {
        std::cout << "audio do sistema indisponivel: " << loop.error() << std::endl;
      }
    }
#endif
  }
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
