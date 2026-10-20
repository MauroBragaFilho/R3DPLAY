/**
 * @file src/psp/pad_mapper.cpp
 * @brief R3D PLAY / PSP: implementação do mapeamento PSP -> controle Xbox / mouse.
 */
#include "pad_mapper.h"

#include <algorithm>
#include <cmath>

namespace r3d::psp {
  namespace {
    using std::chrono::duration_cast;
    using std::chrono::milliseconds;

    /// zona morta radial (12%) com reescala; entrada -128..127; saída -1..1
    void stick(int x, int y, float &ox, float &oy) {
      float fx = std::clamp(x / 127.0f, -1.0f, 1.0f), fy = std::clamp(y / 127.0f, -1.0f, 1.0f);
      float m = std::sqrt(fx * fx + fy * fy);
      const float dz = 0.12f;
      if (m < dz) {
        ox = oy = 0;
        return;
      }
      float k = (std::min(m, 1.0f) - dz) / (1.0f - dz) / m;
      ox = fx * k;
      oy = fy * k;
    }

    std::int16_t to16(float v) {
      return static_cast<std::int16_t>(std::clamp(v, -1.0f, 1.0f) * 32767.0f);
    }
  }  // namespace

  void pad_mapper_t::reset() {
    *this = pad_mapper_t {};
  }

  pad_out_t pad_mapper_t::update(const input_t &in, tp now) {
    const std::uint32_t b = in.buttons;
    const std::uint32_t pressed = b & ~prev_, released = ~b & prev_;
    pad_out_t o;

    // ---- Select / Start: BACK (toque), modo mouse (Select+Start curto)
    const bool sel = b & BTN_SELECT;
    if (pressed & BTN_SELECT) {
      sel_down_ = now;
      sel_used_ = false;
      combo_ = false;
    }
    if (sel && (pressed & (BTN_L | BTN_R | BTN_UP | BTN_DOWN | BTN_LEFT | BTN_RIGHT | BTN_CROSS | BTN_CIRCLE | BTN_SQUARE | BTN_TRIANGLE))) {
      sel_used_ = true;
    }
    if (sel && (pressed & BTN_START)) {
      start_down_ = now;
      combo_ = true;
    }
    if (combo_ && (released & (BTN_SELECT | BTN_START))) {
      if (duration_cast<milliseconds>(now - start_down_).count() < 700) {
        mouse_ = !mouse_;
        frac_x_ = frac_y_ = 0;
      }
      combo_ = false;
      sel_used_ = true;  // não gera BACK
    }
    if ((released & BTN_SELECT) && !sel_used_ && duration_cast<milliseconds>(now - sel_down_).count() < 400) {
      back_until_ = now + milliseconds(120);
    }
    const bool back_pulse = now < back_until_;

    o.mouse_mode = mouse_;
    float sx, sy;
    stick(in.lx, in.ly, sx, sy);

    if (mouse_) {
      // modo mouse: analógico = ponteiro (curva quadrática), botões de clique, direcional vertical = rolagem
      const float speed = 22.0f;  // pixels por pacote (~30 Hz) com o analógico no máximo
      frac_x_ += sx * std::fabs(sx) * speed;
      frac_y_ += sy * std::fabs(sy) * speed;  // PSP: +y = para baixo, igual à tela
      o.mouse_dx = static_cast<int>(frac_x_);
      o.mouse_dy = static_cast<int>(frac_y_);
      frac_x_ -= o.mouse_dx;
      frac_y_ -= o.mouse_dy;
      if (b & BTN_CROSS) {
        o.mouse_buttons |= 1;
      }
      if (b & BTN_CIRCLE) {
        o.mouse_buttons |= 2;
      }
      if (b & BTN_SQUARE) {
        o.mouse_buttons |= 4;
      }
      if (pressed & BTN_UP) {
        o.scroll += 1;
      }
      if (pressed & BTN_DOWN) {
        o.scroll -= 1;
      }
      prev_ = b;
      return o;
    }

    // ---- modo controle
    if (b & BTN_CROSS) {
      o.flags |= PAD_A;
    }
    if (b & BTN_CIRCLE) {
      o.flags |= PAD_B;
    }
    if (b & BTN_SQUARE) {
      o.flags |= PAD_X;
    }
    if (b & BTN_TRIANGLE) {
      o.flags |= PAD_Y;
    }
    if ((b & BTN_START) && !sel) {
      o.flags |= PAD_START;
    }
    if (back_pulse) {
      o.flags |= PAD_BACK;
    }
    o.lsx = to16(sx);
    o.lsy = to16(-sy);  // PSP +y = baixo; XInput +y = cima
    if (sel) {
      // Select segurado = modificador: L/R viram gatilhos, direcional vira analógico direito
      if (b & BTN_L) {
        o.lt = 255;
      }
      if (b & BTN_R) {
        o.rt = 255;
      }
      o.rsx = static_cast<std::int16_t>(((b & BTN_RIGHT) ? 32767 : 0) - ((b & BTN_LEFT) ? 32767 : 0));
      o.rsy = static_cast<std::int16_t>(((b & BTN_UP) ? 32767 : 0) - ((b & BTN_DOWN) ? 32767 : 0));
    } else {
      if (b & BTN_L) {
        o.flags |= PAD_LB;
      }
      if (b & BTN_R) {
        o.flags |= PAD_RB;
      }
      if (b & BTN_UP) {
        o.flags |= PAD_UP;
      }
      if (b & BTN_DOWN) {
        o.flags |= PAD_DOWN;
      }
      if (b & BTN_LEFT) {
        o.flags |= PAD_LEFT;
      }
      if (b & BTN_RIGHT) {
        o.flags |= PAD_RIGHT;
      }
    }
    prev_ = b;
    return o;
  }
}  // namespace r3d::psp
