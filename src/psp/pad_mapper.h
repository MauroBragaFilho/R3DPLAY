/**
 * @file src/psp/pad_mapper.h
 * @brief R3D PLAY / PSP: traduz os botões do PSP em estado de controle Xbox (e, no modo mouse, em mouse).
 *        Lógica pura, sem dependências do Sunshine: testável isolada. A cola (psp.cpp) aplica o resultado na camada
 *        de entrada virtual do R3D PLAY (platf::gamepad_update / move_mouse), a mesma que o Moonlight usa.
 *
 * Mapeamento (modo controle):
 *   Cruz→A  Círculo→B  Quadrado→X  Triângulo→Y   L→LB  R→RB   Start→START   direcional→direcional   analógico→analógico esq.
 *   Select (toque rápido) → BACK
 *   Select SEGURADO (modificador): L→LT  R→RT  direcional→analógico DIREITO (câmera)  (os demais botões seguem iguais)
 *   Select+Start (toque curto, < 0,7 s) → alterna o MODO MOUSE.  (Segurar ≥ 0,8 s é o atalho de sair do PSP.)
 * Modo mouse: analógico = ponteiro, Cruz = clique esquerdo, Círculo = direito, Quadrado = meio, cima/baixo = rolagem.
 */
#pragma once

#include <chrono>
#include <cstdint>

#include "psp_server.h"

namespace r3d::psp {
  // Campos de botões (mesmos valores do Moonlight / platf::gamepad_state_t::buttonFlags)
  constexpr std::uint32_t PAD_UP = 0x0001, PAD_DOWN = 0x0002, PAD_LEFT = 0x0004, PAD_RIGHT = 0x0008;
  constexpr std::uint32_t PAD_START = 0x0010, PAD_BACK = 0x0020, PAD_LB = 0x0100, PAD_RB = 0x0200;
  constexpr std::uint32_t PAD_A = 0x1000, PAD_B = 0x2000, PAD_X = 0x4000, PAD_Y = 0x8000;

  struct pad_out_t {
    std::uint32_t flags = 0;
    std::uint8_t lt = 0, rt = 0;
    std::int16_t lsx = 0, lsy = 0, rsx = 0, rsy = 0;  ///< +Y = para cima (convenção XInput)
    bool mouse_mode = false;
    int mouse_dx = 0, mouse_dy = 0;
    int scroll = 0;  ///< notches (+ para cima)
    std::uint8_t mouse_buttons = 0;  ///< bit0 esquerdo, bit1 direito, bit2 meio (estado atual)
  };

  class pad_mapper_t {
  public:
    using tp = std::chrono::steady_clock::time_point;

    /// Chamar a cada INPUT recebido (~30 Hz) e também periodicamente para os pulsos temporizados.
    pad_out_t update(const input_t &in, tp now);
    void reset();
    bool mouse_mode() const {
      return mouse_;
    }

  private:
    std::uint32_t prev_ = 0;
    tp sel_down_ {}, start_down_ {}, back_until_ {};
    bool sel_used_ = false, combo_ = false, mouse_ = false;
    float frac_x_ = 0, frac_y_ = 0;
  };
}  // namespace r3d::psp
