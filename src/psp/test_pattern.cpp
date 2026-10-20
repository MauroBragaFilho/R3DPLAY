/**
 * @file src/psp/test_pattern.cpp
 * @brief R3D PLAY / PSP: gerador do quadro de teste (fundo #0b0f1a, barra vermelha, contador, botões acesos, analógico).
 */
#include "test_pattern.h"

#include <algorithm>
#include <cmath>

namespace r3d::psp {
  namespace {
    struct canvas_t {
      int w, h;
      std::uint8_t *px;

      void rect(int x, int y, int rw, int rh, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        for (int yy = std::max(0, y); yy < std::min(h, y + rh); yy++) {
          for (int xx = std::max(0, x); xx < std::min(w, x + rw); xx++) {
            std::uint8_t *p = px + (static_cast<std::size_t>(yy) * w + xx) * 3;
            p[0] = r;
            p[1] = g;
            p[2] = b;
          }
        }
      }
    };

    // fonte 3x5 para dígitos 0-9
    const std::uint16_t DIGITS[10] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF};

    void digit(canvas_t &c, int x, int y, int d, int scale, std::uint8_t r, std::uint8_t g, std::uint8_t b) {
      std::uint16_t bits = DIGITS[d % 10];
      for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
          if (bits & (1 << (14 - (row * 3 + col)))) {
            c.rect(x + col * scale, y + row * scale, scale, scale, r, g, b);
          }
        }
      }
    }

    void number(canvas_t &c, int x, int y, std::uint32_t n, int scale) {
      char s[16];
      int len = std::snprintf(s, sizeof s, "%u", n);
      for (int i = 0; i < len; i++) {
        digit(c, x + i * 4 * scale, y, s[i] - '0', scale, 45, 226, 230);
      }
    }
  }  // namespace

  bool test_pattern(const frame_ctx_t &ctx, std::vector<std::uint8_t> &rgb) {
    canvas_t c {ctx.w, ctx.h, rgb.data()};
    c.rect(0, 0, ctx.w, ctx.h, 11, 15, 26);
    for (int x = 0; x < ctx.w; x += 24) {
      c.rect(x, 0, 1, ctx.h, 20, 28, 46);
    }
    for (int y = 0; y < ctx.h; y += 24) {
      c.rect(0, y, ctx.w, 1, 20, 28, 46);
    }
    c.rect(0, 0, ctx.w, 3, 45, 226, 230);
    int bx = static_cast<int>(std::fmod(ctx.t * 160, ctx.w + 80)) - 80;  // barra que corre
    c.rect(bx, 60, 80, 70, 227, 32, 44);
    number(c, 12, 14, ctx.frame_id, 4);
    // 12 botões do PSP em fileira: acesos quando apertados
    static const std::uint32_t order[12] = {BTN_SELECT, BTN_START, BTN_UP, BTN_RIGHT, BTN_DOWN, BTN_LEFT, BTN_L, BTN_R, BTN_TRIANGLE, BTN_CIRCLE, BTN_CROSS, BTN_SQUARE};
    int base = ctx.h - 40;
    for (int i = 0; i < 12; i++) {
      bool on = ctx.input.buttons & order[i];
      int x = 12 + i * 22;
      c.rect(x, base, 18, 18, on ? 255 : 29, on ? 38 : 40, on ? 64 : 70);
    }
    // analógico
    int cx = ctx.w - 60, cy = ctx.h - 60;
    c.rect(cx - 30, cy - 30, 60, 60, 19, 27, 46);
    c.rect(cx + ctx.input.lx * 30 / 128 - 5, cy + ctx.input.ly * 30 / 128 - 5, 10, 10, 45, 226, 230);
    // barra de qualidade e rtt (comprimento proporcional)
    c.rect(12, base - 14, std::min(ctx.w - 24, ctx.rtt_ms * 4 + 2), 4, 125, 139, 166);
    return true;
  }
}  // namespace r3d::psp
