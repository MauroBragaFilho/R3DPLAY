/**
 * @file src/psp/audio_wasapi.cpp
 * @brief R3D PLAY / PSP: WASAPI loopback -> estéreo s16 24 kHz -> ADPCM, com relógio próprio de 20 ms.
 *
 * O loopback do WASAPI não entrega nada enquanto o sistema está mudo. Por isso a thread mantém um relógio: a cada 20 ms
 * gera um bloco com as amostras acumuladas (ou silêncio se faltarem), e descarta o excesso se o acúmulo passar de 200 ms.
 */
#ifdef _WIN32

  #include "audio_wasapi.h"

  #include <audioclient.h>
  #include <mmdeviceapi.h>
  #include <windows.h>

  #include <algorithm>
  #include <chrono>
  #include <cmath>
  #include <cstring>
  #include <deque>
  #include <mutex>
  #include <thread>
  #include <vector>

  #include "adpcm.h"
  #include "protocol.h"

namespace r3d::psp {
  using clk = std::chrono::steady_clock;

  struct audio_capture_t::impl_t {
    std::thread th;
    std::atomic<bool> run {false};
    std::mutex mtx;
    std::deque<std::vector<std::uint8_t>> out;
    std::string err, fmt;
    std::atomic<float> peak {0};
    std::atomic<std::uint64_t> made {0};
    std::atomic<bool> ready {false}, failed {false};

    // estado do resample (linear) para 24 kHz
    double pos = 0;  // posição fracionária na entrada
    float prev_l = 0, prev_r = 0;
    std::vector<float> pend_l, pend_r;  // amostras já em 24 kHz aguardando virar bloco

    void push_input(const float *l, const float *r, int frames, double rate) {
      const double step = rate / AUDIO_RATE;
      for (int i = 0; i < frames; i++) {
        while (pos < 1.0) {
          float a = static_cast<float>(pos);
          pend_l.push_back(prev_l * (1 - a) + l[i] * a);
          pend_r.push_back(prev_r * (1 - a) + r[i] * a);
          pos += step;
        }
        pos -= 1.0;
        prev_l = l[i];
        prev_r = r[i];
      }
    }

    void make_blocks(std::size_t due) {
      for (std::size_t b = 0; b < due; b++) {
        std::int16_t L[ADPCM_BLOCK_SAMPLES], R[ADPCM_BLOCK_SAMPLES];
        float pk = 0;
        for (int i = 0; i < ADPCM_BLOCK_SAMPLES; i++) {
          float lf = i < static_cast<int>(pend_l.size()) ? pend_l[i] : 0.0f;
          float rf = i < static_cast<int>(pend_r.size()) ? pend_r[i] : 0.0f;
          if (!std::isfinite(lf)) {  // NaN/Inf de um driver defeituoso: converter para int16 seria comportamento indefinido
            lf = 0.0f;
          }
          if (!std::isfinite(rf)) {
            rf = 0.0f;
          }
          pk = std::max({pk, std::fabs(lf), std::fabs(rf)});
          L[i] = static_cast<std::int16_t>(std::clamp(lf, -1.0f, 1.0f) * 32767.0f);
          R[i] = static_cast<std::int16_t>(std::clamp(rf, -1.0f, 1.0f) * 32767.0f);
        }
        std::size_t used = std::min<std::size_t>(ADPCM_BLOCK_SAMPLES, pend_l.size());
        pend_l.erase(pend_l.begin(), pend_l.begin() + used);
        pend_r.erase(pend_r.begin(), pend_r.begin() + used);
        std::vector<std::uint8_t> blk(AUDIO_BLOCK_BYTES);
        adpcm_encode_block(L, blk.data());
        adpcm_encode_block(R, blk.data() + ADPCM_BLOCK_BYTES);
        float cur = peak.load();
        while (pk > cur && !peak.compare_exchange_weak(cur, pk)) {}
        made++;
        std::lock_guard<std::mutex> lk(mtx);
        if (out.size() > 25) {
          out.pop_front();
        }
        out.push_back(std::move(blk));
      }
    }

    void thread_main() {
      CoInitializeEx(nullptr, COINIT_MULTITHREADED);
      IMMDeviceEnumerator *en = nullptr;
      IMMDevice *dev = nullptr;
      IAudioClient *cl = nullptr;
      IAudioCaptureClient *cap = nullptr;
      WAVEFORMATEX *wf = nullptr;
      bool again = true, ever_ok = false;  // again: o dispositivo padrão mudou/sumiu (fone, HDMI, driver): reabre
      auto fail = [&](const std::string &m) {
        err = m;
        failed = true;
        ready = true;
        again = ever_ok && run;
      };
      while (again) {
      again = false;
      do {
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&en)))) {
          fail("MMDeviceEnumerator indisponivel");
          break;
        }
        if (FAILED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev))) {
          fail("nenhum dispositivo de saida de audio padrao");
          break;
        }
        if (FAILED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&cl)))) {
          fail("IAudioClient indisponivel");
          break;
        }
        if (FAILED(cl->GetMixFormat(&wf))) {
          fail("GetMixFormat falhou");
          break;
        }
        if (FAILED(cl->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 2000000, 0, wf, nullptr))) {
          fail("loopback nao inicializou");
          break;
        }
        if (FAILED(cl->GetService(__uuidof(IAudioCaptureClient), reinterpret_cast<void **>(&cap)))) {
          fail("IAudioCaptureClient indisponivel");
          break;
        }
        bool is_float = false;
        if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE) {
          auto *ex = reinterpret_cast<WAVEFORMATEXTENSIBLE *>(wf);
          is_float = ex->SubFormat.Data1 == 3;  // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT
        } else {
          is_float = wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT;
        }
        const int ch = wf->nChannels, bits = wf->wBitsPerSample;
        if (ch < 1 || (bits != 16 && bits != 24 && bits != 32) || (is_float && bits != 32)) {
          fail("formato de audio do sistema nao suportado");
          break;
        }
        fmt = std::to_string(wf->nSamplesPerSec) + " Hz, " + std::to_string(ch) + " canais, " + (is_float ? "float" : "pcm") + std::to_string(bits);
        cl->Start();
        ever_ok = true;
        failed = false;
        ready = true;

        std::vector<float> l, r;
        auto t0 = clk::now();
        std::uint64_t blocks_sent = 0;
        while (run) {
          UINT32 n = 0;
          HRESULT hrp = S_OK;
          while (SUCCEEDED(hrp = cap->GetNextPacketSize(&n)) && n > 0) {
            BYTE *data = nullptr;
            UINT32 frames = 0;
            DWORD flags = 0;
            if (FAILED(cap->GetBuffer(&data, &frames, &flags, nullptr, nullptr))) {
              break;
            }
            l.assign(frames, 0.0f);
            r.assign(frames, 0.0f);
            if (!(flags & AUDCLNT_BUFFERFLAGS_SILENT)) {
              for (UINT32 i = 0; i < frames; i++) {
                float v[2] = {0, 0};
                for (int c = 0; c < std::min(ch, 2); c++) {
                  const BYTE *s = data + (static_cast<std::size_t>(i) * ch + c) * (bits / 8);
                  if (is_float && bits == 32) {
                    std::memcpy(&v[c], s, 4);
                  } else if (bits == 16) {
                    v[c] = *reinterpret_cast<const std::int16_t *>(s) / 32768.0f;
                  } else if (bits == 24) {
                    std::int32_t x = (s[0] << 8) | (s[1] << 16) | (s[2] << 24);
                    v[c] = static_cast<float>(x) / 2147483648.0f;
                  } else if (bits == 32) {
                    v[c] = static_cast<float>(*reinterpret_cast<const std::int32_t *>(s)) / 2147483648.0f;
                  }
                }
                l[i] = v[0];
                r[i] = ch > 1 ? v[1] : v[0];
              }
            }
            cap->ReleaseBuffer(frames);
            push_input(l.data(), r.data(), static_cast<int>(frames), wf->nSamplesPerSec);
          }
          if (FAILED(hrp)) {  // AUDCLNT_E_DEVICE_INVALIDATED etc.
            again = run;
            break;
          }
          auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - t0).count();
          std::uint64_t should = static_cast<std::uint64_t>(elapsed / 20);
          if (pend_l.size() > 4800) {  // > 200 ms acumulados: descarta o excesso (mantém ~60 ms)
            std::size_t drop = pend_l.size() - 1440;
            pend_l.erase(pend_l.begin(), pend_l.begin() + drop);
            pend_r.erase(pend_r.begin(), pend_r.begin() + drop);
          }
          if (should > blocks_sent) {
            make_blocks(std::min<std::uint64_t>(should - blocks_sent, 10));
            blocks_sent = should;
          }
          Sleep(4);
        }
        cl->Stop();
      } while (false);
      if (wf) {
        CoTaskMemFree(wf);
        wf = nullptr;
      }
      if (cap) {
        cap->Release();
        cap = nullptr;
      }
      if (cl) {
        cl->Release();
        cl = nullptr;
      }
      if (dev) {
        dev->Release();
        dev = nullptr;
      }
      if (en) {
        en->Release();
        en = nullptr;
      }
      pend_l.clear();
      pend_r.clear();
      pos = 0;
      if (again) {
        Sleep(1000);
      }
      }
      CoUninitialize();
      ready = true;
    }
  };

  audio_capture_t::audio_capture_t():
      p(std::make_unique<impl_t>()) {}

  audio_capture_t::~audio_capture_t() {
    stop();
  }

  bool audio_capture_t::start() {
    if (p->run) {
      return true;
    }
    p->run = true;
    p->ready = false;
    p->failed = false;
    p->th = std::thread([this] {
      p->thread_main();
    });
    for (int i = 0; i < 300 && !p->ready; i++) {  // espera a abertura (até ~3 s)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (p->failed || !p->ready) {
      stop();
      return false;
    }
    return true;
  }

  void audio_capture_t::stop() {
    p->run = false;
    if (p->th.joinable()) {
      p->th.join();
    }
  }

  bool audio_capture_t::pop_block(std::uint8_t out[AUDIO_BLOCK_BYTES]) {
    std::lock_guard<std::mutex> lk(p->mtx);
    if (p->out.empty()) {
      return false;
    }
    std::memcpy(out, p->out.front().data(), AUDIO_BLOCK_BYTES);
    p->out.pop_front();
    return true;
  }

  const std::string &audio_capture_t::error() const {
    return p->err;
  }

  std::string audio_capture_t::format_text() const {
    return p->fmt;
  }

  float audio_capture_t::peak_recent() {
    return p->peak.exchange(0.0f);
  }

  std::uint64_t audio_capture_t::blocks_made() const {
    return p->made;
  }
}  // namespace r3d::psp

#endif
