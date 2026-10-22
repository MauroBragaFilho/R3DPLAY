// Lógica pura da aba PSP (sem DOM e sem rede): lê o campo "psp" do JSON de GET /r3d/stats, valida o formulário e decide o texto de estado.
// A transmissão para o PSP é um sistema separado do R3D STREAM (Moonlight) (UDP, porta própria, desligado por padrão). Chaves do sunshine.conf:
// psp_stream (enabled/disabled), psp_port (1024-65535, padrão 48100), psp_pin (4 dígitos, "0000" = qualquer), psp_max_kbps (300-6000, padrão 3000).
// Todas só valem depois de reiniciar o R3D PLAY. Testado em dev/tests/psp-model.test.mjs.
'use strict';

export const PSP_DEFAULTS = Object.freeze({ psp_stream: false, psp_port: 48100, psp_pin: '0000', psp_max_kbps: 3000 });
export const PSP_PORT_MIN = 1024;
export const PSP_PORT_MAX = 65535;
export const PSP_KBPS_MIN = 300;
export const PSP_KBPS_MAX = 6000;
/** Portas que o R3D PLAY/Moonlight usam com a porta padrão (47989): usar uma delas quebraria o Moonlight. */
export const MOONLIGHT_PORT_RANGE = Object.freeze([47984, 48010]);

const isObj = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);

/** "enabled"/"true"/"on"/"yes"/"1" = ligado; qualquer outra coisa (inclusive ausente) = desligado. */
export function parseBool(v) {
  if (typeof v === 'boolean') return v;
  return ['enabled', 'true', 'on', 'yes', '1'].includes(String(v ?? '').trim().toLowerCase());
}

function intOrNull(v) {
  if (typeof v === 'number') return Number.isInteger(v) ? v : null;
  if (typeof v === 'string' && /^\s*-?\d+\s*$/.test(v)) return Number(v);
  return null;
}

/** Valores atuais da configuração (strings do arquivo) com os padrões do servidor para o que faltar ou estiver inválido. */
export function readPspConfig(values) {
  const v = isObj(values) ? values : {};
  const port = intOrNull(v.psp_port);
  const kbps = intOrNull(v.psp_max_kbps);
  const pin = typeof v.psp_pin === 'string' && /^\d{4}$/.test(v.psp_pin.trim()) ? v.psp_pin.trim() : PSP_DEFAULTS.psp_pin;
  return {
    enabled: parseBool(v.psp_stream),
    port: port !== null && port >= PSP_PORT_MIN && port <= PSP_PORT_MAX ? port : PSP_DEFAULTS.psp_port,
    pin,
    maxKbps: kbps !== null && kbps >= PSP_KBPS_MIN && kbps <= PSP_KBPS_MAX ? kbps : PSP_DEFAULTS.psp_max_kbps,
  };
}

/**
 * Valida o formulário. Devolve { ok, errors:{port,pin,maxKbps}, warnings:{port,pin}, form:{enabled,port,pin,maxKbps} } (form já normalizado).
 * `mainPort` = porta HTTP do R3D PLAY (padrão 47989): a porta do PSP não pode coincidir com as portas derivadas dela.
 */
export function validatePspForm(input, { mainPort = 47989 } = {}) {
  const v = isObj(input) ? input : {};
  const errors = {};
  const warnings = {};
  const port = intOrNull(String(v.port ?? '').trim());
  const kbps = intOrNull(String(v.maxKbps ?? '').trim());
  const pin = String(v.pin ?? '').trim();

  if (port === null) errors.port = 'Digite um número de porta (ex.: 48100).';
  else if (port < PSP_PORT_MIN || port > PSP_PORT_MAX) errors.port = `A porta precisa estar entre ${PSP_PORT_MIN} e ${PSP_PORT_MAX}.`;
  else {
    // duas faixas separadas (a do Moonlight padrão e a derivada da porta HTTP configurada); NÃO o casco entre elas
    const ranges = [MOONLIGHT_PORT_RANGE, [mainPort - 5, mainPort + 21]];
    const hit = ranges.find(([lo, hi]) => port >= lo && port <= hi);
    if (hit) errors.port = `A porta ${port} é usada pelo R3D STREAM (faixa ${hit[0]}-${hit[1]}). Use outra, como 48100.`;
  }

  if (!/^\d{4}$/.test(pin)) errors.pin = 'O PIN tem exatamente 4 números (use 0000 para não exigir PIN).';
  else if (pin === '0000') warnings.pin = 'Com 0000 qualquer PSP da sua rede pode se conectar. Use outro PIN se mais gente usa a mesma rede.';

  if (kbps === null) errors.maxKbps = 'Digite o limite em kbps (ex.: 3000).';
  else if (kbps < PSP_KBPS_MIN || kbps > PSP_KBPS_MAX) errors.maxKbps = `O limite precisa estar entre ${PSP_KBPS_MIN} e ${PSP_KBPS_MAX} kbps.`;
  else if (kbps > 5000) warnings.maxKbps = 'O Wi-Fi do PSP (802.11b) raramente passa de 3 a 5 Mbps: acima disso o vídeo tende a engasgar.';

  const ok = Object.keys(errors).length === 0;
  return { ok, errors, warnings, form: { enabled: !!v.enabled, port, pin, maxKbps: kbps } };
}

/**
 * Mudanças para patchConfig(): grava o que difere do padrão e REMOVE (null) o que volta ao padrão, como o resto do painel.
 * psp_stream sempre explícito ("enabled"/"disabled") para ficar claro no arquivo.
 */
export function buildPspChanges(form) {
  return {
    psp_stream: form.enabled ? 'enabled' : 'disabled',
    psp_port: form.port === PSP_DEFAULTS.psp_port ? null : String(form.port),
    psp_pin: form.pin === PSP_DEFAULTS.psp_pin ? null : form.pin,
    psp_max_kbps: form.maxKbps === PSP_DEFAULTS.psp_max_kbps ? null : String(form.maxKbps),
  };
}

/** Compara o formulário com a configuração lida: há alteração não salva? */
export function isPspDirty(form, saved) {
  return form.enabled !== saved.enabled || Number(form.port) !== saved.port || String(form.pin) !== saved.pin || Number(form.maxKbps) !== saved.maxKbps;
}

const num = (v) => (typeof v === 'number' && Number.isFinite(v) ? v : (typeof v === 'string' && v.trim() !== '' && Number.isFinite(Number(v)) ? Number(v) : null));
const str = (v) => (typeof v === 'string' ? v.trim() : '');

/**
 * Normaliza o campo "psp" de /r3d/stats (texto JSON do stats inteiro ou só o objeto). Nunca lança: sem dado = null.
 * Saída: { enabled, listening, port, connected, client, w, h, fps, sentFps, sentKbps, targetKbps, pspFps, lossPct, rttMs, audio, buttons }
 */
export function parsePspStats(input) {
  let o = input;
  if (typeof o === 'string') {
    try { o = JSON.parse(o); } catch { return null; }
  }
  if (isObj(o) && isObj(o.psp)) o = o.psp;
  if (!isObj(o) || o.enabled === undefined) return null;
  return {
    enabled: parseBool(o.enabled),
    listening: o.listening === true,
    port: num(o.port),
    connected: o.connected === true,
    client: str(o.client),
    w: num(o.w) || 0,
    h: num(o.h) || 0,
    fps: num(o.fps) || 0,
    sentFps: num(o.sent_fps) || 0,
    sentKbps: num(o.sent_kbps) || 0,
    targetKbps: num(o.target_kbps) || 0,
    pspFps: num(o.psp_fps) || 0,
    lossPct: Math.max(0, (num(o.loss_permille) || 0) / 10),
    rttMs: num(o.rtt_ms) || 0,
    audio: o.audio === true,
    buttons: num(o.buttons) || 0,
  };
}

/**
 * Estado para a tela: { level: 'off'|'pending'|'wait'|'live'|'warn', title, detail }.
 *  - desligado no arquivo e no servidor → off; ligado no arquivo mas o servidor ainda não (precisa reiniciar) → pending;
 *  - ligado no servidor mas sem abrir a porta → warn; aguardando o PSP → wait; transmitindo → live (warn se perda/RTT altos).
 */
export function describePspState(stats, savedEnabled, savedPort = null, { unavailable = false } = {}) {
  const s = stats;
  if (!s && unavailable) {
    return savedEnabled
      ? { level: 'pending', title: 'Estado indisponível', detail: 'Não consegui ler o estado ao vivo (o R3D PLAY não respondeu ou o compartilhamento de biblioteca está desligado). Se acabou de ligar, reinicie o R3D PLAY.' }
      : { level: 'off', title: 'Desligado', detail: 'A transmissão para o PSP está desligada. Ligue e reinicie para usar.' };
  }
  if (!s) {
    return savedEnabled
      ? { level: 'pending', title: 'Ligado no arquivo', detail: 'Reinicie o R3D PLAY para a transmissão para o PSP começar a funcionar.' }
      : { level: 'off', title: 'Desligado', detail: 'A transmissão para o PSP está desligada. Ligue e reinicie para usar.' };
  }
  if (!s.enabled) {
    return savedEnabled
      ? { level: 'pending', title: 'Ligado, falta reiniciar', detail: 'A opção está ligada no arquivo, mas o servidor em execução ainda está com ela desligada. Reinicie o R3D PLAY.' }
      : { level: 'off', title: 'Desligado', detail: 'A transmissão para o PSP está desligada. Ligue e reinicie para usar.' };
  }
  if (savedPort !== null && s.port !== null && s.port !== savedPort) {
    return { level: 'pending', title: 'Porta alterada, falta reiniciar', detail: `O servidor em execução usa a porta ${s.port}; o arquivo tem ${savedPort}. Reinicie o R3D PLAY para aplicar.` };
  }
  if (!s.listening) {
    return { level: 'warn', title: 'Não abriu a porta', detail: `O servidor não conseguiu abrir a porta UDP ${s.port ?? ''}. Outro programa pode estar usando: troque a porta e reinicie.` };
  }
  if (!s.connected) {
    return { level: 'wait', title: 'Aguardando o PSP', detail: `Pronto na porta UDP ${s.port ?? ''}. No PSP, abra PC STREAM > CONEXÃO e conecte.` };
  }
  const bad = s.lossPct >= 10 || s.rttMs >= 150;
  return {
    level: bad ? 'warn' : 'live',
    title: bad ? 'PSP conectado, com rede ruim' : 'PSP conectado',
    detail: bad ? 'Muita perda ou atraso no Wi-Fi do PSP. Chegue mais perto do roteador ou reduza o bitrate/resolução no PSP.' : `Transmitindo para ${s.client || 'o PSP'}.`,
  };
}

/** Endereços IP do PC que o PSP pode usar (native('info').ips): prefere Wi-Fi e cabo; Tailscale/VPN ficam de fora (o PSP não os alcança). */
export function pspIpChoices(info) {
  const ips = isObj(info) && Array.isArray(info.ips) ? info.ips : [];
  const ok = ips.filter((x) => isObj(x) && typeof x.ip === 'string' && /^\d{1,3}(\.\d{1,3}){3}$/.test(x.ip) && !['tailscale', 'vpn'].includes(x.kind));
  const rank = (k) => (k === 'wifi' ? 0 : k === 'lan' ? 1 : 2);
  return ok.sort((a, b) => rank(a.kind) - rank(b.kind)).map((x) => ({ ip: x.ip, kind: x.kind || '', name: x.name || '' }));
}

/** "3.0 Mbps" / "850 kbps". */
export function fmtKbps(k) {
  const n = num(k);
  if (n === null || n <= 0) return '—';
  return n >= 1000 ? `${(n / 1000).toFixed(1)} Mbps` : `${Math.round(n)} kbps`;
}
