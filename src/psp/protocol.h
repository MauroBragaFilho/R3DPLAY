/**
 * @file src/psp/protocol.h
 * @brief R3D PLAY / PSP: constantes e helpers do protocolo de streaming para o PSP (versão 1).
 *        Especificação: R3DCORE-PSP/docs/streaming-protocol.md. Independente do protocolo do Moonlight.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace r3d::psp {
  constexpr std::uint16_t MAGIC = 0x3352;
  constexpr std::uint8_t VERSION = 1;
  constexpr std::uint16_t DEFAULT_PORT = 48100;
  constexpr std::size_t CHUNK = 1200;
  constexpr int AUDIO_RATE = 24000;
  constexpr int AUDIO_FRAMES = 480;
  /// Tamanho mínimo (pacote inteiro) de um pedido APPS; a resposta nunca passa do tamanho do pedido (sem amplificação de reflexão UDP).
  constexpr std::size_t APPS_MIN_REQUEST = 1100;

  enum type_e : std::uint8_t {
    HELLO = 1,
    ACCEPT = 2,
    VIDEO = 3,
    INPUT = 4,
    STATS = 5,
    BYE = 6,
    PING = 7,
    REJECT = 8,
    PONG = 9,
    AUDIO = 10,
    APPS = 11,
    APPLIST = 12,
  };

  /// Botões do PSP (máscara PSP_CTRL_*)
  enum button_e : std::uint32_t {
    BTN_SELECT = 0x1,
    BTN_START = 0x8,
    BTN_UP = 0x10,
    BTN_RIGHT = 0x20,
    BTN_DOWN = 0x40,
    BTN_LEFT = 0x80,
    BTN_L = 0x100,
    BTN_R = 0x200,
    BTN_TRIANGLE = 0x1000,
    BTN_CIRCLE = 0x2000,
    BTN_CROSS = 0x4000,
    BTN_SQUARE = 0x8000,
  };

  // ---- little-endian
  inline void put16(std::vector<std::uint8_t> &b, std::uint16_t v) {
    b.push_back(v & 255);
    b.push_back(v >> 8);
  }

  inline void put32(std::vector<std::uint8_t> &b, std::uint32_t v) {
    for (int i = 0; i < 4; i++) {
      b.push_back((v >> (8 * i)) & 255);
    }
  }

  inline std::uint16_t get16(const std::uint8_t *p) {
    return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
  }

  inline std::uint32_t get32(const std::uint8_t *p) {
    return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) | (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
  }

  /// Cabeçalho comum de 8 bytes.
  inline std::vector<std::uint8_t> header(type_e t, std::uint32_t seq) {
    std::vector<std::uint8_t> b;
    b.reserve(CHUNK + 64);
    put16(b, MAGIC);
    b.push_back(VERSION);
    b.push_back(t);
    put32(b, seq);
    return b;
  }

  struct hello_t {
    std::uint16_t w, h;
    std::uint8_t fps, flags;
    std::uint16_t kbps;
    std::uint8_t pin[4];
    std::uint32_t app_id;
  };

  /// Lê o corpo de um HELLO (16 bytes após o cabeçalho). Devolve false se curto demais.
  inline bool parse_hello(const std::uint8_t *body, std::size_t n, hello_t &h) {
    if (n < 16) {
      return false;
    }
    h.w = get16(body);
    h.h = get16(body + 2);
    h.fps = body[4];
    h.flags = body[5];
    h.kbps = get16(body + 6);
    std::memcpy(h.pin, body + 8, 4);
    h.app_id = get32(body + 12);
    return true;
  }
}  // namespace r3d::psp
