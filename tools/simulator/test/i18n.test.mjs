import test from 'node:test';
import assert from 'node:assert/strict';

import { getLang, onLangChange, setLang, t } from '../js/i18n.js';

test('t switches between English and Chinese dictionaries', () => {
  setLang('en');
  assert.equal(t('scenes'), 'Pages');
  assert.equal(t('dropHint'), 'Drop PNG, JPEG, GIF, TTF, or OTF files here.');
  assert.equal(t('pagesHint'),
    'Select a page to show it in the preview. To change the quick page order, drag a quick page or use its arrow buttons.');

  setLang('zh');
  assert.equal(t('scenes'), '页面');
  assert.equal(t('flash'), '烧写');
  assert.equal(getLang(), 'zh');
});

test('t interpolates named placeholders and falls back to the key', () => {
  setLang('en');
  assert.equal(t('assetCount', { n: 3 }), '3 files');
  assert.equal(t('pageRow', { n: 2 }), 'Position 2');
  assert.equal(t('missing_key'), 'missing_key');
  assert.equal(t('assetCount', { other: 1 }), '{n} files');
});

test('setLang rejects unknown languages and notifies subscribers', () => {
  const seen = [];
  const unsubscribe = onLangChange((lang) => seen.push(lang));

  setLang('zh');
  setLang('en');
  assert.deepEqual(seen, ['zh', 'en']);
  assert.throws(() => setLang('fr'), /unsupported language/);

  unsubscribe();
  setLang('zh');
  setLang('en');
  assert.deepEqual(seen, ['zh', 'en']);
});

test('every translated scene id has a label', () => {
  setLang('en');
  const ids = [
    'device', 'quick0', 'quick1', 'quick2', 'quick3', 'quick4', 'quick5',
    'model', 'binding', 'profile', 'tlmLink', 'tlmBattery', 'tlmChannels',
    'tlmGps', 'tlmAttitude', 'tlmMonitor', 'about',
  ];
  for (const id of ids) {
    assert.notEqual(t(`scene_${id}`), `scene_${id}`, id);
  }
  assert.equal(t('scene_quick3'), 'Quick: VTX');
  setLang('zh');
  assert.equal(t('scene_quick3'), '快捷：VTX');
});

test('English guidance uses short imperative sentences', () => {
  setLang('en');
  // One instruction per sentence, at most 20 words each.
  for (const key of ['pagesHint', 'fivewayHint', 'overBudget', 'subtitle',
    'noBackground', 'simulatorUnavailable', 'flashHint']) {
    for (const sentence of t(key).split(/(?<=[.!?])\s+/)) {
      const words = sentence.trim().split(/\s+/).filter(Boolean);
      assert.ok(words.length <= 20, `${key}: ${words.length} words in "${sentence}"`);
    }
  }
  // One term for one thing: no "scene" in visible page guidance.
  assert.ok(!/scene/i.test(t('appearance')));
  assert.ok(!/scene/i.test(t('pagesHint')));
});

test('preset names exist in both languages', () => {
  for (const lang of ['en', 'zh']) {
    setLang(lang);
    for (const key of ['presets', 'presetElrs', 'presetClassic', 'presetTopGun',
      'presetNightOps', 'presetAmber', 'presetMono']) {
      assert.notEqual(t(key), key, `${lang}:${key}`);
    }
  }
  setLang('en');
});

test('firmware flasher guidance exists in both languages', () => {
  const keys = ['flashTitle', 'flashSubtitle', 'editorLink', 'firmwareHeading',
    'firmwareLoading', 'firmwareMissing', 'firmwareLoadFailed', 'firmwareVersion',
    'firmwareTarget', 'firmwareFlash', 'partName', 'partOffset', 'partSize',
    'flashFirmware', 'flashNoSerial', 'flashSteps', 'flashStep1', 'flashStep2',
    'flashStep3', 'flashNotes', 'flashThemeHint', 'flashOfflineNote',
    'flashLoadingImage', 'flashStageConnecting', 'flashStageWriting',
    'flashStageResetting', 'flashFirmwareDone', 'flashFirmwareFailed'];
  for (const lang of ['en', 'zh']) {
    setLang(lang);
    for (const key of keys) {
      assert.notEqual(t(key), key, `${lang}:${key}`);
    }
  }
  setLang('en');
  for (const key of ['flashSubtitle', 'flashNoSerial', 'flashStep1',
    'flashStep2', 'flashStep3', 'flashNotes', 'flashThemeHint', 'flashOfflineNote']) {
    for (const sentence of t(key).split(/(?<=[.!?…])\s+/)) {
      const words = sentence.trim().split(/\s+/).filter(Boolean);
      assert.ok(words.length <= 20, `${key}: ${words.length} words in "${sentence}"`);
    }
  }
  const ready = t('firmwareReady', { version: 'abc1234' });
  assert.match(ready, /abc1234/);
});
