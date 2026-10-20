/**
 * @file src/psp/audio_wasapi.h
 * @brief R3D PLAY / PSP: captura do áudio do sistema (WASAPI loopback do dispositivo de saída padrão), reduzida para
 *        estéreo 24 kHz e entregue em blocos ADPCM de 20 ms (488 bytes = L 244 + R 244) em ritmo fixo.
 *        Independente do audio.cpp do Moonlight. Somente Windows.
 */
#pragma once

#ifdef _WIN32

  #include <atomic>
  #include <cstdint>
  #include <memory>
  #include <string>

namespace r3d::psp {
  constexpr int AUDIO_BLOCK_BYTES = 488;

  class audio_capture_t {
  public:
    audio_capture_t();
    ~audio_capture_t();

    /// Abre o loopback e inicia a thread. Devolve false (error() explica) se não houver dispositivo.
    bool start();
    void stop();

    /// Pega o próximo bloco pronto (488 bytes). false se ainda não há. Blocos saem a cada 20 ms mesmo em silêncio.
    bool pop_block(std::uint8_t out[AUDIO_BLOCK_BYTES]);

    const std::string &error() const;
    std::string format_text() const;  ///< ex.: "48000 Hz, 2 canais, float32"
    float peak_recent();  ///< maior amplitude (0..1) desde a última chamada
    std::uint64_t blocks_made() const;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> p;
  };
}  // namespace r3d::psp

#endif
