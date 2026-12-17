import test from 'node:test';
import assert from 'node:assert/strict';
import {
  MAGIC,
  VERSION,
  ASSET_TYPE,
  ASSET_FORMAT,
  HEADER_BYTES,
  ENTRY_BYTES,
  THEME_BYTES,
  THEME_BYTES_V1,
  THEME_BYTES_V2,
  THEME_BYTES_V3,
  UI_STYLE,
  crc32,
  packContainer,
  parseContainer,
  packTheme,
  parseTheme,
} from '../js/format.js';

function u16At(bytes, offset) {
  return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength).getUint16(offset, true);
}

function u32At(bytes, offset) {
  return new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength).getUint32(offset, true);
}

test('crc32 matches the IEEE known-answer vector', () => {
  assert.equal(crc32(new TextEncoder().encode('123456789')), 0xcbf43926);
});

test('container round-trips one image entry byte for byte', () => {
  const payload = Uint8Array.from([1, 2, 3, 4, 5, 6]);
  const bytes = packContainer([
    {
      type: ASSET_TYPE.IMAGE,
      format: ASSET_FORMAT.PAL8,
      flags: 4,
      width: 2,
      height: 3,
      frameCount: 1,
      fpsX10: 25,
      name: 'bg0',
      data: payload,
    },
  ]);

  const parsed = parseContainer(bytes);
  assert.equal(parsed.header.magic, MAGIC);
  assert.equal(parsed.header.version, VERSION);
  assert.equal(parsed.header.entryCount, 1);
  assert.equal(parsed.header.totalLen, bytes.length);
  assert.equal(parsed.header.crc32, u32At(bytes, 12));
  assert.deepEqual(parsed.header.reserved, [0, 0, 0]);

  assert.equal(parsed.entries.length, 1);
  const entry = parsed.entries[0];
  assert.equal(entry.type, ASSET_TYPE.IMAGE);
  assert.equal(entry.format, ASSET_FORMAT.PAL8);
  assert.equal(entry.flags, 4);
  assert.equal(entry.width, 2);
  assert.equal(entry.height, 3);
  assert.equal(entry.frameCount, 1);
  assert.equal(entry.fpsX10, 25);
  assert.equal(entry.name, 'bg0');
  assert.equal(entry.length, payload.length);
  assert.deepEqual(entry.data, payload);
});

test('a flipped payload byte makes parseContainer reject the crc', () => {
  const bytes = packContainer([
    {
      type: ASSET_TYPE.THEME,
      format: 0,
      width: 0,
      height: 0,
      frameCount: 0,
      fpsX10: 0,
      name: 't',
      data: new Uint8Array(32),
    },
  ]);

  assert.doesNotThrow(() => parseContainer(bytes));
  bytes[bytes.length - 1] ^= 0xff;
  assert.throws(() => parseContainer(bytes), /crc/i);
});

test('an empty entry list produces a valid 28-byte container', () => {
  const bytes = packContainer([]);

  assert.equal(bytes.length, HEADER_BYTES);
  assert.equal(bytes.length, 28);
  assert.equal(u32At(bytes, 0), MAGIC);
  assert.equal(u16At(bytes, 4), VERSION);
  assert.equal(u16At(bytes, 6), 0);
  assert.equal(u32At(bytes, 8), 28);

  // CRC covers [0..12) + [16..28): magic, version, count, total_len, reserved.
  const covered = new Uint8Array(24);
  covered.set(bytes.subarray(0, 12));
  covered.set(bytes.subarray(16, 28), 12);
  assert.equal(u32At(bytes, 12), crc32(covered));

  const parsed = parseContainer(bytes);
  assert.equal(parsed.entries.length, 0);
  assert.equal(parsed.header.entryCount, 0);
  assert.equal(parsed.header.totalLen, 28);
});

test('parseContainer throws when total_len is larger than the buffer', () => {
  const bytes = packContainer([]);
  new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength).setUint32(8, 4096, true);
  assert.throws(() => parseContainer(bytes), /total_len/i);
});

test('entry payloads start on 4-byte boundaries', () => {
  const payloads = [
    Uint8Array.from([9]),
    Uint8Array.from([8, 7]),
    Uint8Array.from([6, 5, 4]),
  ];
  const bytes = packContainer(
    payloads.map((data, index) => ({
      type: ASSET_TYPE.IMAGE,
      format: ASSET_FORMAT.PAL8,
      name: `img${index}`,
      data,
    })),
  );
  const parsed = parseContainer(bytes);

  assert.equal(bytes.length % 4, 0);
  for (const entry of parsed.entries) assert.equal(entry.offset % 4, 0);
  assert.deepEqual(
    parsed.entries.map((entry) => entry.offset),
    [148, 152, 156],
  );
  assert.equal(parsed.header.totalLen, 160);
  parsed.entries.forEach((entry, index) => {
    assert.deepEqual(entry.data, payloads[index]);
  });
});

test('parseContainer rejects bad magic and version', () => {
  const badMagic = packContainer([]);
  badMagic[0] ^= 0xff;
  assert.throws(() => parseContainer(badMagic), /magic/i);

  const badVersion = packContainer([]);
  new DataView(badVersion.buffer, badVersion.byteOffset, badVersion.byteLength).setUint16(4, 2, true);
  assert.throws(() => parseContainer(badVersion), /version/i);
});

test('packTheme writes the 90-byte v1 struct at the documented offsets', () => {
  const sceneBg = Array(25).fill(0xff);
  sceneBg[3] = 0x80 | 1; // animation-backed scene
  sceneBg[4] = 2; // static image index
  const sceneDim = Array(25).fill(0);
  sceneDim[5] = 96;

  const cfg = {
    version: 1,
    pageCount: 6,
    quickRows: 3,
    pageOrder: [2, 1, 0, 3, 4, 5],
    sceneBg,
    sceneDim,
    quickRowOrder: [5, 2, 1],
    colors: {
      bg: 0xf800,
      panel: 0x1234,
      accent: 0x07e0,
      alert: 0x001f,
      text: 0xffff,
      textDim: 0x7bef,
    },
  };
  const bytes = packTheme(cfg);

  assert.equal(bytes.length, THEME_BYTES_V1);
  assert.equal(bytes.length, 90);
  assert.equal(bytes[0], 1);
  assert.equal(bytes[1], 6);
  assert.equal(bytes[2], 3);
  assert.equal(bytes[3], 0xff);   // fontIndex: 0xFF means the built-in font
  assert.deepEqual(Array.from(bytes.subarray(4, 10)), [2, 1, 0, 3, 4, 5]);
  assert.equal(bytes[20 + 3], 0x81);
  assert.equal(bytes[20 + 4], 2);
  assert.equal(bytes[45 + 5], 96);
  assert.deepEqual(Array.from(bytes.subarray(70, 73)), [5, 2, 1]);
  assert.equal(u16At(bytes, 78), 0xf800);
  assert.equal(u16At(bytes, 80), 0x1234);
  assert.equal(u16At(bytes, 82), 0x07e0);
  assert.equal(u16At(bytes, 84), 0x001f);
  assert.equal(u16At(bytes, 86), 0xffff);
  assert.equal(u16At(bytes, 88), 0x7bef);
});

test('parseTheme returns the fields written by packTheme', () => {
  const sceneBg = Array(25).fill(0xff);
  sceneBg[0] = 0x80 | 7;
  const cfg = {
    version: 1,
    pageCount: 6,
    quickRows: 8,
    pageOrder: [5, 4, 3, 2, 1, 0],
    sceneBg,
    sceneDim: Array(25).fill(32),
    quickRowOrder: [0, 1, 2, 3, 4, 5, 6, 7],
    colors: { bg: 0, panel: 1, accent: 2, alert: 3, text: 4, textDim: 5 },
  };

  const parsed = parseTheme(packTheme(cfg));
  assert.equal(parsed.version, 1);
  assert.equal(parsed.pageCount, 6);
  assert.equal(parsed.quickRows, 8);
  assert.equal(parsed.fontIndex, 0xff);
  assert.deepEqual(parsed.pageOrder, [5, 4, 3, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0]);
  assert.deepEqual(parsed.sceneBg, sceneBg);
  assert.deepEqual(parsed.sceneDim, Array(25).fill(32));
  assert.deepEqual(parsed.quickRowOrder, [0, 1, 2, 3, 4, 5, 6, 7]);
  assert.deepEqual(parsed.colors, { bg: 0, panel: 1, accent: 2, alert: 3, text: 4, textDim: 5 });
  // A v1 payload has no style byte, so the parser reports the classic layout.
  assert.equal(parsed.uiStyle, UI_STYLE.classic);
  assert.equal(parsed.animSpeed, 100);
  assert.equal(parsed.animCurve, 0);
});

test('parseTheme rejects short and wrong-version payloads; fontIndex is accepted', () => {
  assert.throws(() => parseTheme(new Uint8Array(89)), /short/i);

  // Version 2 requires the trailing style byte, so a bare 90-byte payload that
  // claims v2 is malformed rather than silently treated as classic.
  const truncatedV2 = new Uint8Array(90);
  truncatedV2[0] = 2;
  assert.throws(() => parseTheme(truncatedV2), /style byte/i);

  // Version 3 also requires its two motion bytes.
  const truncatedV3 = new Uint8Array(92);
  truncatedV3[0] = 3;
  assert.throws(() => parseTheme(truncatedV3), /motion bytes/i);

  // An unknown version is rejected.
  const wrongVersion = new Uint8Array(91);
  wrongVersion[0] = 7;
  assert.throws(() => parseTheme(wrongVersion), /version/i);

  const withFont = packTheme({ fontIndex: 2 });
  assert.equal(parseTheme(withFont).fontIndex, 2);

  // Extra trailing bytes are tolerated, matching the firmware's length check.
  const longer = new Uint8Array(100);
  longer.set(packTheme({}));
  assert.doesNotThrow(() => parseTheme(longer));
});

test('parseTheme reads the v2 style byte and rejects unknown styles', () => {
  /*
   * The firmware accepts only 0 and 1 and rejects the whole payload otherwise.
   * If the parser ignored the style byte, every v2 payload would report classic
   * and the firmware would disagree; that mutation previously stayed green.
   */
  const elrs = packTheme({ version: 2, uiStyle: UI_STYLE.elrs });
  assert.equal(parseTheme(elrs).uiStyle, UI_STYLE.elrs);

  const classic = packTheme({ version: 2, uiStyle: UI_STYLE.classic });
  assert.equal(parseTheme(classic).uiStyle, UI_STYLE.classic);

  const bad = packTheme({ version: 2, uiStyle: UI_STYLE.elrs });
  bad[90] = 2;
  assert.throws(() => parseTheme(bad), /style/i);

  bad[90] = 0x7f;
  assert.throws(() => parseTheme(bad), /style/i);

  // A v1 payload has no style byte and reports classic.
  assert.equal(parseTheme(packTheme({ version: 1 })).uiStyle, UI_STYLE.classic);
});

test('parseTheme reads the v3 motion bytes after the style byte', () => {
  const v3 = packTheme({
    version: 3,
    uiStyle: UI_STYLE.elrs,
    animSpeed: 175,
    animCurve: 3,
  });
  assert.equal(v3.length, THEME_BYTES_V3);
  assert.equal(v3[THEME_BYTES_V1], UI_STYLE.elrs);
  assert.equal(v3[THEME_BYTES_V2], 175);
  assert.equal(v3[THEME_BYTES_V2 + 1], 3);

  const parsed = parseTheme(v3);
  assert.equal(parsed.version, 3);
  assert.equal(parsed.uiStyle, UI_STYLE.elrs);
  assert.equal(parsed.animSpeed, 175);
  assert.equal(parsed.animCurve, 3);

  // v2 payloads keep their old defaults even when more bytes trail them.
  const withTrail = packTheme({ version: 2, uiStyle: UI_STYLE.elrs });
  const padded = new Uint8Array(93);
  padded.set(withTrail);
  padded[THEME_BYTES_V2] = 200;
  padded[THEME_BYTES_V2 + 1] = 4;
  const v2Parsed = parseTheme(padded);
  assert.equal(v2Parsed.animSpeed, 100);
  assert.equal(v2Parsed.animCurve, 0);

  // Out-of-contract motion bytes are rejected, matching the firmware.
  const badCurve = packTheme({ version: 3 });
  badCurve[THEME_BYTES_V2 + 1] = 9;
  assert.throws(() => parseTheme(badCurve), /curve/i);

  const badSpeed = packTheme({ version: 3 });
  badSpeed[THEME_BYTES_V2] = 10;
  assert.throws(() => parseTheme(badSpeed), /speed/i);
});

test('packTheme refuses versions and motion values outside the contract', () => {
  assert.throws(() => packTheme({ version: 0 }), /version/i);
  assert.throws(() => packTheme({ version: 4 }), /version/i);
  assert.throws(() => packTheme({ version: 2, uiStyle: 2 }), /uiStyle/i);
  assert.throws(() => packTheme({ version: 2, uiStyle: -1 }), /uiStyle/i);
  assert.throws(() => packTheme({ version: 3, animSpeed: 24 }), /animSpeed/i);
  assert.throws(() => packTheme({ version: 3, animSpeed: 251 }), /animSpeed/i);
  assert.throws(() => packTheme({ version: 3, animSpeed: 100.5 }), /animSpeed/i);
  assert.throws(() => packTheme({ version: 3, animCurve: 5 }), /animCurve/i);
  // Versions 1, 2 and 3 are valid, with the documented lengths.
  assert.equal(packTheme({ version: 1 }).length, 90);
  assert.equal(packTheme({ version: 2 }).length, 91);
  assert.equal(packTheme({ version: 3 }).length, 93);
  // The default version carries style and motion; defaults keep the old look.
  const defaults = packTheme({});
  assert.equal(defaults[0], 3);
  assert.equal(defaults[THEME_BYTES_V2], 100);
  assert.equal(defaults[THEME_BYTES_V2 + 1], 0);
});

test('packContainer references the exported field sizes', () => {
  assert.equal(HEADER_BYTES, 28);
  assert.equal(ENTRY_BYTES, 40);
  // THEME_BYTES is what the editor writes by default: v3, struct + style + motion.
  assert.equal(THEME_BYTES, THEME_BYTES_V3);
  assert.equal(THEME_BYTES_V1, 90);
  assert.equal(THEME_BYTES_V2, 91);
  assert.equal(THEME_BYTES_V3, 93);
  assert.equal(ASSET_TYPE.ANIM, 3);
  assert.equal(ASSET_FORMAT.PAL4_RLE, 4);
});
