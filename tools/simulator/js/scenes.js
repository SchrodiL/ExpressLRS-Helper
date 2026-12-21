/*
 * Fallback scenes for the theme editor.
 *
 * The live preview and the left-hand page cards are normally rendered by the
 * real firmware UI (vendor/ui.rv32.elf on the in-page RV32 CPU), so they agree
 * with the device. These representative drawings are only used while that ELF
 * is loading or if it cannot run at all. Only pages the firmware can actually
 * reach are listed; SC_DASH, SC_LINK, SC_SCOPE and SC_HOPS are unreachable from
 * the device page.
 *
 * The layouts are representative, not pixel-parity copies of v2_ui.c: the
 * golden test pins the raster primitives, while these pages show theme colours
 * and typography in a familiar arrangement. Both firmware UI styles are drawn:
 * classic (dark chip header) and ELRS (full-width header bar, list rows, value
 * chips/tiles), using the selected theme palette.
 */

import {
  BG, PANEL, G3, WHITE, ORANGE, RED,
} from './raster.js';
import { rgb565 } from './color.js';

const HDR_H = 20;

function pick(value, fallback) {
  return value === undefined || value === null || value === '' ? fallback : value;
}

function clamp(value, lo, hi) {
  return Math.min(hi, Math.max(lo, value));
}

const DEFAULT_THEME = Object.freeze({
  style: 0,
  bg: BG,
  panel: PANEL,
  accent: ORANGE,
  alert: RED,
  text: WHITE,
  textDim: G3,
  line: G3,
});

const ELRS_FALLBACK = Object.freeze({
  bg: rgb565(240, 242, 246),
  panel: rgb565(24, 66, 108),
  accent: rgb565(0, 106, 186),
  alert: rgb565(214, 96, 16),
  text: rgb565(26, 30, 36),
  textDim: rgb565(128, 134, 144),
});

function themeOf(state = {}) {
  const style = state.uiStyle === 1 ? 1 : 0;
  const fallback = style === 1 ? ELRS_FALLBACK : DEFAULT_THEME;
  const p = state.palette ?? {};
  return {
    style,
    bg: pick(p.bg, fallback.bg),
    panel: pick(p.panel, fallback.panel),
    accent: pick(p.accent, fallback.accent),
    alert: pick(p.alert, fallback.alert),
    text: pick(p.text, fallback.text),
    textDim: pick(p.textDim, fallback.textDim),
    line: pick(p.textDim, fallback.textDim),
  };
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

// ---------------------------------------------------------------- classic

// Shared classic header: accent chip, title at scale 2, optional right label
// and the one-pixel rule the firmware places at y = 19.
function header(r, title, right, c) {
  r.fill(5, 6, 7, 7, c.accent);
  r.text(16, 2, title, 2, c.text);
  if (right) r.textRight(236, 2, right, 1, c.accent);
  r.hline(0, HDR_H - 1, r.width, c.line);
}

function boxText(r, x0, w, y, str, scale, color) {
  r.text(x0 + Math.trunc((w - r.textWidth(str, scale)) / 2), y, str, scale, color);
}

function drawDevice(r, state, c = DEFAULT_THEME) {
  pageClear(r, state, c.bg);
  header(r, 'DEVICE', pick(state.band, '2.4G'), c);

  const name = pick(state.name, 'ELRS HELPER');
  r.textClip(8, 28, 152, name, 3, c.text);
  r.text(8, 62, 'RF', 1, c.textDim);
  r.text(8, 74, pick(state.band, '2.4G'), 2, c.accent);
  r.text(78, 62, 'ANT', 1, c.textDim);
  r.text(78, 74, pick(state.ant, 'SINGLE'), 2, c.text);
  r.text(8, 104, `FW ${pick(state.fw, '3.5.0')}`, 1, c.textDim);
  r.text(8, 116, `BAUD ${pick(state.baud, '1.87M')}`, 1, c.textDim);

  r.fill(160, 24, 72, 103, c.panel);
  boxText(r, 160, 72, 30, 'MODEL', 1, c.textDim);
  boxText(r, 160, 72, 54, pick(state.model, '12'), 5, c.accent);
  boxText(r, 160, 72, 88, 'PRESS', 1, c.textDim);
  boxText(r, 160, 72, 100, 'TO', 1, c.textDim);
  boxText(r, 160, 72, 112, 'SELECT', 1, c.textDim);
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

function drawQuick(r, state, pageIndex, c = DEFAULT_THEME) {
  pageClear(r, state, c.bg);
  const def = QUICK_PAGES[pageIndex];
  header(r, def.tag, `${pageIndex + 1}/6`, c);
  r.fill(6, 24, 1, 107, c.accent);

  const rows = quickRows(pageIndex, state);
  const sel = clamp(Number.isInteger(state.selected) ? state.selected : 0, 0, rows.length - 1);
  const tall = rows.length > 4;
  const scale = tall ? 1 : 2;
  const top = tall ? 35 : 46;
  const step = tall ? 12 : 26;

  r.text(34, tall ? 23 : 27, `0${sel + 1}/${String(rows.length).padStart(2, '0')}`, 1, c.alert);
  rows.forEach(([label, value], i) => {
    const y = top + i * step;
    const selected = i === sel;
    if (selected) r.fill(30, y - 3, 202, 7 * scale + 4, c.accent);
    const color = selected ? c.bg : c.text;
    r.textClip(34, y, 168, label, scale, color);
    r.textRight(226, y, value, scale, color);
  });
}

// ---------------------------------------------------------------- ELRS

function elrsHeader(r, title, right, c) {
  r.fill(0, 0, r.width, 19, c.panel);
  r.textClip(6, 3, 172, title, 2, c.text);
  if (right) r.textRight(234, 7, right, 1, c.accent);
  r.hline(0, 18, r.width, c.accent);
}

function elrsRow(r, y, label, value, c, selected = false, rowH = 15) {
  if (selected) r.fill(0, y - 1, r.width, rowH, c.accent);
  const labelColor = selected ? c.bg : c.textDim;
  const valueColor = selected ? c.bg : c.accent;
  r.textClip(6, y + 4, 110, label, 1, labelColor);
  r.textRight(232, y + 1, value, 2, valueColor);
}

function drawDeviceElrs(r, state, c = ELRS_FALLBACK) {
  pageClear(r, state, c.bg);
  elrsHeader(r, 'ELRS 2.4G', pick(state.band, '2.4G'), c);
  const rows = [
    ['RSSI', pick(state.rssi, '-62')],
    ['LQ', pick(state.lq, '100')],
    ['Power', pick(state.power, '250mW')],
    ['Battery', pick(state.battery, '12.3V')],
  ];
  rows.forEach(([label, value], i) => {
    const y = 22 + i * 15;
    elrsRow(r, y, label, value, c);
    r.hline(0, y + 14, r.width, c.line);
  });
  const labels = ['TX PWR', 'VTX', 'MODEL'];
  const values = [pick(state.power, '250mW'), pick(state.vtx, 'OFF'), pick(state.model, '12')];
  labels.forEach((label, i) => {
    const x = 6 + i * 78;
    r.fill(x, 90, 72, 26, c.panel);
    r.text(x + 4, 94, label, 1, c.textDim);
    r.textClip(x + 4, 102, x + 68, values[i], 2, c.accent);
  });
}

function drawQuickElrs(r, state, pageIndex, c = ELRS_FALLBACK) {
  pageClear(r, state, c.bg);
  const def = QUICK_PAGES[pageIndex];
  elrsHeader(r, def.tag, `${pageIndex + 1}/6`, c);
  const rows = quickRows(pageIndex, state);
  const sel = clamp(Number.isInteger(state.selected) ? state.selected : 0, 0, rows.length - 1);
  const compact = rows.length > 4;
  const top = 24;
  const rowH = compact ? 12 : 20;
  const valueScale = compact ? 1 : 2;
  rows.forEach(([label, value], i) => {
    const y = top + i * rowH;
    const selected = i === sel;
    if (selected) {
      r.fill(0, y - 1, r.width, rowH, c.accent);
    } else if (i < rows.length - 1) {
      r.hline(0, y + rowH - 1, r.width, c.line);
    }
    const labelColor = selected ? c.bg : c.textDim;
    const valueColor = selected ? c.bg : c.accent;
    r.textClip(6, y + (compact ? 2 : 5), 108, label, 1, labelColor);
    r.textRight(232, y + (compact ? 2 : 3), value, valueScale, valueColor);
  });
  r.hline(0, 124, r.width, c.line);
}

// ---------------------------------------------------------------- registry

const entry = (id, name, draw) => ({ id, name, draw });

export const SCENES = [
  entry('device', 'Device', drawDevice),
  entry('quick0', 'Quick: RF Link', (r, s, c) => drawQuick(r, s, 0, c)),
  entry('quick1', 'Quick: RF Power', (r, s, c) => drawQuick(r, s, 1, c)),
  entry('quick2', 'Quick: RF Mode', (r, s, c) => drawQuick(r, s, 2, c)),
  entry('quick3', 'Quick: VTX', (r, s, c) => drawQuick(r, s, 3, c)),
  entry('quick4', 'Quick: WiFi/BLE', (r, s, c) => drawQuick(r, s, 4, c)),
  entry('quick5', 'Quick: Backpack', (r, s, c) => drawQuick(r, s, 5, c)),
];

const BY_ID = new Map(SCENES.map((scene) => [scene.id, scene]));

/** Draw a scene by id; throws on ids that the firmware cannot reach. */
export function drawScene(id, raster, state = {}) {
  const scene = BY_ID.get(id);
  if (!scene) throw new Error(`unknown scene: ${id}`);
  const theme = themeOf(state);
  if (theme.style === 1) {
    if (id === 'device') {
      drawDeviceElrs(raster, state, theme);
    } else {
      drawQuickElrs(raster, state, Number(id.slice('quick'.length)), theme);
    }
    return;
  }
  scene.draw(raster, state, theme);
}
