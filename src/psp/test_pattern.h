/**
 * @file src/psp/test_pattern.h
 * @brief R3D PLAY / PSP: quadro de teste animado (identidade R3D) que mostra de volta os botões recebidos do PSP.
 */
#pragma once

#include "psp_server.h"

namespace r3d::psp {
  bool test_pattern(const frame_ctx_t &ctx, std::vector<std::uint8_t> &rgb);
}
