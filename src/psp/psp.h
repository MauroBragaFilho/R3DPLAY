/**
 * @file src/psp/psp.h
 * @brief R3D PLAY / PSP: ponto de entrada do streaming para o PSP dentro do serviço. Cola fina entre o servidor
 *        independente (psp_server) e o Sunshine (config, log, desligamento). Sistema separado do Moonlight.
 */
#pragma once

namespace r3d::psp {
  /**
   * @brief Sobe o servidor UDP do PSP se `psp_stream = enabled`; bloqueia até o desligamento do serviço.
   *        Com a opção desligada (padrão) retorna na hora e não abre nenhuma porta.
   */
  void start();
}  // namespace r3d::psp
