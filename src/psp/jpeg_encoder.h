/**
 * @file src/psp/jpeg_encoder.h
 * @brief R3D PLAY / PSP: codificador JPEG baseline 4:2:0 (sem progressivo) exigido pelo sceJpeg do PSP.
 */
#pragma once

#include <cstdint>
#include <vector>

namespace r3d::psp {
  /// RGB 8 bits por canal, linhas contíguas (w*3 bytes). quality 1..100.
  std::vector<std::uint8_t> encode_jpeg(const std::uint8_t *rgb, int w, int h, int quality);
}  // namespace r3d::psp
