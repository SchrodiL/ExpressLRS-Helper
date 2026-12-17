import test from 'node:test';
import assert from 'node:assert/strict';

import { getLang, onLangChange, setLang, t } from '../js/i18n.js';

test('t switches between English and Chinese dictionaries', () => {
  setLang('en');
  assert.equal(t('scenes'), 'Scenes');
  assert.equal(t('dropHint'), 'Drop PNG or JPEG here, or');

  setLang('zh');
  assert.equal(t('scenes'), '场景');
  assert.equal(t('flash'), '烧写');
  assert.equal(getLang(), 'zh');
});

test('t interpolates named placeholders and falls back to the key', () => {
  setLang('en');
  assert.equal(t('assetCount', { n: 3 }), '3 imported');
  assert.equal(t('pageRow', { n: 2 }), 'Position 2');
  assert.equal(t('missing_key'), 'missing_key');
  assert.equal(t('assetCount', { other: 1 }), '{n} imported');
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
