/**
 * @file src/psp/adpcm.h
 * @brief R3D PLAY / PSP: IMA-ADPCM 4 bits para o áudio do streaming do PSP (blocos independentes de 480 amostras).
 */
#pragma once

#include <cstdint>

namespace r3d::psp {
  constexpr int ADPCM_BLOCK_SAMPLES = 480;
  constexpr int ADPCM_BLOCK_BYTES = 244;  ///< 4 de cabeçalho (predictor s16, índice u8, 0) + 240 de nibbles

  /// 480 amostras s16 -> 244 bytes. Idêntico ao encoder de tools/stream_server.py.
  void adpcm_encode_block(const std::int16_t *samples, std::uint8_t *out);

  /// 244 bytes -> 480 amostras s16 (mesma conta do decoder do PSP).
  void adpcm_decode_block(const std::uint8_t *in, std::int16_t *samples);
}  // namespace r3d::psp
