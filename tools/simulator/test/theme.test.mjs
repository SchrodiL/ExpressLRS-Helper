import test from 'node:test';
import assert from 'node:assert/strict';

import {
  ASSET_FORMAT,
  ASSET_TYPE,
  THEME_BYTES,
  parseContainer,
  parseTheme,
} from '../js/format.js';
import { readU16, readU32 } from '../js/bytes.js';
import { rleDecode } from '../js/rle.js';
import {
  CAPACITY,
  DEFAULT_PAGE_ORDER,
  NO_BG,
  MAX_QUICK_ROWS,
  THEME_PRESETS,
  createThemeModel,
  fitImageData,
  presetForModel,
  sceneIndexOf,
} from '../js/theme.js';

function solidImage(width, height, r, g, b) {
  const data = new Uint8ClampedArray(width * height * 4);
  for (let i = 0; i < width * height; i++) {
    data[i * 4] = r;
    data[i * 4 + 1] = g;
    data[i * 4 + 2] = b;
    data[i * 4 + 3] = 255;
  }
  return { width, height, data };
}

function gradientImage(width, height) {
  const data = new Uint8ClampedArray(width * height * 4);
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      const o = (y * width + x) * 4;
      data[o] = Math.round((x * 255) / Math.max(1, width - 1));
      data[o + 1] = Math.round((y * 255) / Math.max(1, height - 1));
      data[o + 2] = 64;
      data[o + 3] = 255;
    }
  }
  return { width, height, data };
}

test('budget reports the 0xA0000 assets partition capacity', () => {
  const model = createThemeModel();
  const budget = model.budget();

  assert.equal(budget.capacity, 0xa0000);
  assert.equal(budget.capacity, 655360);
  assert.equal(CAPACITY, 0xa0000);
  assert.ok(budget.used > 0);
  assert.ok(budget.used < budget.capacity);
  assert.deepEqual(budget.items[0], { name: 'theme', bytes: THEME_BYTES });
  assert.equal(THEME_BYTES, 93, 'the editor writes a v3 payload with style and motion bytes');
});

test('addImage grows the budget and removeImage shrinks it again', () => {
  const model = createThemeModel();
  const empty = model.budget().used;

  const index = model.addImage(solidImage(8, 8, 255, 0, 0), 'red');
  assert.equal(index, 0);
  assert.equal(model.assets.length, 1);
  const withOne = model.budget().used;
  assert.ok(withOne > empty, `${withOne} should exceed ${empty}`);

  model.addImage(gradientImage(12, 8), 'gradient');
  const withTwo = model.budget().used;
  assert.ok(withTwo > withOne);

  model.removeImage(1);
  assert.equal(model.assets.length, 1);
  assert.equal(model.budget().used, withOne);

  model.removeImage(0);
  assert.equal(model.budget().used, empty);
});

test('addImage copies the source so later caller edits do not leak in', () => {
  const model = createThemeModel();
  const source = solidImage(4, 4, 0, 0, 255);
  model.addImage(source, 'blue');
  source.data.fill(0);

  assert.equal(model.assets[0].source.data[2], 255);
  assert.equal(model.assets[0].fitted.width, 240);
  assert.equal(model.assets[0].fitted.height, 135);
});

test('addImage keeps a display name while the wire name stays ASCII', () => {
  const model = createThemeModel();
  model.addImage(solidImage(4, 4, 255, 255, 255), '背景 1');
  assert.equal(model.assets[0].displayName, '背景 1');
  assert.equal(model.assets[0].name, '__ 1');
});

test('assign writes the image namespace and the animation namespace', () => {
  const model = createThemeModel();
  const device = sceneIndexOf('device');
  assert.equal(device, 0);

  assert.equal(model.assign('device', { image: 3 }), 3);
  assert.equal(model.sceneBg[device], 3);
  assert.equal(model.sceneBgFor('device'), 3);

  assert.equal(model.assign('device', { anim: 2 }), 0x82);
  assert.equal(model.sceneBg[device], 0x82);
  assert.equal(model.sceneBgFor('device'), 0x82);

  // Raw encoded values pass through, and null clears the assignment.
  assert.equal(model.assign('device', 7), 7);
  assert.equal(model.assign('device', null), NO_BG);
  assert.equal(model.sceneBg[device], NO_BG);

  assert.throws(() => model.assign('device', { anim: 128 }), /animation index/);
  assert.throws(() => model.assign('device', { image: -1 }), /image index/);
  assert.throws(() => model.assign('device', 256), /0\.\.255/);
  assert.throws(() => model.assign('nope', 0), /unknown scene/);
});

test('all six quick pages map to the firmware QUICK scene', () => {
  const model = createThemeModel();
  assert.equal(sceneIndexOf('quick0'), 2);
  assert.equal(sceneIndexOf('quick5'), 2);

  model.assign('quick3', { image: 1 });
  assert.equal(model.sceneBg[2], 1);
  assert.equal(model.sceneBgFor('quick0'), 1);
});

test('removeImage repairs references to shifted and removed images', () => {
  const model = createThemeModel();
  model.addImage(solidImage(4, 4, 255, 0, 0), 'a');
  model.addImage(solidImage(4, 4, 0, 255, 0), 'b');
  model.addImage(solidImage(4, 4, 0, 0, 255), 'c');

  model.assign('device', { image: 2 });
  model.assign('binding', { image: 1 });
  model.assign('model', { anim: 0 });

  model.removeImage(1); // drop 'b'
  assert.equal(model.sceneBgFor('device'), 1);
  assert.equal(model.sceneBgFor('binding'), NO_BG);
  assert.equal(model.sceneBgFor('model'), 0x80);
});

test('buildContainer carries one THEME entry and one IMAGE entry per asset', () => {
  const model = createThemeModel();
  model.addImage(solidImage(8, 8, 255, 0, 0), 'red');
  model.addImage(gradientImage(16, 9), 'a very long image name');

  const bytes = model.buildContainer();
  const parsed = parseContainer(bytes);

  const themes = parsed.entries.filter((entry) => entry.type === ASSET_TYPE.THEME);
  const images = parsed.entries.filter((entry) => entry.type === ASSET_TYPE.IMAGE);

  assert.equal(themes.length, 1);
  assert.equal(themes[0].data.length, THEME_BYTES);
  assert.equal(images.length, model.assets.length);
  assert.equal(images.length, 2);

  for (const image of images) {
    assert.equal(image.format, ASSET_FORMAT.PAL8_RLE);
    assert.equal(image.width, 240);
    assert.equal(image.height, 135);
    assert.equal(image.frameCount, 1);
    assert.ok(image.flags > 0 && image.flags <= 256);
    assert.ok(image.data.length >= image.flags * 2 + 4);
  }

  // packContainer stores at most 16 name bytes.
  assert.ok(images[1].name.length <= 16);
  assert.ok(images[1].name.startsWith('a very long'));
});

test('packed image payloads share one palette and decode to 240x135', () => {
  const model = createThemeModel();
  model.addImage(gradientImage(32, 18), 'gradient');

  const parsed = parseContainer(model.buildContainer());
  const image = parsed.entries.find((entry) => entry.type === ASSET_TYPE.IMAGE);
  assert.ok(image);

  const paletteCount = image.flags;
  const paletteBytes = paletteCount * 2;
  for (let i = 0; i < paletteCount; i++) {
    assert.doesNotThrow(() => readU16(image.data, i * 2));
  }

  const streamLength = readU32(image.data, paletteBytes);
  assert.equal(streamLength, image.data.length - paletteBytes - 4);

  const indices = rleDecode(
    image.data.subarray(paletteBytes + 4, paletteBytes + 4 + streamLength),
    240 * 135,
  );
  assert.equal(indices.length, 240 * 135);
  assert.ok(indices.every((value) => value < paletteCount));
  assert.ok(indices.some((value) => value > 0));
});

test('themeBytes is a v3 payload and parseTheme round-trips pageOrder', () => {
  const model = createThemeModel();
  assert.deepEqual(model.pageOrder.slice(0, 6), [...DEFAULT_PAGE_ORDER]);

  model.setPageOrder([3, 2, 1, 0, 5, 4]);
  const bytes = model.themeBytes();
  assert.equal(bytes.length, THEME_BYTES);
  assert.equal(bytes.length, 93);

  const parsed = parseTheme(bytes);
  assert.equal(parsed.version, 3);
  assert.equal(parsed.pageCount, 6);
  assert.equal(parsed.quickRows, 8);
  assert.deepEqual(parsed.pageOrder.slice(0, 6), [3, 2, 1, 0, 5, 4]);
  assert.deepEqual(parsed.quickRowOrder, [0, 1, 2, 3, 4, 5, 6, 7]);
  assert.equal(parsed.animSpeed, 100);
  assert.equal(parsed.animCurve, 0);
  assert.equal(parsed.sceneBg.length, 25);
  assert.ok(parsed.sceneBg.every((value) => value === NO_BG));
});

test('page order moves preserve the six distinct quick pages', () => {
  const model = createThemeModel();
  model.movePage(0, 5);
  assert.deepEqual(model.pageOrder.slice(0, 6), [1, 0, 3, 4, 5, 2]);

  assert.throws(() => model.setPageOrder([0, 1, 2, 3, 4]), /6 entries/);
  assert.throws(() => model.setPageOrder([0, 1, 2, 3, 4, 4]), /repeat/);
  assert.throws(() => model.setPageOrder([0, 1, 2, 3, 4, 6]), /quick page/);
});

test('scene dim is clamped per scene and survives packing', () => {
  const model = createThemeModel();
  model.setSceneDim('device', 300);
  model.setSceneDim('profile', -5);
  assert.equal(model.sceneDimFor('device'), 255);
  assert.equal(model.sceneDimFor('profile'), 0);

  model.setSceneDim('device', 96);
  const parsed = parseTheme(model.themeBytes());
  assert.equal(parsed.sceneDim[sceneIndexOf('device')], 96);
});

test('fit mode changes refit every asset and invalidates its thumbnail', () => {
  const model = createThemeModel();
  model.addImage(solidImage(4, 4, 255, 0, 0), 'square');
  model.assets[0].thumb = 'data:stale';

  const coverBytes = model.assets[0].entry.data.length;
  assert.equal(model.setFit('contain'), 'contain');
  assert.equal(model.assets[0].thumb, null);
  assert.equal(model.assets[0].fitted.width, 240);
  assert.equal(model.assets[0].fitted.height, 135);
  assert.equal(model.fit, 'contain');
  assert.ok(model.assets[0].entry.data.length > 0);

  // Invalid fits fall back to cover rather than breaking the preview.
  assert.equal(model.setFit('bogus'), 'cover');
  assert.equal(model.fit, 'cover');

  assert.equal(fitImageData(solidImage(4, 2, 0, 255, 0), 'cover').width, 240);
  assert.equal(coverBytes > 0, true);
});

test('image ordinals ignore font entries, matching v2_assets_find per type', () => {
  const model = createThemeModel();
  const px = { width: 240, height: 135, data: new Uint8ClampedArray(240 * 135 * 4) };
  const fontBytes = new Uint8Array(40);
  const fontIndex = model.addPackedAsset(
    { type: 1, format: 0, flags: 0, width: 0, height: 0, frameCount: 0, fpsX10: 0, name: 'f', data: fontBytes });
  const a = model.addImage(px, 'a');
  const b = model.addImage(px, 'b');

  // The firmware counts images only, so a font in between must not shift them.
  assert.equal(model.backgroundValueFor(fontIndex), 0xff);
  assert.equal(model.backgroundValueFor(a), 0);
  assert.equal(model.backgroundValueFor(b), 1);

  assert.equal(model.assetForBackground(0).asset, model.assets[a]);
  assert.equal(model.assetForBackground(1).asset, model.assets[b]);

  // Removing the font must not move any image reference.
  model.assign('device', 1);
  model.removeImage(fontIndex);
  assert.equal(model.sceneBgFor('device'), 1);
  assert.equal(model.assetForBackground(1).asset.name, 'b');
});

test('font index round-trips through the theme payload', () => {
  const model = createThemeModel();
  model.setFontIndex(2);
  const parsed = parseTheme(model.themeBytes());
  assert.equal(parsed.fontIndex, 2);
});
test('reordering rows never lowers quickRows, so bigger pages keep their rows', () => {
  const model = createThemeModel();
  const before = model.quickRows;
  model.setRowOrder([2, 0, 1], 3);
  assert.equal(model.quickRows, before, 'quickRows must stay at the maximum');
  assert.equal(model.quickRows, MAX_QUICK_ROWS);
  model.moveRow(3, 2, 0);
  assert.equal(model.quickRows, MAX_QUICK_ROWS);
});

test('removing a font keeps the theme font index pointing at a real font', () => {
  const model = createThemeModel();
  const font = (name) => ({
    type: 1, format: 0, flags: 0, width: 0, height: 0,
    frameCount: 0, fpsX10: 0, name, data: new Uint8Array(40),
  });
  const f0 = model.addPackedAsset(font('f0'));
  const f1 = model.addPackedAsset(font('f1'));

  model.setFontIndex(model.fontOrdinalOf(f1));
  assert.equal(model.fontIndex, 1);

  // Removing f0 shifts f1 to ordinal 0, and the index must follow it.
  model.removeImage(f0);
  assert.equal(model.fontIndex, 0);
  // f1 moved to index 0, so look it up by name rather than by its old index.
  const f1Now = model.assets.findIndex((a) => a.name === 'f1');
  assert.equal(model.fontOrdinalOf(f1Now), 0);
});

test('the layout style and its palette are chosen together', () => {
  // A new project defaults to the ELRS layout (a deliberate default; the
  // firmware's absent-field default is classic for old payloads).
  const model = createThemeModel();
  assert.equal(model.uiStyle, 1);
  assert.equal(model.themeBytes()[90], 1);
  // The default case has to be usable with the ELRS palette, so panel is the
  // dark blue header, not the classic near-black.
  assert.notDeepEqual(model.colors, createThemeModel({ uiStyle: 0 }).colors);

  model.setUiStyle(0);
  assert.equal(model.uiStyle, 0);
  assert.equal(model.themeBytes()[90], 0);
  const classic = model.colors;

  model.setUiStyle(1);
  assert.equal(model.uiStyle, 1);
  assert.equal(model.themeBytes()[90], 1);
  assert.notDeepEqual(model.colors, classic);

  assert.throws(() => model.setUiStyle(2), /ui style/i);
  // A bad override falls back to the default rather than storing something the
  // firmware would reject.
  assert.equal(createThemeModel({ uiStyle: 7 }).uiStyle, 1);
});

test('animation speed and curve are editable and packed in the v3 payload', () => {
  const model = createThemeModel();
  assert.equal(model.animSpeed, 100);
  assert.equal(model.animCurve, 0);
  const defaults = model.themeBytes();
  assert.equal(defaults.length, THEME_BYTES);
  assert.equal(defaults[0], 3);
  assert.equal(defaults[91], 100);
  assert.equal(defaults[92], 0);

  assert.equal(model.setAnimSpeed(175), 175);
  assert.equal(model.setAnimCurve(3), 3);
  const packed = model.themeBytes();
  assert.equal(packed[91], 175);
  assert.equal(packed[92], 3);
  assert.equal(model.themeConfig().animSpeed, 175);
  assert.equal(model.themeConfig().animCurve, 3);

  // Speed is clamped into the supported range; curve rejects bad ids.
  assert.equal(model.setAnimSpeed(5), 25);
  assert.equal(model.setAnimSpeed(999), 250);
  assert.equal(model.setAnimSpeed(100), 100);
  assert.throws(() => model.setAnimCurve(5), /curve/i);
  assert.throws(() => model.setAnimCurve(1.5), /curve/i);
  assert.equal(model.animCurve, 3);

  assert.equal(createThemeModel({ animSpeed: 200, animCurve: 2 }).animSpeed, 200);
  assert.equal(createThemeModel({ animSpeed: 200, animCurve: 2 }).animCurve, 2);
  assert.equal(createThemeModel({ animSpeed: 1 }).animSpeed, 100);
  assert.equal(createThemeModel({ animCurve: 9 }).animCurve, 0);
});

test('palette colours can be changed and are packed into the theme', () => {
  const model = createThemeModel();
  assert.equal(model.setColor('accent', 0xf800), 0xf800);
  assert.equal(model.setColor('panel', 0x1234), 0x1234);
  assert.equal(model.colors.accent, 0xf800);
  const bytes = model.themeBytes();
  assert.equal(bytes[78 + 2 * 2] | (bytes[78 + 2 * 2 + 1] << 8), 0xf800);
  assert.equal(bytes[78 + 1 * 2] | (bytes[78 + 1 * 2 + 1] << 8), 0x1234);
  const parsed = parseTheme(bytes);
  assert.equal(parsed.colors.accent, 0xf800);
  assert.equal(parsed.colors.panel, 0x1234);

  assert.throws(() => model.setColor('missing', 1), /colour/i);
  assert.throws(() => model.setColor('accent', -1), /RGB565/i);
  assert.throws(() => model.setColor('accent', 0x10000), /RGB565/i);
  assert.equal(model.colors.accent, 0xf800);
  // Switching the layout style resets to that layout's palette.
  model.setUiStyle(1);
  assert.notEqual(model.colors.accent, 0xf800);
});

test('preset themes apply style, palette and motion together', () => {
  assert.ok(THEME_PRESETS.length >= 6);
  for (const preset of THEME_PRESETS) {
    assert.ok(preset.uiStyle === 0 || preset.uiStyle === 1, preset.id);
    assert.ok(preset.animSpeed >= 25 && preset.animSpeed <= 250, preset.id);
    assert.ok(Number.isInteger(preset.animCurve) && preset.animCurve >= 0 && preset.animCurve <= 4, preset.id);
    for (const key of ['bg', 'panel', 'accent', 'alert', 'text', 'textDim']) {
      assert.ok(Number.isInteger(preset.colors[key]), `${preset.id}.${key}`);
      assert.ok(preset.colors[key] >= 0 && preset.colors[key] <= 0xffff, `${preset.id}.${key}`);
    }
  }

  const model = createThemeModel();
  assert.equal(presetForModel(model), 'elrs');

  assert.equal(model.applyPreset('classic'), 'classic');
  assert.equal(model.uiStyle, 0);
  assert.equal(model.animSpeed, 100);
  assert.equal(model.animCurve, 0);
  assert.equal(presetForModel(model), 'classic');

  assert.equal(model.applyPreset('topgun'), 'topgun');
  assert.equal(model.uiStyle, 1);
  assert.equal(model.animSpeed, 120);
  assert.equal(model.animCurve, 3);
  assert.equal(model.colors.accent, 0xfd80);
  assert.equal(presetForModel(model), 'topgun');
  const parsed = parseTheme(model.themeBytes());
  assert.equal(parsed.uiStyle, 1);
  assert.equal(parsed.animSpeed, 120);
  assert.equal(parsed.animCurve, 3);
  assert.equal(parsed.colors.accent, 0xfd80);

  // Manual edits stop matching a preset; unknown ids are rejected.
  model.setColor('accent', 0xf800);
  assert.equal(presetForModel(model), null);
  assert.throws(() => model.applyPreset('nope'), /preset/i);
});