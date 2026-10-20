/**
 * @file src/psp/psp.h
 * @brief R3D PLAY / PSP: ponto de entrada do streaming para o PSP dentro do serviço. Cola fina entre o servidor
 *        independente (psp_server) e o Sunshine (config, log, desligamento). Sistema separado do Moonlight.
 */
#pragma once

#include <nlohmann/json.hpp>

namespace r3d::psp {
  /**
   * @brief Sobe o servidor UDP do PSP se `psp_stream = enabled`; bloqueia até o desligamento do serviço.
   *        Com a opção desligada (padrão) retorna na hora e não abre nenhuma porta.
   */
  void start();

  /**
   * @brief Estado do servidor do PSP para GET /r3d/stats (campo "psp"). Seguro de chamar de qualquer thread, com o servidor ligado ou não.
   *        Nunca inclui o PIN. Campos: enabled, listening, port, connected, client, w, h, fps, sent_fps, sent_kbps, target_kbps,
   *        psp_fps, loss_permille, rtt_ms, audio, buttons.
   */
  nlohmann::json status_json();
}  // namespace r3d::psp
