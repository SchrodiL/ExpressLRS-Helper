/*
 * Live-preview scenes for the theme editor.
 *
 * Only pages the firmware can actually reach are listed. SC_DASH, SC_LINK,
 * SC_SCOPE and SC_HOPS are drawn by the firmware but unreachable from the
 * device page, so previewing them would mislead the user.
 *
 * Layouts are representative, not pixel-parity copies of v2_ui.c: the golden
 * test pins the raster primitives, while these pages show theme colours and
 * typography in a familiar arrangement.
 */

import {
  BG, PANEL, G1, G2, G3, G4, WHITE, ORANGE, RED, GREEN,
} from './raster.js';

const HDR_H = 20;

function pick(value, fallback) {
  return value === undefined || value === null || value === '' ? fallback : value;
}

function clamp(value, lo, hi) {
  return Math.min(hi, Math.max(lo, value));
}

/*
 * Scenes normally clear to the theme background before drawing. The editor may
 * pre-paint an imported background instead, so `state.paintedBackground` skips
 * the clear. It is opt-in and absent everywhere else, keeping the default
 * clear-first behaviour unchanged.
 */
function pageClear(r, state, color = BG) {
  if (!state || state.paintedBackground !== true) r.clear(color);
}

// Shared page header: accent chip, title at scale 2, optional right label and
// the one-pixel rule the firmware places at y = 19.
function header(r, title, right = '', rightColor = ORANGE) {
  r.fill(5, 6, 7, 7, ORANGE);
  r.text(16, 2, title, 2, WHITE);
  if (right) r.textRight(236, 2, right, 1, rightColor);
  r.hline(0, HDR_H - 1, r.width, G1);
}

function boxText(r, x0, w, y, str, scale, color) {
  r.text(x0 + Math.trunc((w - r.textWidth(str, scale)) / 2), y, str, scale, color);
}

function rightText(r, xRight, y, str, minX, color) {
  let scale = 2;
  if (xRight - r.textWidth(str, scale) < minX) scale = 1;
  r.textRight(xRight, y, str, scale, color);
}

// ---------------------------------------------------------------- device

function drawDevice(r, state) {
  pageClear(r, state);
  header(r, 'DEVICE', pick(state.band, '2.4G'), G3);

  const name = pick(state.name, 'ELRS HELPER');
  r.textClip(8, 28, 152, name, 3, WHITE);
  r.text(8, 62, 'RF', 1, G3);
  r.text(8, 74, pick(state.band, '2.4G'), 2, ORANGE);
  r.text(78, 62, 'ANT', 1, G3);
  r.text(78, 74, pick(state.ant, 'SINGLE'), 2, WHITE);
  r.text(8, 104, `FW ${pick(state.fw, '3.5.0')}`, 1, G3);
  r.text(8, 116, `BAUD ${pick(state.baud, '1.87M')}`, 1, G3);

  r.fill(160, 24, 72, 103, WHITE);
  boxText(r, 160, 72, 30, 'MODEL', 1, BG);
  boxText(r, 160, 72, 54, pick(state.model, '12'), 5, ORANGE);
  boxText(r, 160, 72, 88, 'PRESS', 1, BG);
  boxText(r, 160, 72, 100, 'TO', 1, BG);
  boxText(r, 160, 72, 112, 'SELECT', 1, BG);
}

// ---------------------------------------------------------------- quick

// Rows are [label, state key, fallback]. Values may also be overridden per
// page and row through state.quick[page][row].
const QUICK_PAGES = [
  { tag: 'RF LINK', rows: [['TELE', 'telem', '1:64'], ['SWCH', 'switchMode', 'WIDE'], ['LINK', 'linkMode', 'NORMAL']] },
  { tag: 'RF POWER', rows: [['PWR', 'power', '100mW'], ['DYN', 'dynamic', 'ON'], ['FAN', 'fan', '45C']] },
  { tag: 'RF MODE', rows: [['BAND', 'band', '2.4G'], ['RATE', 'rate', '500Hz'], ['ANT', 'ant', 'SINGLE']] },
  { tag: 'VTX', rows: [['BAND', 'vtxBand', 'OFF'], ['CHAN', 'channel', '1'], ['PWR', 'vtxPower', '25mW'], ['PIT', 'pitmode', 'OFF']] },
  { tag: 'WIFI/BLE', rows: [['WIFI', 'wifi', 'OFF'], ['RXWIFI', 'rxWifi', 'OFF'], ['BPWIFI', 'bpWifi', 'OFF'], ['VRXWIFI', 'vrxWifi', 'OFF'], ['BLE', 'ble', 'OFF']] },
  { tag: 'BACKPACK', rows: [['BKPAK', 'backpack', 'OFF'], ['DVR', 'dvr', 'OFF'], ['DVR SRT', 'dvrStart', '0s'], ['DVR STP', 'dvrStop', '0s'], ['HT EN', 'htEnable', 'OFF'], ['HT ST', 'htChannel', '1'], ['TELE', 'telemetry', 'ESPNow'], ['VER', 'version', '3.5.0']] },
];

function quickRows(pageIndex, state) {
  const overrides = Array.isArray(state.quick?.[pageIndex]) ? state.quick[pageIndex] : [];
  return QUICK_PAGES[pageIndex].rows.map(([label, key, fallback], i) => [
    label,
    pick(overrides[i], pick(state[key], fallback)),
  ]);
}

function drawQuick(r, state, pageIndex) {
  pageClear(r, state);
  const def = QUICK_PAGES[pageIndex];
  header(r, def.tag, `${pageIndex + 1}/6`, G3);
  r.fill(6, 24, 1, 107, ORANGE);

  const rows = quickRows(pageIndex, state);
  const sel = clamp(Number.isInteger(state.selected) ? state.selected : 0, 0, rows.length - 1);
  const tall = rows.length > 4;
  const scale = tall ? 1 : 2;
  const top = tall ? 35 : 46;
  const step = tall ? 12 : 26;

  r.text(34, tall ? 23 : 27, `0${sel + 1}/${String(rows.length).padStart(2, '0')}`, 1, RED);
  rows.forEach(([label, value], i) => {
    const y = top + i * step;
    const selected = i === sel;
    if (selected) r.fill(30, y - 3, 202, 7 * scale + 4, ORANGE);
    const color = selected ? BG : WHITE;
    r.textClip(34, y, 168, label, scale, color);
    r.textRight(226, y, value, scale, color);
  });
}

// ---------------------------------------------------------------- model

function drawModel(r, state) {
  pageClear(r, state);
  header(r, 'MODEL', 'M1', G3);
  r.fill(6, 24, 1, 107, ORANGE);

  const model = pick(state.model, '12');
  const match = pick(state.match, 'OFF');
  r.text(34, 27, '01/02', 1, RED);

  r.fill(30, 46, 206, 28, ORANGE);
  r.text(34, 52, 'ID', 3, BG);
  r.textRight(226, 52, model, 3, BG);

  r.text(34, 88, 'MATCH', 2, G4);
  r.textRight(226, 88, match, 2, G3);
  r.text(34, 116, 'PRESS TO EDIT', 1, G3);
}

// ---------------------------------------------------------------- binding

function drawBinding(r, state) {
  pageClear(r, state);
  header(r, 'BINDING', 'UID', G3);

  const uid = pick(state.uid, '------------');
  r.textCenter(28, 'UID', 1, ORANGE);
  r.textCenter(38, uid, 2, WHITE);

  r.rect(8, 60, 104, 58, G2);
  r.rect(128, 60, 104, 58, G2);
  r.rect(6, 58, 108, 62, ORANGE);
  boxText(r, 8, 104, 80, 'BIND', 3, WHITE);
  ['SET', 'BINDING', 'PHRASE'].forEach((line, i) => {
    const x = 128 + Math.trunc((104 - r.textWidth(line, 2)) / 2);
    r.text(x, 70 + i * 16, line, 2, G3);
  });
}

// ---------------------------------------------------------------- profile

function drawProfile(r, state) {
  pageClear(r, state);
  header(r, 'PROFILE', '3 SLOTS', G3);

  const selected = clamp(Number.isInteger(state.profile) ? state.profile : 1, 0, 2);
  for (let i = 0; i < 3; i++) {
    const x = 3 + i * 77;
    const sel = i === selected;
    r.rect(x, 26, 74, 100, sel ? ORANGE : G2);
    r.fill(x + 2, 28, 70, 96, sel ? PANEL : BG);
    boxText(r, x, 74, 36, 'PROFILE', 1, sel ? WHITE : G3);
    boxText(r, x, 74, 50, `${i + 1}`, 5, sel ? ORANGE : WHITE);
    if (Array.isArray(state.profiles) && state.profiles[i] != null) {
      boxText(r, x, 74, 88, `M${String(state.profiles[i]).padStart(2, '0')}`, 2, WHITE);
      boxText(r, x, 74, 105, 'SAVED', 1, G3);
    } else {
      boxText(r, x, 74, 91, 'EMPTY', 1, G3);
    }
  }
}

// ---------------------------------------------------------------- monitor

function lqHistory(state, lq) {
  if (Array.isArray(state.history) && state.history.length > 1) return state.history;
  const out = [];
  for (let i = 0; i < 42; i++) {
    out.push(clamp(Math.round(lq + Math.sin(i / 3.2) * 14 - (i % 7) * 0.8), 0, 100));
  }
  return out;
}

function drawMonHome(r, state) {
  pageClear(r, state);
  const linked = state.link !== false;
  header(r, linked ? 'SNIFFER' : 'NO LINK', 'RX ONLY');

  const lq = clamp(Math.round(pick(state.lq, 87)), 0, 100);
  const rssi = Math.round(pick(state.rssi, -65));
  for (let y = 24; y < 106; y += 6) r.vline(112, y, 2, G1);

  r.text(6, 24, 'LQ', 2, G3);
  r.text(2, 38, linked ? `${lq}` : '---', 6, linked ? WHITE : G1);
  r.segBar(4, 84, 104, 4, 16, linked ? Math.round((lq * 16) / 100) : 0, WHITE, G1);
  r.text(4, 92, linked ? `-${Math.abs(rssi)}dBm` : 'NO SIGNAL', 2, G3);

  r.text(118, 25, 'RADIO', 2, G3);
  rightText(r, 234, 20, `${pick(state.radioFps, 250)}/s`, 182, WHITE);
  r.dashedHline(118, 46, 118, 2, 4, G1);

  r.text(118, 51, 'MOD', 2, G3);
  rightText(r, 234, 48, `${pick(state.moduleFps, 148)}/s`, 158, WHITE);
  r.dashedHline(118, 72, 118, 2, 4, G1);

  r.text(118, 77, 'SNR', 2, G3);
  rightText(r, 234, 72, linked ? `${pick(state.snr, 9)}` : '--', 158, WHITE);

  r.hline(0, 110, r.width, G1);
  r.graph(4, 112, 226, 20, lqHistory(state, lq), 0, 100, false, linked ? ORANGE : RED);
}

function drawMonStats(r, state) {
  pageClear(r, state);
  header(r, 'STATS', 'RX ONLY');

  const lib = pick(state.lib, 'ELRS');
  const rows = [
    ['RADIO', pick(state.radioFrames, 12450)],
    ['MODULE', pick(state.moduleFrames, 12431)],
    ['RATE', `${pick(state.rate, '500Hz')}`],
    ['LQ', `${pick(state.lq, 87)}%`],
    ['RSSI', `-${Math.abs(Math.round(pick(state.rssi, -65)))}dBm`],
    ['SNR', `${pick(state.snr, 9)}dB`],
    ['LIB', lib],
  ];
  rows.forEach(([label, value], i) => {
    const y = 28 + i * 15;
    r.text(10, y, label, 2, G3);
    rightText(r, 228, y, String(value), 120, WHITE);
  });
}

function drawMonChannels(r, state) {
  pageClear(r, state);
  header(r, 'CHANNELS', '16 CH');

  const channels = Array.isArray(state.channels) ? state.channels : [
    1720, 1720, 1720, 1720, 1000, 1000, 1500, 1500,
    1720, 1720, 1810, 1810, 1000, 1000, 1000, 1000,
  ];
  for (let i = 0; i < 16; i++) {
    const value = clamp(Number(channels[i]) || 0, 0, 2000);
    const x = 8 + i * 14;
    const barH = Math.round((value * 80) / 2000);
    r.fill(x, 120 - barH, 10, barH, i < 4 ? ORANGE : GREEN);
    r.fill(x, 120, 10, 4, G1);
    if (i % 4 === 0) r.text(x, 126, `${i + 1}`, 1, G3);
  }
}

function drawMonRaw(r, state) {
  pageClear(r, state);
  header(r, 'RAW', 'RX ONLY');

  const fallback = [
    'AA 55 10 01 00 03 2E',
    'C8 00 00 00 00 00 00',
    'EE 10 00 14 00 00 00',
    'EA 10 00 00 00 00 00',
    'EC 08 00 00 00 00 00',
    'C8 00 01 00 00 00 00',
  ];
  const lines = Array.isArray(state.raw) && state.raw.length ? state.raw : fallback;
  lines.slice(0, 7).forEach((line, i) => {
    r.text(10, 27 + i * 15, String(line), 2, i === 0 ? ORANGE : G3);
  });
}

// ---------------------------------------------------------------- registry

const entry = (id, name, draw) => ({ id, name, draw });

export const SCENES = [
  entry('device', 'Device', drawDevice),
  entry('quick0', 'Quick: RF Link', (r, s) => drawQuick(r, s, 0)),
  entry('quick1', 'Quick: RF Power', (r, s) => drawQuick(r, s, 1)),
  entry('quick2', 'Quick: RF Mode', (r, s) => drawQuick(r, s, 2)),
  entry('quick3', 'Quick: VTX', (r, s) => drawQuick(r, s, 3)),
  entry('quick4', 'Quick: WiFi/BLE', (r, s) => drawQuick(r, s, 4)),
  entry('quick5', 'Quick: Backpack', (r, s) => drawQuick(r, s, 5)),
  entry('model', 'Model', drawModel),
  entry('binding', 'Binding', drawBinding),
  entry('profile', 'Profile', drawProfile),
  entry('monHome', 'Monitor: Home', drawMonHome),
  entry('monStats', 'Monitor: Stats', drawMonStats),
  entry('monChannels', 'Monitor: Channels', drawMonChannels),
  entry('monRaw', 'Monitor: Raw', drawMonRaw),
];

const BY_ID = new Map(SCENES.map((scene) => [scene.id, scene]));

/** Draw a scene by id; throws on ids that the firmware cannot reach. */
export function drawScene(id, raster, state = {}) {
  const scene = BY_ID.get(id);
  if (!scene) throw new Error(`unknown scene: ${id}`);
  scene.draw(raster, state);
}
