/**
 * @file src/psp/adpcm.cpp
 * @brief R3D PLAY / PSP: IMA-ADPCM (tabelas padrão). O primeiro sample vai no cabeçalho; índice inicial 0.
 */
#include "adpcm.h"

#include <algorithm>

namespace r3d::psp {
  namespace {
    const int STEP[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
      337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845,
      8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    const int IDX[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
  }  // namespace

  void adpcm_encode_block(const std::int16_t *s, std::uint8_t *out) {
    int pred = s[0];
    int index = 0;
    out[0] = static_cast<std::uint8_t>(pred & 255);
    out[1] = static_cast<std::uint8_t>((pred >> 8) & 255);
    out[2] = static_cast<std::uint8_t>(index);
    out[3] = 0;
    std::uint8_t nib[ADPCM_BLOCK_SAMPLES] = {};
    for (int i = 1; i < ADPCM_BLOCK_SAMPLES; i++) {
      int step = STEP[index];
      int diff = s[i] - pred;
      int code = 0;
      if (diff < 0) {
        code = 8;
        diff = -diff;
      }
      int d = step >> 3;
      if (diff >= step) {
        code |= 4;
        diff -= step;
        d += step;
      }
      int step2 = step >> 1;
      if (diff >= step2) {
        code |= 2;
        diff -= step2;
        d += step2;
      }
      int step4 = step >> 2;
      if (diff >= step4) {
        code |= 1;
        d += step4;
      }
      pred += (code & 8) ? -d : d;
      pred = std::clamp(pred, -32768, 32767);
      index = std::clamp(index + IDX[code & 7], 0, 88);
      nib[i - 1] = static_cast<std::uint8_t>(code);
    }
    // nib[479] = 0 (preenchimento); empacota 2 nibbles por byte, baixo primeiro
    for (int i = 0; i < ADPCM_BLOCK_SAMPLES; i += 2) {
      out[4 + i / 2] = static_cast<std::uint8_t>(nib[i] | (nib[i + 1] << 4));
    }
  }

  void adpcm_decode_block(const std::uint8_t *in, std::int16_t *s) {
    int pred = static_cast<std::int16_t>(in[0] | (in[1] << 8));
    int index = std::min<int>(in[2], 88);
    s[0] = static_cast<std::int16_t>(pred);
    const std::uint8_t *d = in + 4;
    for (int i = 1; i < ADPCM_BLOCK_SAMPLES; i++) {
      int n = i - 1;
      int code = (n & 1) ? (d[n >> 1] >> 4) : (d[n >> 1] & 15);
      int step = STEP[index];
      int diff = step >> 3;
      if (code & 4) {
        diff += step;
      }
      if (code & 2) {
        diff += step >> 1;
      }
      if (code & 1) {
        diff += step >> 2;
      }
      pred += (code & 8) ? -diff : diff;
      pred = std::clamp(pred, -32768, 32767);
      index = std::clamp(index + IDX[code & 7], 0, 88);
      s[i] = static_cast<std::int16_t>(pred);
    }
  }
}  // namespace r3d::psp
