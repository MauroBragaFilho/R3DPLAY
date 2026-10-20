/**
 * @file src/psp/jpeg_encoder.cpp
 * @brief R3D PLAY / PSP: JPEG via stb_image_write (domínio público). Para quality <= 90 o stb usa 4:2:0.
 */
#include "jpeg_encoder.h"

#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "stb_image_write.h"

namespace r3d::psp {
  static void append(void *ctx, void *data, int size) {
    auto *out = static_cast<std::vector<std::uint8_t> *>(ctx);
    auto *p = static_cast<const std::uint8_t *>(data);
    out->insert(out->end(), p, p + size);
  }

  std::vector<std::uint8_t> encode_jpeg(const std::uint8_t *rgb, int w, int h, int quality) {
    std::vector<std::uint8_t> out;
    out.reserve(32 * 1024);
    if (quality > 90) {
      quality = 90;  // acima disso o stb passa a 4:4:4, que o sceJpeg do PSP não aceita
    }
    stbi_write_jpg_to_func(append, &out, w, h, 3, rgb, quality);
    return out;
  }
}  // namespace r3d::psp
