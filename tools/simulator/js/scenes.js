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

const entry = (id, name, draw) => ({ id, name, draw });

export const SCENES = [
  entry('device', 'Device', drawDevice),
  entry('quick0', 'Quick: RF Link', (r, s) => drawQuick(r, s, 0)),
  entry('quick1', 'Quick: RF Power', (r, s) => drawQuick(r, s, 1)),
  entry('quick2', 'Quick: RF Mode', (r, s) => drawQuick(r, s, 2)),
  entry('quick3', 'Quick: VTX', (r, s) => drawQuick(r, s, 3)),
  entry('quick4', 'Quick: WiFi/BLE', (r, s) => drawQuick(r, s, 4)),
  entry('quick5', 'Quick: Backpack', (r, s) => drawQuick(r, s, 5)),
];

const BY_ID = new Map(SCENES.map((scene) => [scene.id, scene]));

/** Draw a scene by id; throws on ids that the firmware cannot reach. */
export function drawScene(id, raster, state = {}) {
  const scene = BY_ID.get(id);
  if (!scene) throw new Error(`unknown scene: ${id}`);
  scene.draw(raster, state);
}
