// Testes da lógica pura da aba PSP (ui/js/lib/psp.js).
import test from 'node:test';
import assert from 'node:assert/strict';
import {
  PSP_DEFAULTS, parseBool, readPspConfig, validatePspForm, buildPspChanges, isPspDirty, parsePspStats, describePspState, pspIpChoices, fmtKbps,
} from '../../ui/js/lib/psp.js';

test('parseBool aceita os formatos do sunshine.conf e trata o resto como desligado', () => {
  for (const v of ['enabled', 'true', 'on', 'yes', '1', true, ' Enabled ']) assert.equal(parseBool(v), true, String(v));
  for (const v of ['disabled', 'false', 'off', '0', '', undefined, null, 'talvez', false]) assert.equal(parseBool(v), false, String(v));
});

test('readPspConfig usa os padrões quando falta ou está inválido', () => {
  assert.deepEqual(readPspConfig({}), { enabled: false, port: 48100, pin: '0000', maxKbps: 3000 });
  assert.deepEqual(readPspConfig(undefined), { enabled: false, port: 48100, pin: '0000', maxKbps: 3000 });
  const r = readPspConfig({ psp_stream: 'enabled', psp_port: '49000', psp_pin: '1234', psp_max_kbps: '2500' });
  assert.deepEqual(r, { enabled: true, port: 49000, pin: '1234', maxKbps: 2500 });
  const bad = readPspConfig({ psp_stream: 'enabled', psp_port: '80', psp_pin: '12', psp_max_kbps: '99999' });
  assert.deepEqual(bad, { enabled: true, port: 48100, pin: '0000', maxKbps: 3000 });
});

test('validatePspForm: porta, PIN e limite', () => {
  const ok = validatePspForm({ enabled: true, port: '48100', pin: '1234', maxKbps: '3000' });
  assert.equal(ok.ok, true);
  assert.deepEqual(ok.form, { enabled: true, port: 48100, pin: '1234', maxKbps: 3000 });
  assert.deepEqual(ok.warnings, {});

  const e = validatePspForm({ enabled: true, port: 'abc', pin: '12a4', maxKbps: '' });
  assert.equal(e.ok, false);
  assert.ok(e.errors.port && e.errors.pin && e.errors.maxKbps);

  assert.ok(validatePspForm({ port: '80', pin: '0000', maxKbps: '3000' }).errors.port, 'porta baixa demais');
  assert.ok(validatePspForm({ port: '70000', pin: '0000', maxKbps: '3000' }).errors.port, 'porta alta demais');
  assert.ok(validatePspForm({ port: '47989', pin: '0000', maxKbps: '3000' }).errors.port, 'porta do R3D PLAY');
  assert.ok(validatePspForm({ port: '48010', pin: '0000', maxKbps: '3000' }).errors.port, 'porta do RTSP');
  assert.ok(validatePspForm({ port: '50010', pin: '0000', maxKbps: '3000' }, { mainPort: 49989 }).errors.port, 'derivada de uma porta HTTP personalizada (49989+21)');
  assert.equal(validatePspForm({ port: '48100', pin: '0000', maxKbps: '3000' }).ok, true);
  assert.ok(validatePspForm({ port: '48100', pin: '0000', maxKbps: '3000' }).warnings.pin, '0000 avisa que qualquer PSP entra');
  assert.ok(validatePspForm({ port: '48100', pin: '1234', maxKbps: '5500' }).warnings.maxKbps, 'bitrate alto avisa');
  assert.ok(validatePspForm({ port: '48100', pin: '1234', maxKbps: '100' }).errors.maxKbps);
});

test('buildPspChanges grava só o que difere do padrão e remove o que volta ao padrão', () => {
  assert.deepEqual(buildPspChanges({ enabled: true, port: 48100, pin: '0000', maxKbps: 3000 }),
    { psp_stream: 'enabled', psp_port: null, psp_pin: null, psp_max_kbps: null });
  assert.deepEqual(buildPspChanges({ enabled: false, port: 49000, pin: '4321', maxKbps: 2000 }),
    { psp_stream: 'disabled', psp_port: '49000', psp_pin: '4321', psp_max_kbps: '2000' });
});

test('isPspDirty compara com o que está salvo', () => {
  const saved = { enabled: false, port: 48100, pin: '0000', maxKbps: 3000 };
  assert.equal(isPspDirty({ enabled: false, port: '48100', pin: '0000', maxKbps: '3000' }, saved), false);
  assert.equal(isPspDirty({ enabled: true, port: 48100, pin: '0000', maxKbps: 3000 }, saved), true);
  assert.equal(isPspDirty({ enabled: false, port: 48101, pin: '0000', maxKbps: 3000 }, saved), true);
});

test('parsePspStats tolera texto, objeto, sem campo e formato errado', () => {
  assert.equal(parsePspStats(null), null);
  assert.equal(parsePspStats('{nao e json'), null);
  assert.equal(parsePspStats({ cpu: {} }), null);
  const full = { psp: { enabled: true, listening: true, port: 48100, connected: true, client: '192.168.0.50:50000', w: 480, h: 272, fps: 30,
    sent_fps: 29, sent_kbps: 2800, target_kbps: 3000, psp_fps: 28, loss_permille: 25, rtt_ms: 12, audio: true, buttons: 16384 } };
  const a = parsePspStats(full);
  assert.equal(a.connected, true);
  assert.equal(a.lossPct, 2.5);
  assert.equal(a.sentKbps, 2800);
  assert.equal(a.audio, true);
  assert.deepEqual(parsePspStats(JSON.stringify(full)), a);
  assert.deepEqual(parsePspStats(full.psp), a);
  const off = parsePspStats({ psp: { enabled: false } });
  assert.equal(off.enabled, false);
  assert.equal(off.connected, false);
  assert.equal(off.sentFps, 0);
});

test('describePspState cobre todos os estados', () => {
  assert.equal(describePspState(null, false).level, 'off');
  assert.equal(describePspState(null, true).level, 'pending');
  const base = { enabled: true, listening: true, port: 48100, connected: false, lossPct: 0, rttMs: 0, client: '' };
  assert.equal(describePspState({ ...base, enabled: false }, false).level, 'off');
  assert.equal(describePspState({ ...base, enabled: false }, true).level, 'pending');
  assert.equal(describePspState({ ...base, listening: false }, true).level, 'warn');
  assert.equal(describePspState(base, true).level, 'wait');
  assert.equal(describePspState({ ...base, connected: true, client: '1.2.3.4:5' }, true).level, 'live');
  assert.equal(describePspState({ ...base, connected: true, lossPct: 12 }, true).level, 'warn');
  assert.equal(describePspState({ ...base, connected: true, rttMs: 200 }, true).level, 'warn');
});

test('pspIpChoices prefere Wi-Fi/cabo e ignora Tailscale/VPN e lixo', () => {
  const info = { ips: [
    { name: 'Tailscale', ip: '100.64.0.1', kind: 'tailscale' }, { name: 'Ethernet', ip: '192.168.0.10', kind: 'lan' },
    { name: 'Wi-Fi', ip: '192.168.0.20', kind: 'wifi' }, { name: 'VPN', ip: '10.8.0.2', kind: 'vpn' }, { name: 'x', ip: 'nao-ip', kind: 'lan' }, null,
  ] };
  assert.deepEqual(pspIpChoices(info).map((x) => x.ip), ['192.168.0.20', '192.168.0.10']);
  assert.deepEqual(pspIpChoices(null), []);
  assert.deepEqual(pspIpChoices({ ips: 'x' }), []);
});

test('fmtKbps e padrões', () => {
  assert.equal(fmtKbps(2800), '2.8 Mbps');
  assert.equal(fmtKbps(850), '850 kbps');
  assert.equal(fmtKbps(0), '—');
  assert.equal(fmtKbps(null), '—');
  assert.deepEqual({ ...PSP_DEFAULTS }, { psp_stream: false, psp_port: 48100, psp_pin: '0000', psp_max_kbps: 3000 });
});

test('a faixa do Moonlight são duas faixas, não o casco entre elas (porta HTTP personalizada)', () => {
  const ok = (port, mainPort) => validatePspForm({ port: String(port), pin: '0000', maxKbps: '3000' }, { mainPort }).errors.port;
  assert.equal(ok(49000, 49989), undefined, 'entre 48010 e 49984 está livre');
  assert.ok(ok(49990, 49989), 'dentro da faixa derivada');
  assert.ok(ok(48000, 49989), 'dentro da faixa do Moonlight padrão');
});

test('describePspState: porta diferente do arquivo pede reinício; stats indisponível não vira "reinicie" falso', () => {
  const base = { enabled: true, listening: true, port: 48100, connected: false, client: '', lossPct: 0, rttMs: 0 };
  assert.equal(describePspState(base, true, 48200).level, 'pending');
  assert.equal(describePspState(base, true, 48100).level, 'wait');
  const u = describePspState(null, true, 48100, { unavailable: true });
  assert.equal(u.level, 'pending');
  assert.match(u.title, /indispon/i);
  assert.equal(describePspState(null, false, 48100, { unavailable: true }).level, 'off');
});
