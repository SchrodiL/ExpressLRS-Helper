#!/usr/bin/env node
/*
 * Build the bare-metal RV32IMC test artifacts for tools/rv32sim.
 *
 *   node tools/rv32sim/build.mjs
 *
 * Outputs (stripped of debug info, symbol tables retained):
 *   prebuilt/guest-tests.elf       guest.S ISA/CSR/memory self-tests
 *   prebuilt/ui-fragment.elf       real v2_display/v2_font/v2_theme + newlib
 *   prebuilt/ui-monitor-200ms.elf  14 real firmware TUs + tools/sim host.c (static)
 *   prebuilt/ui-interactive.elf    same 14 TUs + host.c, called via rv_step/ex ports
 *
 * Compiler: riscv32-esp-elf-gcc (set RV32_GCC_BIN to its bin directory if it
 * is not at the default ESP-IDF tools path below).
 */
import { spawnSync } from 'node:child_process';
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readFileSync, rmSync, statSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import os from 'node:os';

const here = dirname(fileURLToPath(import.meta.url));
const root = resolve(here, '..', '..');
const prebuiltDir = join(here, 'prebuilt');
const workDir = join(process.env.TEMP || os.tmpdir(), 'opencode', 'rv32sim-build');
const isWin = process.platform === 'win32';

function findGccBin() {
  const env = process.env.RV32_GCC_BIN;
  const candidates = [
    env,
    'C:/esp/espressif/tools/riscv32-esp-elf/esp-14.2.0_20241119/riscv32-esp-elf/bin',
  ].filter(Boolean);
  for (const dir of candidates) {
    if (existsSync(join(dir, isWin ? 'riscv32-esp-elf-gcc.exe' : 'riscv32-esp-elf-gcc'))) return dir;
  }
  const probe = spawnSync('riscv32-esp-elf-gcc', ['--version'], { encoding: 'utf8' });
  if (probe.status === 0) return null; // on PATH
  throw new Error('riscv32-esp-elf-gcc not found; set RV32_GCC_BIN to the toolchain bin directory');
}

const gccBin = findGccBin();
function tool(name) {
  const exe = `riscv32-esp-elf-${name}${isWin ? '.exe' : ''}`;
  return gccBin ? join(gccBin, exe) : exe;
}

const verbose = process.argv.includes('--verbose');

function runTool(base, args, { label = base, allowWarnings = true } = {}) {
  const res = spawnSync(tool(base), args, { encoding: 'utf8', maxBuffer: 32 * 1024 * 1024 });
  if (res.error) throw res.error;
  if (res.status !== 0) {
    const text = `${res.stdout || ''}${res.stderr || ''}`;
    const lines = text.split(/\r?\n/).filter(Boolean);
    throw new Error(`${label} failed (${res.status}):\n${lines.slice(0, 25).join('\n')}`);
  }
  if (res.stderr && (verbose || !allowWarnings)) {
    process.stderr.write(res.stderr);
  }
  return res.stdout || '';
}

const COMMON = [
  // Use the full canonical arch name: GCC's multilib selector only matches
  // rv32imc_zicsr_zifencei/ilp32 when _zifencei is present. Without it GCC
  // falls back to top-level libraries whose libm uses hardware-F instructions.
  '-march=rv32imc_zicsr_zifencei', '-mabi=ilp32', '-mno-relax', '-Os',
  '-ffunction-sections', '-fdata-sections',
  '-Wno-unused-function', '-Wno-unused-variable',
];
const LINK_COMMON = [
  '-nostartfiles', '-T', join(here, 'bare', 'link.ld'),
  '-Wl,--gc-sections', '-Wl,--no-warn-rwx-segments',
];
const INC_BARE = ['-I', join(here, 'bare')];
const INC_SIM = ['-I', join(root, 'tools', 'sim', 'stubs'), '-I', join(root, 'main'), '-I', join(root, 'main', 'v2')];

function compile(src, obj, { defs = [], includes = [], extra = [] } = {}) {
  const args = [...COMMON, '-c', ...defs, ...includes, ...extra, src, '-o', obj];
  runTool('gcc', args, { label: `compile ${src}` });
}

function link(inputs, out, { flags = [] } = {}) {
  runTool('gcc', [...COMMON, ...LINK_COMMON, ...flags, ...inputs, '-o', out], { label: `link ${out}` });
}

function stripDebug(src, dst) {
  runTool('objcopy', ['--strip-debug', src, dst], { label: `strip ${src}` });
}

function sha256(path) {
  return createHash('sha256').update(readFileSync(path)).digest('hex');
}

mkdirSync(prebuiltDir, { recursive: true });
rmSync(workDir, { recursive: true, force: true });
mkdirSync(workDir, { recursive: true });

const startObj = join(workDir, 'start.o');
compile(join(here, 'bare', 'start.S'), startObj, { extra: ['-mno-relax'] });

// ---------------------------------------------------------------------------
// 1. Guest ISA self-tests
// ---------------------------------------------------------------------------
{
  const guestElf = join(workDir, 'guest-tests.elf');
  const guestOut = join(workDir, 'guest-tests.stripped.elf');
  link([
    join(here, 'tests', 'guest.S'),
    '-Wl,--undefined=run_base_tests',
    '-Wl,--undefined=run_compressed_tests',
    '-Wl,--undefined=run_trap_test',
  ], guestElf);
  stripDebug(guestElf, guestOut);
  copyFileSync(guestOut, join(prebuiltDir, 'guest-tests.elf'));
}

// ---------------------------------------------------------------------------
// 2. Real firmware drawing fragment (v2_display/v2_font/v2_theme + newlib)
// ---------------------------------------------------------------------------
{
  const obj = (name) => join(workDir, `frag-${name}.o`);
  const inc = [...INC_SIM, ...INC_BARE];
  compile(join(root, 'main', 'v2', 'v2_display.c'), obj('v2_display'), {
    defs: ['-DV2_GOLDEN_TEST'], includes: inc,
  });
  compile(join(root, 'main', 'v2', 'v2_font.c'), obj('v2_font'), { includes: inc });
  compile(join(root, 'main', 'v2', 'v2_theme.c'), obj('v2_theme'), { includes: inc });
  compile(join(root, 'tools', 'sim', 'stubs', 'stub_impl.c'), obj('stub_impl'), { includes: inc });
  compile(join(here, 'tests', 'fragment.c'), obj('fragment'), { includes: inc });
  compile(join(here, 'bare', 'rv_host.c'), obj('rv_host'), { defs: ['-DRV_SIMPLE_MAIN'], includes: inc });
  const raw = join(workDir, 'ui-fragment.elf');
  const stripped = join(workDir, 'ui-fragment.stripped.elf');
  link([
    startObj,
    obj('rv_host'), obj('fragment'), obj('v2_display'), obj('v2_font'), obj('v2_theme'), obj('stub_impl'),
    '-Wl,--undefined=v2_display_golden_fb',
    '-Wl,--undefined=v2_theme_color_accent',
    '-lm',
  ], raw);
  stripDebug(raw, stripped);
  copyFileSync(stripped, join(prebuiltDir, 'ui-fragment.elf'));
}

// ---------------------------------------------------------------------------
// 3. Full real firmware UI + existing wasm host stubs (tools/sim/host.c etc.)
// ---------------------------------------------------------------------------
{
  // Same 14 translation units as tools/sim/build.ps1. Only the bare-metal
  // startup, linker script, newlib sysycall glue and setjmp/longjmp js_yield
  // are supplied by tools/rv32sim.
  const units = [
    ['main/v2/v2_ui.c', 'v2_ui', []],
    ['main/v2/v2_display.c', 'v2_display', ['-DV2_GOLDEN_TEST']],
    ['main/v2/v2_font.c', 'v2_font', []],
    ['main/v2/v2_theme.c', 'v2_theme', []],
    ['main/v2/v2_image.c', 'v2_image', []],
    ['main/v2/v2_anim.c', 'v2_anim', []],
    ['main/v2/v2_assets.c', 'v2_assets', []],
    ['main/v2/v2_key.c', 'v2_key', []],
    ['main/v2/qrcodegen.c', 'qrcodegen', []],
    ['main/crsf_params.c', 'crsf_params', []],
    ['tools/sim/panel.c', 'panel', []],
    ['tools/sim/partition.c', 'partition', []],
    ['tools/sim/params_fixture.c', 'params_fixture', []],
    ['tools/sim/host.c', 'host', []],
  ];
  const obj = (name) => join(workDir, `ui-${name}.o`);
  const inc = [...INC_SIM, ...INC_BARE];
  const uiFlags = [
    '-DESP_PLATFORM', '-Wno-attributes',
    '-Wno-error=implicit-function-declaration', '-Wno-error=implicit-int',
    '-Wno-error=int-conversion',
  ];
  for (const [src, name, defs] of units) {
    compile(join(root, src), obj(name), { defs: [...uiFlags, ...defs], includes: inc });
  }
  const unitObjs = units.map(([, name]) => obj(name));
  const sharedLibs = ['-lm'];

  // 3a. Static boot-and-run-to-200ms ELF (used by test.mjs / demo.html).
  compile(join(here, 'bare', 'rv_host.c'), obj('rv_host'), {
    defs: ['-DRV_RUN_MS=200u'], includes: inc,
  });
  const raw = join(workDir, 'ui-monitor-200ms.elf');
  const stripped = join(workDir, 'ui-monitor-200ms.stripped.elf');
  const keepStatic = [
    'panel_pushes', 'panel_fb', 'sim_fb', 'sim_now', 'sim_scene', 'sim_monitor_mode',
    'v2_ui_current_scene', 'v2_ui_current_quick_page', 'v2_ui_slide_active',
    'v2_theme_color_bg', 'v2_theme_color_accent', 'v2_display_golden_fb',
  ].map((s) => `-Wl,--undefined=${s}`);
  link([startObj, obj('rv_host'), ...unitObjs, ...keepStatic, ...sharedLibs], raw);
  stripDebug(raw, stripped);
  copyFileSync(stripped, join(prebuiltDir, 'ui-monitor-200ms.elf'));

  // 3b. Interactive ELF: main() does not boot; JS calls the host exports and
  // rv_step(deadline_ms) through the ELF symbol table. --undefined keeps every
  // API symbol (including libc malloc/free and thin wrappers) in the stripped
  // image; --gc-sections still removes only unreachable code.
  compile(join(here, 'bare', 'rv_host.c'), obj('rv_host_interactive'), {
    defs: ['-DRV_INTERACTIVE'], includes: inc,
  });
  const keepInteractive = [
    'rv_step',
    'malloc', 'free',
    'sim_boot', 'sim_clear_script', 'sim_load_params', 'sim_params_loaded',
    'sim_load_assets', 'sim_set_connected', 'sim_enable_uid', 'sim_ota_set',
    'sim_add_press', 'sim_key_down', 'sim_key_up',
    'sim_run', 'sim_now',
    'panel_fb', 'panel_pushes', 'sim_fb',
    'sim_scene', 'sim_quick_page', 'sim_quick_row', 'sim_slide_active',
    'sim_monitor_mode', 'sim_ui_style',
    'sim_color_bg', 'sim_theme_color_bg', 'sim_theme_color_panel',
    'sim_theme_color_accent', 'sim_theme_color_alert',
    'sim_theme_color_text', 'sim_theme_color_text_dim',
    'sim_theme_anim_speed', 'sim_theme_anim_curve',
    'sim_page_count', 'sim_page_at', 'sim_set_monitor',
    'v2_display_golden_fb',
  ].map((s) => `-Wl,--undefined=${s}`);
  const rawInteractive = join(workDir, 'ui-interactive.elf');
  const strippedInteractive = join(workDir, 'ui-interactive.stripped.elf');
  link([
    startObj,
    obj('rv_host_interactive'),
    ...unitObjs,
    ...keepInteractive,
    ...sharedLibs,
  ], rawInteractive);
  stripDebug(rawInteractive, strippedInteractive);
  copyFileSync(strippedInteractive, join(prebuiltDir, 'ui-interactive.elf'));
}

// ---------------------------------------------------------------------------
// Report
// ---------------------------------------------------------------------------
const version = runTool('gcc', ['--version']).split(/\r?\n/)[0];
console.log(`toolchain: ${version}`);
for (const name of ['guest-tests.elf', 'ui-fragment.elf', 'ui-monitor-200ms.elf', 'ui-interactive.elf']) {
  const p = join(prebuiltDir, name);
  console.log(`built prebuilt/${name}  ${statSync(p).size} bytes  sha256:${sha256(p).slice(0, 16)}`);
}
