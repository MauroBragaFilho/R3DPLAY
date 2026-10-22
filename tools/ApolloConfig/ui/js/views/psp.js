// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Mauro Braga Filho
// Tela PSP: liga/desliga e ajusta a transmissão para o PSP (sistema separado do R3D STREAM) e mostra o estado ao vivo.
// Chaves do sunshine.conf: psp_stream, psp_port, psp_pin, psp_max_kbps (só valem depois de reiniciar). A lógica pura fica em lib/psp.js
// (testada em dev/tests/psp-model.test.mjs). Estado ao vivo: campo "psp" de GET /r3d/stats (native('stats')), lido a cada 4 s com a aba aberta.
import { h, icon, native, state, bus, toast, confirmDlg, busy, restartServer } from '../core.js';
import { readConfig, patchConfig } from '../lib/config.js';
import {
  readPspConfig, validatePspForm, buildPspChanges, isPspDirty, parsePspStats, describePspState, pspIpChoices, fmtKbps, PSP_DEFAULTS,
} from '../lib/psp.js';

const E = {};
let saved = readPspConfig({});
let stats = null;
let ips = [];
let mainPort = 47989;
let timer = null;
let loaded = false;
let active = false;
let statsUnavailable = false;
let statsBusy = false;

const LEVEL_BADGE = { off: ['', 'Desligado'], pending: ['warn', 'Reiniciar'], wait: ['ok', 'Aguardando'], live: ['live', 'Ao vivo'], warn: ['bad', 'Atenção'] };

function field({ id, label, help, input }) {
  return h('div', { class: 'field' },
    h('label', { class: 'f-label', for: id }, label),
    h('div', { class: 'input-row' }, input),
    help ? h('p', { class: 'f-help', text: help }) : null,
    h('p', { class: 'f-error', id: `${id}-err`, role: 'alert', hidden: true }),
    h('p', { class: 'f-warn', id: `${id}-warn`, hidden: true }));
}

function formValues() {
  return { enabled: E.enable.checked, port: E.port.value, pin: E.pin.value, maxKbps: E.kbps.value };
}

function setFieldMsg(id, kind, text) {
  const el = document.getElementById(`${id}-${kind}`);
  if (!el) return;
  el.textContent = text || '';
  el.hidden = !text;
}

function paintForm() {
  const v = validatePspForm(formValues(), { mainPort });
  for (const [id, key] of [['psp-port', 'port'], ['psp-pin', 'pin'], ['psp-kbps', 'maxKbps']]) {
    setFieldMsg(id, 'err', v.errors[key]);
    setFieldMsg(id, 'warn', v.errors[key] ? '' : v.warnings[key]);
  }
  const dirty = isPspDirty({ enabled: E.enable.checked, port: E.port.value, pin: E.pin.value, maxKbps: E.kbps.value }, saved);
  E.save.disabled = !loaded || !dirty || !v.ok;
  E.saveRestart.disabled = !loaded || !dirty || !v.ok;
  E.discard.hidden = !dirty;
  E.dirtyNote.hidden = !dirty;
  paintSteps(v.ok ? v.form : { port: saved.port, pin: saved.pin });
}

function paintSteps(f) {
  const port = f.port ?? saved.port;
  const pin = f.pin ?? saved.pin;
  E.steps.replaceChildren(
    h('li', {}, 'O PC e o PSP precisam estar na ', h('b', { text: 'mesma rede Wi-Fi' }), '. O Wi-Fi do PSP é 802.11b/g de 2,4 GHz e aceita WEP/WPA/WPA2 (não WPA3).'),
    h('li', {}, 'No PSP, abra o launcher R3D, aperte ', h('b', { text: 'R' }), ' até ', h('b', { text: 'PC STREAM' }), ' e vá na aba ', h('b', { text: 'CONEXÃO' }), '.'),
    h('li', {}, 'Preencha: ', ipLine(), ' · porta ', h('b', { class: 'mono', text: String(port) }), ' · PIN ', h('b', { class: 'mono', text: pin === '0000' ? '0000 (qualquer)' : pin }), '.'),
    h('li', {}, 'Escolha o perfil de Wi-Fi do PSP e aperte ', h('b', { text: 'CONECTAR AO PC' }), '. Para sair da transmissão, segure ', h('b', { text: 'Select + Start' }), ' por 1 segundo.'));
}

function ipLine() {
  if (!ips.length) return h('span', { class: 'muted-text', text: 'o IP deste PC (veja na aba Início)' });
  const span = h('span', {}, 'IP ');
  ips.forEach((x, i) => {
    if (i) span.append(' ou ');
    span.append(h('b', { class: 'mono', text: x.ip, title: x.name || '' }));
  });
  return span;
}

function paintStatus() {
  const d = describePspState(stats, saved.enabled, saved.port, { unavailable: statsUnavailable });
  const [kind, label] = LEVEL_BADGE[d.level] || ['', ''];
  E.badge.className = `badge ${kind}`.trim();
  E.badge.textContent = label;
  E.title.textContent = d.title;
  E.detail.textContent = d.detail;
  E.statusCard.dataset.level = d.level;
  const live = stats && stats.connected;
  E.metrics.hidden = !live;
  if (live) {
    const rows = [
      ['Aparelho', stats.client || '—'],
      ['Imagem', stats.w && stats.h ? `${stats.w}×${stats.h} a ${stats.fps} fps` : '—'],
      ['Enviando', `${stats.sentFps} fps · ${fmtKbps(stats.sentKbps)} (limite ${fmtKbps(stats.targetKbps)})`],
      ['O PSP recebe', `${stats.pspFps} fps · perda ${stats.lossPct.toFixed(1)}% · atraso ${stats.rttMs} ms`],
      ['Áudio', stats.audio ? 'ligado' : 'desligado'],
    ];
    E.metrics.replaceChildren(...rows.map(([k, v]) => h('div', { class: 'psp-kv' }, h('span', { class: 'psp-k', text: k }), h('span', { class: 'psp-v', text: v }))));
  }
}

async function loadStats() {
  if (statsBusy) return;  // uma leitura lenta não empilha outras
  statsBusy = true;
  try {
    const r = await native('stats', { port: mainPort });
    stats = r && r.ok ? parsePspStats(r.body) : null;
    statsUnavailable = !stats;  // 403 (compartilhamento desligado), servidor fora do ar ou JSON sem o campo psp
  } catch {
    stats = null;
    statsUnavailable = true;
  } finally {
    statsBusy = false;
  }
  paintStatus();
}

async function load() {
  E.offline.hidden = state.online !== false;
  const cfg = await readConfig();
  if (cfg.ok) {
    saved = readPspConfig(cfg.values);
    const mp = Number(cfg.values.port);
    mainPort = Number.isInteger(mp) && mp >= 1024 ? mp : 47989;
    E.enable.checked = saved.enabled;
    E.port.value = String(saved.port);
    E.pin.value = saved.pin;
    E.kbps.value = String(saved.maxKbps);
    loaded = true;
    E.offline.textContent = 'O R3D PLAY não está respondendo; as informações abaixo podem estar desatualizadas.';
  } else {
    loaded = false;
    E.offline.textContent = 'Não consegui ler a configuração do R3D PLAY; a edição está bloqueada para não gravar valores errados.';
    E.offline.hidden = false;
  }
  try {
    const info = await native('info');
    ips = pspIpChoices(info);
  } catch {
    ips = [];
  }
  paintForm();
  await loadStats();
}

function formSnapshot() {
  return { enabled: E.enable.checked, port: E.port.value, pin: E.pin.value, maxKbps: E.kbps.value };
}

async function onSave(restart) {
  const v = validatePspForm(formValues(), { mainPort });
  if (!v.ok) {
    paintForm();
    toast('Corrija os campos marcados antes de salvar.', 'err');
    return;
  }
  const res = await patchConfig(buildPspChanges(v.form));
  if (!res.ok) {
    toast(res.error || 'Não consegui salvar a configuração.', 'err');
    return;
  }
  saved = readPspConfig(res.values);
  paintForm();
  paintStatus();
  if (!restart) {
    toast('Salvo. As mudanças valem depois de reiniciar o R3D PLAY.', 'ok');
    return;
  }
  const yes = await confirmDlg('Reiniciar o R3D PLAY agora? Isso encerra qualquer transmissão em andamento (PSP e celular).', 'Reiniciar agora', { danger: true, title: 'Reiniciar o R3D PLAY' });
  if (!yes) {
    toast('Salvo. Reinicie depois para aplicar.', 'ok');
    return;
  }
  const ok = await restartServer();
  toast(ok ? 'R3D PLAY reiniciado.' : 'O R3D PLAY não voltou no prazo. Veja a aba Sistema.', ok ? 'ok' : 'err');
  if (ok) await load();
}

function onDiscard() {
  E.enable.checked = saved.enabled;
  E.port.value = String(saved.port);
  E.pin.value = saved.pin;
  E.kbps.value = String(saved.maxKbps);
  paintForm();
}

function mount(root) {
  root.classList.add('psp-screen');
  E.offline = h('div', { class: 'banner bad', hidden: true }, 'O R3D PLAY não está respondendo; as informações abaixo podem estar desatualizadas.');

  // ---- estado ao vivo
  E.badge = h('span', { class: 'badge' });
  E.title = h('strong', { class: 'psp-state-title' });
  E.detail = h('p', { class: 'psp-state-detail' });
  E.metrics = h('div', { class: 'psp-metrics', hidden: true });
  E.statusCard = h('article', { class: 'card psp-card psp-status', dataset: { level: 'off' } },
    h('div', { class: 'card-head' }, icon('sports_esports'), h('h3', { text: 'Estado' }), E.badge),
    E.title, E.detail, E.metrics);

  // ---- ajustes
  E.enable = h('input', { type: 'checkbox', id: 'psp-enable', 'aria-label': 'Ativar a transmissão para o PSP', on: { change: paintForm } });
  E.port = h('input', { id: 'psp-port', type: 'text', inputmode: 'numeric', autocomplete: 'off', value: String(PSP_DEFAULTS.psp_port), on: { input: paintForm } });
  E.pin = h('input', { id: 'psp-pin', type: 'text', inputmode: 'numeric', maxlength: '4', autocomplete: 'off', value: PSP_DEFAULTS.psp_pin, on: { input: paintForm } });
  E.kbps = h('input', { id: 'psp-kbps', type: 'text', inputmode: 'numeric', autocomplete: 'off', value: String(PSP_DEFAULTS.psp_max_kbps), on: { input: paintForm } });
  E.save = h('button', { class: 'btn', type: 'button', disabled: true, on: { click: () => busy(E.save, () => onSave(false)).finally(paintForm) } }, icon('save'), 'Salvar');
  E.saveRestart = h('button', { class: 'btn primary', type: 'button', disabled: true, on: { click: () => busy(E.saveRestart, () => onSave(true)).finally(paintForm) } }, icon('restart_alt'), 'Salvar e reiniciar');
  E.discard = h('button', { class: 'btn ghost', type: 'button', hidden: true, on: { click: onDiscard } }, 'Descartar');
  E.dirtyNote = h('span', { class: 'muted-text psp-dirty', hidden: true, text: 'Alterações não salvas.' });
  const settings = h('article', { class: 'card psp-card' },
    h('div', { class: 'card-head' }, icon('tune'), h('h3', { text: 'Ajustes' })),
    h('div', { class: 'psp-switch-row' },
      h('label', { class: 'switch' }, E.enable, h('span', { class: 'track' })),
      h('div', {}, h('strong', { text: 'Ativar a transmissão para o PSP' }),
        h('p', { class: 'f-help', text: 'Desligada por padrão. É um sistema separado do R3D STREAM: usa outra porta (UDP) e não muda nada do que já funciona no celular.' }))),
    field({ id: 'psp-port', label: 'Porta (UDP)', input: E.port, help: 'Padrão 48100. Precisa estar liberada no firewall do Windows (o instalador cria a regra para a porta padrão).' }),
    field({ id: 'psp-pin', label: 'PIN do PSP', input: E.pin, help: '4 números que o PSP digita ao conectar. 0000 = não exigir PIN.' }),
    field({ id: 'psp-kbps', label: 'Limite de qualidade (kbps)', input: E.kbps, help: 'Teto de dados por segundo. O Wi-Fi do PSP raramente passa de 3000 a 5000 kbps; o padrão é 3000.' }),
    h('div', { class: 'psp-actions' }, E.save, E.saveRestart, E.discard, E.dirtyNote));

  // ---- como conectar
  E.steps = h('ol', { class: 'psp-steps' });
  const how = h('article', { class: 'card psp-card' },
    h('div', { class: 'card-head' }, icon('wifi'), h('h3', { text: 'Como conectar o PSP' })),
    E.steps,
    h('p', { class: 'f-help', text: 'Somente rede de casa: o PIN e o vídeo não são criptografados. Para jogar de fora, use o celular com o R3D STREAM.' }));

  root.append(E.offline, h('div', { class: 'psp-cols' }, h('div', { class: 'psp-col' }, E.statusCard, how), h('div', { class: 'psp-col' }, settings)));
  paintForm();
  paintStatus();
}

async function show() {
  active = true;
  await load();
  if (!active) return;  // saiu da aba enquanto carregava: não cria o intervalo (vazaria)
  clearInterval(timer);
  timer = setInterval(loadStats, 4000);
}

function hide() {
  active = false;
  clearInterval(timer);
  timer = null;
}

function isDirty() {
  return loaded && isPspDirty(formSnapshot(), saved);
}

async function canLeave() {
  if (!isDirty()) return true;
  return confirmDlg('Há alterações da aba PSP que ainda não foram salvas. Sair mesmo assim?', 'Sair sem salvar', { danger: true, title: 'Alterações não salvas' });
}

bus.on('online', () => { if (E.offline) E.offline.hidden = state.online !== false; });

export default { id: 'psp', tab: 'PSP', title: 'Transmissão para o PSP', mount, show, hide, canLeave, isDirty };
