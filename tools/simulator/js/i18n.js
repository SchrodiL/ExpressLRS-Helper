/*
 * Tiny bilingual string table for the theme editor. No dependencies and no
 * DOM at import time, so Node tests can import this module safely.
 *
 * English guidance follows ASD-STE100: short sentences, active voice,
 * imperative for instructions, one term for one thing (page, background,
 * file, layout). Chinese entries mirror the same structure.
 *
 * Keys are short English identifiers. `t()` falls back to English and then to
 * the key itself, so a missing translation is visible rather than silent.
 */

const DICTIONARIES = {
  en: {
    appTitle: 'Theme editor',
    subtitle: 'Set the background, layout, and page order for ELRS Helper V2.',

    scenes: 'Pages',
    assets: 'Assets',
    dropHint: 'Drop PNG, JPEG, GIF, TTF, or OTF files here.',
    pickHint: 'Select PNG, JPEG, GIF, TTF, or OTF files.',
    chooseFile: 'Choose a file',
    noAssets: 'No files imported.',
    delete: 'Delete',
    assetCount: '{n} files',

    preview: 'Preview',
    scene: 'Page',
    play: 'Play',
    pause: 'Pause',
    playing: 'The preview shows the quick pages.',
    paused: 'Preview paused.',
    simulatorReady: 'Device simulation is on.',
    simulatorUnavailable: 'Device simulation is off. The editor shows the static preview.',
    previewLoading: 'Loading preview…',
    fiveway: 'Five-way buttons',
    fivewayHint: 'Tap the five buttons to press a key. Arrow keys and Enter also work.',
    keyUp: 'Up',
    keyDown: 'Down',
    keyLeft: 'Left',
    keyRight: 'Right',
    keyCenter: 'Select',

    appearance: 'Page background',
    uiStyle: 'Style',
    styleElrs: 'ELRS',
    styleClassic: 'Classic',
    assign: 'Background',
    none: 'None',
    fit: 'Fit',
    fitCover: 'Cover',
    fitContain: 'Contain',
    fitStretch: 'Stretch',
    dim: 'Dim',
    quickShared: 'All six quick pages use the same background.',
    noBackground: 'No background is assigned to this page.',
    animationAssigned: 'This page uses an animation background.',

    motion: 'Motion',
    animSpeed: 'Speed',
    animCurve: 'Curve',
    curveStandard: 'Standard',
    curveLinear: 'Linear',
    curveIn: 'Ease in',
    curveOut: 'Ease out',
    curveInOut: 'Ease in-out',

    palette: 'Palette',
    colorBg: 'Background',
    colorPanel: 'Secondary',
    colorAccent: 'Primary',
    colorAlert: 'Alert',
    colorText: 'Text',
    colorTextDim: 'Dim text',

    presets: 'Presets',
    presetElrs: 'ELRS Light',
    presetClassic: 'Classic Dark',
    presetTopGun: 'Top Gun',
    presetNightOps: 'Night Ops',
    presetAmber: 'Amber CRT',
    presetMono: 'Mono Paper',

    pages: 'Pages',
    pagesHint: 'Select a page to show it in the preview. To change the quick page order, drag a quick page or use its arrow buttons.',
    homeBadge: 'Home',
    pageOrder: 'Quick page order',
    moveUp: 'Move up',
    moveDown: 'Move down',
    pageRow: 'Position {n}',

    budget: 'Storage',
    export: 'Export',
    exported: 'Saved assets.bin.',
    exportPickLocation: 'Choose where to save assets.bin.',
    exportFailed: 'Could not export the files.',
    rowOrder: 'Row order for the current page',
    rowOrderNote: 'The firmware uses one row order for all quick pages, position by position.',
    rowOrderOnlyQuick: 'Select a quick page to change its row order.',
    flash: 'Flash',
    language: 'Language',
    install: 'Install',
    installed: 'The editor is installed. It works offline.',
    notImplemented: 'Not available yet.',
    overBudget: 'The project is too large for the device. Remove files or make them smaller before you flash.',
    overBudgetExport: 'The project is too large for the device. Remove files or make them smaller.',

    importFailed: 'Could not import the file.',
    importType: 'Use PNG, JPEG, GIF, TTF, or OTF files.',
    gifUnsupported: 'This browser cannot import GIF files. Update System WebView or use Chrome or Edge.',
    fontToolMissing: 'The font tool did not load. Reload the page and try again.',
    imageDecodeFailed: 'Could not decode the image.',
    fontRejected: 'The font is not valid: {reason}',
    kindAnim: 'Animation',
    kindFont: 'Font',
    flashHint: 'Click Flash to select the serial port. Use Chrome or Edge.',
    flashDone: 'The device received the assets. It restarts now.',
    flashFailed: 'Could not flash the device.',
    flashTitle: 'Firmware flasher',
    flashSubtitle: 'Install or update the ELRS Helper firmware over USB.',
    editorNav: 'Editor navigation',
    editorLink: 'Theme editor',
    firmwareHeading: 'Firmware image',
    firmwareLoading: 'Loading firmware image...',
    firmwareMissing: 'No firmware image is published yet. Run the deploy workflow on main to build it.',
    firmwareLoadFailed: 'Could not load the firmware manifest.',
    firmwareReady: 'Firmware {version} is ready.',
    firmwareVersion: 'Version',
    firmwareTarget: 'Target',
    firmwareFlash: 'Flash',
    partName: 'Image',
    partOffset: 'Offset',
    partSize: 'Size',
    flashFirmware: 'Install firmware',
    flashNoSerial: 'WebSerial is unavailable. Use Chrome or Edge on a desktop, and open the page over https or localhost.',
    flashSteps: 'How to flash',
    flashStep1: 'Connect the board with a USB data cable.',
    flashStep2: 'Click Install firmware and select the serial port.',
    flashStep3: 'Keep the cable connected until the board restarts.',
    flashNotes: 'This writes the bootloader, partition table and application. Theme assets and saved settings stay in place.',
    flashThemeHint: 'After the update, open the Theme editor to change the theme.',
    flashOfflineNote: 'The firmware image is served from this site and stays available offline after the first load.',
    flashLoadingImage: 'Loading and checking the firmware image...',
    flashStageConnecting: 'Connecting to the board...',
    flashStageWriting: 'Writing firmware. Do not disconnect...',
    flashStageResetting: 'Resetting the board...',
    flashFirmwareDone: 'Firmware installed. The board restarts now.',
    flashFirmwareFailed: 'Could not install the firmware.',
    connect: 'Connect',
    imported: 'Imported {name}.',
    removed: 'Removed {name}.',
    filesDropped: 'Drop files to import them.',

    scene_device: 'Device',
    scene_quick0: 'Quick: RF link',
    scene_quick1: 'Quick: RF power',
    scene_quick2: 'Quick: RF mode',
    scene_quick3: 'Quick: VTX',
    scene_quick4: 'Quick: Wi-Fi and BLE',
    scene_quick5: 'Quick: Backpack',
    scene_model: 'Model',
    scene_binding: 'Binding',
    scene_profile: 'Profile',
    scene_tlmLink: 'Monitor: Link stats',
    scene_tlmBattery: 'Monitor: Battery',
    scene_tlmChannels: 'Monitor: Channels',
    scene_tlmGps: 'Monitor: GPS',
    scene_tlmAttitude: 'Monitor: Attitude',
    scene_tlmMonitor: 'Monitor: Device',
    scene_about: 'About',
  },
  zh: {
    appTitle: '主题编辑器',
    subtitle: '设置 ELRS Helper V2 的背景、布局和页面顺序。',

    scenes: '页面',
    assets: '素材',
    dropHint: '将 PNG、JPEG、GIF、TTF 或 OTF 文件拖到这里。',
    pickHint: '选择 PNG、JPEG、GIF、TTF 或 OTF 文件。',
    chooseFile: '选择文件',
    noAssets: '尚未导入文件。',
    delete: '删除',
    assetCount: '{n} 个文件',

    preview: '预览',
    scene: '页面',
    play: '播放',
    pause: '暂停',
    playing: '预览显示快捷页面。',
    paused: '预览已暂停。',
    simulatorReady: '设备模拟已开启。',
    simulatorUnavailable: '设备模拟已关闭。编辑器显示静态预览。',
    previewLoading: '预览加载中…',
    fiveway: '五向按键',
    fivewayHint: '点按五个按钮模拟按键。方向键和回车键同样可用。',
    keyUp: '上',
    keyDown: '下',
    keyLeft: '左',
    keyRight: '右',
    keyCenter: '确认',

    appearance: '页面背景',
    uiStyle: '布局',
    styleElrs: 'ELRS',
    styleClassic: '经典',
    assign: '背景',
    none: '无',
    fit: '适配',
    fitCover: '填充',
    fitContain: '适应',
    fitStretch: '拉伸',
    dim: '暗化',
    quickShared: '六个快捷页面使用同一张背景。',
    noBackground: '此页面未分配背景。',
    animationAssigned: '此页面使用动画背景。',

    motion: '动画',
    animSpeed: '速度',
    animCurve: '曲线',
    curveStandard: '标准',
    curveLinear: '线性',
    curveIn: '缓入',
    curveOut: '缓出',
    curveInOut: '缓入缓出',

    palette: '配色',
    colorBg: '背景',
    colorPanel: '副色',
    colorAccent: '主色',
    colorAlert: '警告',
    colorText: '文字',
    colorTextDim: '弱化文字',

    presets: '预设主题',
    presetElrs: 'ELRS 浅色',
    presetClassic: '经典深色',
    presetTopGun: '壮志凌云',
    presetNightOps: '夜间行动',
    presetAmber: '琥珀 CRT',
    presetMono: '黑白纸张',

    pages: '页面',
    pagesHint: '选择页面可在预览中显示。要调整快捷页面顺序，请拖动快捷页或使用箭头按钮。',
    homeBadge: '主页',
    pageOrder: '快捷页面顺序',
    moveUp: '上移',
    moveDown: '下移',
    pageRow: '第 {n} 位',

    budget: '存储空间',
    export: '导出',
    exported: '已保存 assets.bin。',
    exportPickLocation: '请选择 assets.bin 的保存位置。',
    exportFailed: '无法导出文件。',
    rowOrder: '当前页面的行顺序',
    rowOrderNote: '固件对所有快捷页面使用同一套行顺序，按位置生效。',
    rowOrderOnlyQuick: '选择快捷页面可调整行顺序。',
    flash: '烧写',
    language: '语言',
    install: '安装',
    installed: '编辑器已安装，可离线使用。',
    notImplemented: '暂不可用。',
    overBudget: '项目超出设备容量。烧写前请删除文件或缩小图片。',
    overBudgetExport: '项目超出设备容量，请删除文件或缩小图片。',

    importFailed: '无法导入文件。',
    importType: '请使用 PNG、JPEG、GIF、TTF 或 OTF 文件。',
    gifUnsupported: '此浏览器无法导入 GIF 文件。请更新系统 WebView 或使用 Chrome/Edge。',
    fontToolMissing: '字体工具未加载。请刷新页面后重试。',
    imageDecodeFailed: '无法解码图片。',
    fontRejected: '字体无效：{reason}',
    kindAnim: '动画',
    kindFont: '字体',
    flashHint: '点击“烧写”并选择串口。请使用 Chrome 或 Edge。',
    flashDone: '设备已收到素材，正在重启。',
    flashFailed: '无法烧写设备。',
    flashTitle: '固件烧写',
    flashSubtitle: '通过 USB 安装或更新 ELRS Helper 固件。',
    editorNav: '编辑器导航',
    editorLink: '主题编辑器',
    firmwareHeading: '固件镜像',
    firmwareLoading: '正在加载固件镜像…',
    firmwareMissing: '尚未发布固件镜像。请在 main 上运行部署工作流以构建固件。',
    firmwareLoadFailed: '无法加载固件清单。',
    firmwareReady: '固件 {version} 已就绪。',
    firmwareVersion: '版本',
    firmwareTarget: '目标芯片',
    firmwareFlash: '闪存',
    partName: '镜像',
    partOffset: '偏移',
    partSize: '大小',
    flashFirmware: '安装固件',
    flashNoSerial: 'WebSerial 不可用。请在桌面版 Chrome 或 Edge 中通过 https 或 localhost 打开本页。',
    flashSteps: '烧写步骤',
    flashStep1: '用 USB 数据线连接开发板。',
    flashStep2: '点击“安装固件”并选择串口。',
    flashStep3: '保持线缆连接，直到开发板重启。',
    flashNotes: '此操作写入引导程序、分区表和应用固件。主题素材和已保存的设置会保留。',
    flashThemeHint: '更新后，打开主题编辑器调整主题。',
    flashOfflineNote: '固件镜像由此站点提供，首次加载后离线也可用。',
    flashLoadingImage: '正在加载并校验固件镜像…',
    flashStageConnecting: '正在连接开发板…',
    flashStageWriting: '正在写入固件，请勿断开连接…',
    flashStageResetting: '正在重启开发板…',
    flashFirmwareDone: '固件安装完成，开发板正在重启。',
    flashFirmwareFailed: '无法安装固件。',
    connect: '连接',
    imported: '已导入 {name}。',
    removed: '已删除 {name}。',
    filesDropped: '将文件拖到这里即可导入。',

    scene_device: '设备',
    scene_quick0: '快捷：RF 链路',
    scene_quick1: '快捷：RF 功率',
    scene_quick2: '快捷：RF 模式',
    scene_quick3: '快捷：VTX',
    scene_quick4: '快捷：Wi-Fi 与 BLE',
    scene_quick5: '快捷：背包',
    scene_model: '模型',
    scene_binding: '绑定',
    scene_profile: '配置档',
    scene_tlmLink: '监视：链路统计',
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
