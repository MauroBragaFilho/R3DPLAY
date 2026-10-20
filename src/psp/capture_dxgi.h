/**
 * @file src/psp/capture_dxgi.h
 * @brief R3D PLAY / PSP: captura do desktop (DXGI Desktop Duplication) com redução na GPU por cadeia de mipmaps.
 *        Independente da captura do Moonlight (display_vram). Somente Windows.
 */
#pragma once

#ifdef _WIN32

  #include <cstdint>
  #include <memory>
  #include <string>
  #include <vector>

namespace r3d::psp {
  class desktop_capture_t {
  public:
    desktop_capture_t();
    ~desktop_capture_t();

    /// Cria o dispositivo D3D11 e a duplicação da saída principal. Em falha, error() explica.
    bool open();

    /**
     * @brief Preenche rgb (target_w*target_h*3) com o desktop reduzido. Se não houve mudança na tela, devolve o último quadro
     *        (changed = false). Devolve false se a captura falhou (ex.: troca de modo/UAC; tenta reabrir sozinha).
     */
    bool grab(int target_w, int target_h, std::vector<std::uint8_t> &rgb, bool &changed, int timeout_ms = 16);

    int width() const;  ///< resolução da tela capturada
    int height() const;
    const std::string &error() const;
    /// Tempos médios (ms) do último intervalo: [0] espera/aquisição, [1] cópia+mips na GPU, [2] leitura+redução na CPU
    void timings(double out[3]) const;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> p;
  };
}  // namespace r3d::psp

#endif
