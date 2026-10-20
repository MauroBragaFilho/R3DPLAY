/**
 * @file src/psp/psp_server.h
 * @brief R3D PLAY / PSP: servidor UDP do streaming para o PSP. Sistema independente do Moonlight (nvhttp/rtsp/stream.cpp):
 *        não depende de nenhum símbolo do Sunshine, o que permite testá-lo isolado (psp_test_main.cpp).
 *        Fases: P1 (este arquivo) = HELLO/ACCEPT/REJECT/PING/STATS/BYE, entrada recebida e vídeo por uma fonte plugável.
 */
#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "protocol.h"

namespace r3d::psp {
  struct options_t {
    std::uint16_t port = DEFAULT_PORT;
    std::string bind_address = "0.0.0.0";  ///< testes usam 127.0.0.1 (não aciona o aviso do firewall)
    std::string pin = "0000";  ///< "0000" aceita qualquer PIN; outro valor exige o mesmo no PSP
    int max_kbps = 3000;  ///< teto de bitrate, mesmo que o PSP peça mais
    std::function<void(const std::string &)> log;  ///< linha de log (sem quebra de linha)
  };

  /// Estado de entrada do PSP (último INPUT recebido).
  struct input_t {
    std::uint32_t buttons = 0;
    int lx = 0, ly = 0;  ///< -128..127
  };

  /// O que a fonte de vídeo recebe a cada quadro.
  struct frame_ctx_t {
    int w, h, fps;
    std::uint32_t frame_id;
    double t;  ///< segundos desde o início do servidor
    input_t input;
    int rtt_ms;
    int quality;
  };

  /// Preenche rgb (w*h*3 bytes) com o quadro. Devolve false para pular o quadro.
  using video_source_t = std::function<bool(const frame_ctx_t &, std::vector<std::uint8_t> &rgb)>;

  /// Entrega o próximo bloco de áudio pronto (488 bytes = L 244 + R 244 em ADPCM). false se não há.
  using audio_source_t = std::function<bool(std::uint8_t *block)>;

  /// Recebe cada INPUT do PSP (~30 Hz); ao fim da sessão recebe um input neutro.
  using input_sink_t = std::function<void(const input_t &)>;
  /// true quando um cliente passa a ser atendido, false quando sai (BYE/sem sinal/encerramento).
  using session_hook_t = std::function<void(bool started)>;

  /// App/jogo do PC oferecido ao PSP. `id` é estável (no R3D PLAY: o id numérico do app).
  struct app_entry_t {
    std::uint32_t id = 0;
    std::string name;
  };
  using app_list_t = std::function<std::vector<app_entry_t>()>;
  /// Inicia o app `id` no PC. 0 = ok; senão o motivo do REJECT (3 = outro app em execução, 4 = desconhecido, 5 = falhou).
  using app_launch_t = std::function<int(std::uint32_t id)>;

  struct status_t {
    bool listening = false;
    bool client_connected = false;
    std::string client_addr;
    int w = 0, h = 0, fps = 0, kbps_target = 0;
    int sent_fps = 0, sent_kbps = 0, quality = 0;
    int psp_fps = 0, psp_loss_permille = 0, psp_rtt_ms = 0;
    bool audio = false;
    std::uint32_t buttons = 0;
  };

  class server_t {
  public:
    explicit server_t(options_t opt);
    ~server_t();

    void set_video_source(video_source_t src);
    void set_audio_source(audio_source_t src);
    void set_input_sink(input_sink_t sink);
    void set_session_hook(session_hook_t hook);
    void set_app_provider(app_list_t list, app_launch_t launch);

    /// Abre o socket UDP. Devolve false (e loga) se a porta estiver ocupada.
    bool open();

    /// Laço principal; retorna quando stop for true.
    void run(const std::atomic<bool> &stop);

    status_t status() const;

  private:
    struct impl_t;
    std::unique_ptr<impl_t> p;
  };
}  // namespace r3d::psp
