/*
 * Tiny bilingual string table for the theme editor. No dependencies and no
 * DOM at import time, so Node tests can import this module safely.
 *
 * Keys are short English identifiers. `t()` falls back to English and then to
 * the key itself, so a missing translation is visible rather than silent.
 */

const DICTIONARIES = {
  en: {
    appTitle: 'Theme Editor',
    subtitle: 'Backgrounds, scene assignments and page order for the ELRS Helper V2',

    scenes: 'Scenes',
    assets: 'Backgrounds',
    dropHint: 'Drop PNG or JPEG here, or',
    chooseFile: 'choose a file',
    noAssets: 'No backgrounds imported yet',
    delete: 'Delete',
    assetCount: '{n} imported',

    preview: 'Preview',
    scene: 'Scene',
    play: 'Play',
    pause: 'Pause',
    playing: 'Playing the quick carousel',
    paused: 'Preview paused',
    simulatorReady: 'Live device simulation',
    simulatorUnavailable: 'Device simulation unavailable; showing the static preview',
    joystick: 'Five-way joystick',
    joystickHint: 'Drag to tilt · press the middle to select · hold to repeat',
    keyUp: 'Up',
    keyDown: 'Down',
    keyLeft: 'Left',
    keyRight: 'Right',
    keyCenter: 'Select',

    appearance: 'Scene background',
    uiStyle: 'Layout',
    styleElrs: 'ELRS radio tool',
    styleClassic: 'Classic dark',
    assign: 'Background',
    none: 'None',
    fit: 'Fit',
    fitCover: 'Cover',
    fitContain: 'Contain',
    fitStretch: 'Stretch',
    dim: 'Dim',
    quickShared: 'All six quick pages share one background.',
    noBackground: 'No background assigned to this scene.',
    animationAssigned: 'Animation background assigned',

    pages: 'Pages',
    pagesHint: 'Click a page to preview it. Drag a quick page onto another to reorder the carousel.',
    homeBadge: 'HOME',
    pageOrder: 'Quick page order',
    moveUp: 'Move up',
    moveDown: 'Move down',
    pageRow: 'Position {n}',

    budget: 'Size budget',
    export: 'Export',
    exported: 'Saved assets.bin',
    rowOrder: 'Row order (current page)',
    rowOrderNote: 'The firmware applies one row order to every quick page, position by position.',
    rowOrderOnlyQuick: 'Select a quick page to reorder its rows.',
    flash: 'Flash',
    language: 'Language',
    install: 'Install',
    installed: 'Installed. The editor now works offline.',
    notImplemented: 'Not implemented yet',
    overBudget: 'Over capacity: shrink or remove backgrounds before flashing.',

    importFailed: 'Could not read that image',
    importType: 'Supported: PNG, JPEG, GIF, TTF, OTF',
    kindAnim: 'ANIM',
    kindFont: 'FONT',
    flashHint: 'Click Flash to pick the serial port; Chrome or Edge required.',
    flashDone: 'Assets written; the device restarts.',
    flashFailed: 'Flash failed',
    connect: 'Connect',
    imported: 'Imported {name}',
    removed: 'Removed {name}',
    filesDropped: 'Drop files to import them',

    scene_device: 'Device',
    scene_quick0: 'Quick: RF Link',
    scene_quick1: 'Quick: RF Power',
    scene_quick2: 'Quick: RF Mode',
    scene_quick3: 'Quick: VTX',
    scene_quick4: 'Quick: WiFi/BLE',
    scene_quick5: 'Quick: Backpack',
    scene_model: 'Model',
    scene_binding: 'Binding',
    scene_profile: 'Profile',
    scene_tlmLink: 'Monitor: Link',
    scene_tlmBattery: 'Monitor: Battery',
    scene_tlmChannels: 'Monitor: Channels',
    scene_tlmGps: 'Monitor: GPS',
  scene_tlmAttitude: 'Monitor: Attitude',
  scene_tlmMonitor: 'Monitor: Device',
  scene_about: 'About',
  },
  zh: {
    appTitle: '主题编辑器',
    subtitle: '为 ELRS Helper V2 设置背景、场景分配与页面顺序',

    scenes: '场景',
    assets: '背景素材',
    dropHint: '拖入 PNG 或 JPEG，或',
    chooseFile: '选择文件',
    noAssets: '尚未导入背景',
    delete: '删除',
    assetCount: '已导入 {n} 张',

    preview: '预览',
    scene: '场景',
    play: '播放',
    pause: '暂停',
    playing: '正在轮播快捷页面',
    paused: '预览已暂停',
    simulatorReady: '实时设备模拟',
    simulatorUnavailable: '设备模拟不可用，显示静态预览',
    joystick: '五向摇杆',
    joystickHint: '拖动拨杆 · 按下中间确认 · 长按连续触发',
    keyUp: '上',
    keyDown: '下',
    keyLeft: '左',
    keyRight: '右',
    keyCenter: '确认',

    appearance: '场景背景',
    uiStyle: '布局',
    styleElrs: 'ELRS 官方风格',
    styleClassic: '经典深色',
    assign: '背景',
    none: '无',
    fit: '适配',
    fitCover: '填充',
    fitContain: '适应',
    fitStretch: '拉伸',
    dim: '暗化',
    quickShared: '六个快捷页面共用一张背景。',
    noBackground: '当前场景未分配背景。',
    animationAssigned: '已分配动画背景',

    pages: '页面',
    pagesHint: '点一下预览该页；把一个快捷页拖到另一个上即可调整轮播顺序。',
    homeBadge: '主页',

    pageOrder: '快捷页面顺序',
    moveUp: '上移',
    moveDown: '下移',
    pageRow: '第 {n} 位',

    budget: '容量预算',
    connect: '连接',
    flash: '烧写',
    language: '语言',
    notImplemented: '尚未实现',
    overBudget: '超出容量：烧写前请压缩或删除背景。',

    importFailed: '无法读取该文件',
    importType: '支持 PNG / JPEG / GIF / TTF / OTF',
    export: '导出',
    exported: '已保存 assets.bin',
    rowOrder: '行顺序（当前页）',
    rowOrderNote: '固件对所有快捷页使用同一套行顺序，按位置生效。',
    rowOrderOnlyQuick: '选择一个快捷页即可调整其行顺序。',
    kindAnim: '动画',
    kindFont: '字体',
    flashHint: '点击“烧写”后选择串口，需要 Chrome 或 Edge。',
    install: '安装',
    installed: '已安装，此后可离线使用。',
    flashDone: '素材已写入，设备正在重启。',
    flashFailed: '烧写失败',
    imported: '已导入 {name}',
    removed: '已删除 {name}',
    filesDropped: '松开鼠标即可导入',

    scene_device: '设备',
    scene_quick0: '快捷：链路',
    scene_quick1: '快捷：功率',
    scene_quick2: '快捷：模式',
    scene_quick3: '快捷：VTX',
    scene_quick4: '快捷：WiFi/BLE',
    scene_quick5: '快捷：背包',
    scene_model: '模型',
    scene_binding: '绑定',
    scene_profile: '配置档',
    scene_tlmLink: '监视：链路',
    scene_tlmBattery: '监视：电池',
    scene_tlmChannels: '监视：通道',
    scene_tlmGps: '监视：GPS',
    scene_tlmAttitude: '监视：姿态',
    scene_tlmMonitor: '监视：设备',
    scene_about: '关于',
  },
};

export const SUPPORTED_LANGS = Object.freeze(['en', 'zh']);

function detectLang() {
  const language = typeof globalThis.navigator !== 'undefined'
    ? String(globalThis.navigator.language ?? '')
    : '';
  return language.toLowerCase().startsWith('zh') ? 'zh' : 'en';
}

let currentLang = detectLang();
const listeners = new Set();

/** Current language code, either 'en' or 'zh'. */
export function getLang() {
  return currentLang;
}

/** Switch language. Unknown codes throw so mistakes are loud in development. */
export function setLang(lang) {
  if (!SUPPORTED_LANGS.includes(lang)) {
    throw new RangeError(`unsupported language: ${lang}`);
  }
  if (lang === currentLang) return currentLang;
  currentLang = lang;
  if (typeof document !== 'undefined' && document.documentElement) {
    document.documentElement.lang = lang;
  }
  for (const listener of listeners) listener(lang);
  return currentLang;
}

/** Subscribe to language changes; returns an unsubscribe function. */
export function onLangChange(listener) {
  listeners.add(listener);
  return () => listeners.delete(listener);
}

/** Translate a key, interpolating `{name}` placeholders. */
export function t(key, vars) {
  const table = DICTIONARIES[currentLang] ?? DICTIONARIES.en;
  let text = table[key] ?? DICTIONARIES.en[key] ?? key;
  if (vars) {
    text = text.replace(/\{(\w+)\}/g, (match, name) => (
      vars[name] === undefined ? match : String(vars[name])
    ));
  }
  return text;
}
