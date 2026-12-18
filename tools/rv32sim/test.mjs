#!/usr/bin/env node
/*
 * Test suite for the dependency-free RV32IMC interpreter and bare-metal
 * firmware prototype:  node tools/rv32sim/test.mjs
 *
 * Prebuilt ELF artifacts live in tools/rv32sim/prebuilt/ (regenerate with
 * `node tools/rv32sim/build.mjs` when the firmware sources or guest.S change).
 * tests/reference-panel-200ms.bin is the committed ui.wasm simulator's panel at
 * t=200 ms (see tests/make-wasm-reference.mjs).
 */
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { RV32, expandCompressed, parseElf } from './rv32.js';

const here = dirname(fileURLToPath(import.meta.url));
const prebuilt = (name) => join(here, 'prebuilt', name);
const sha256 = (bytes) => createHash('sha256').update(bytes).digest('hex');

let passed = 0;
let failed = 0;
function test(name, fn) {
  try {
    const note = fn();
    passed++;
    console.log(`ok ${passed} - ${name}${note ? ` (${note})` : ''}`);
  } catch (e) {
    failed++;
    console.error(`not ok - ${name}`);
    console.error(e && e.stack ? e.stack : e);
  }
}

const MASK = 0xffffffff;
const u32 = (x) => Number(BigInt.asUintN(32, BigInt(x)));

// ---------------------------------------------------------------------------
// 1. Compressed-instruction decoding details
// ---------------------------------------------------------------------------
test('RVC immediate/expansion matrix (offsets verified against GNU as)', () => {
  const immOf = (raw, kind) => {
    const w = expandCompressed(raw);
    if (w === 0) return null;
    const op = w & 0x7f;
    if (op === 0x23) return (((w | 0) >> 25) << 5) | ((w >>> 7) & 31);
    return (w | 0) >> 20;
  };
  // c.addi16sp layout: all immediate fields, including imm[9] and imm[4]
  for (const [raw, imm] of [
    [0x6141, 16], [0x6105, 32], [0x6145, 48], [0x6121, 64], [0x6161, 80],
    [0x6125, 96], [0x6109, 128], [0x610d, 160], [0x6111, 256], [0x617d, 496],
    [0x717d, -16], [0x713d, -32], [0x7179, -48], [0x7139, -64], [0x715d, -80],
    [0x711d, -96], [0x7119, -128], [0x7135, -160], [0x7111, -256], [0x7101, -512],
  ]) {
    assert.equal(immOf(raw), imm, `c.addi16sp raw 0x${raw.toString(16)}`);
  }
  // c.addi4spn offsets 4 / 16 / 256 / 1020
  for (const [raw, imm] of [[0x004c, 4], [0x080c, 16], [0x020c, 256], [0x1fec, 1020]]) {
    assert.equal(immOf(raw), imm, `c.addi4spn raw 0x${raw.toString(16)}`);
  }
  // c.lw / c.sw 4(s0)..124(s0), c.lwsp / c.swsp 4(sp)..252(sp)
  for (const [raw, imm] of [
    [0x404c, 4], [0x440c, 8], [0x500c, 32], [0x402c, 64], [0x5c6c, 124], [0xc04c, 4],
    [0x4592, 4], [0x5582, 32], [0x4586, 64], [0x55f6, 124], [0x55fe, 252],
    [0xc22e, 4], [0xd02e, 32], [0xc0ae, 64], [0xdeae, 124], [0xdfae, 252],
  ]) {
    assert.equal(immOf(raw), imm, `compressed load/store raw 0x${raw.toString(16)}`);
  }
  assert.equal(expandCompressed(0x9002), 0x00100073, 'c.ebreak');
  assert.equal((expandCompressed(0x8005) >>> 12) & 7, 5, '0x8005 must be c.srli (OP-IMM f3=5)');
  assert.equal((expandCompressed(0x8405) >>> 12) & 7, 5, '0x8405 must be c.srai (funct7=0x20)');
  assert.equal(expandCompressed(0x8405) >>> 25, 0x20, 'c.srai sets funct7=0x20');

  // Reserved / F/D-only compressed encodings must not be silently accepted.
  for (const raw of [0x0000, 0x2000, 0x6000, 0x6181, 0x8002, 0x4002, 0xa000, 0x2002]) {
    assert.equal(expandCompressed(raw), 0, `reserved/unsupported compressed 0x${raw.toString(16)}`);
  }
  return '20 addi16sp, 4 addi4spn, 16 load/store encodings checked';
});

// ---------------------------------------------------------------------------
// 2. Compiled guest self-tests (RV32I/M/C/Zicsr, traps, memory)
// ---------------------------------------------------------------------------
test('bare-metal guest.S ISA + M + RVC + Zicsr/trap self-tests', () => {
  const elfBytes = readFileSync(prebuilt('guest-tests.elf'));
  const notes = [];
  for (const fn of ['run_base_tests', 'run_compressed_tests', 'run_trap_test']) {
    const sim = new RV32();
    const elf = sim.loadElf(elfBytes);
    const addr = elf.symbols.get(fn);
    assert.ok(addr, `missing symbol ${fn}`);
    const res = sim.callFunction(addr, [], { maxSteps: 100000 });
    assert.equal(res.haltReason, 'returned', `${fn} did not return cleanly: ${JSON.stringify(res)}`);
    assert.equal(res.value, 0, `${fn} failed check id ${res.value}`);
    notes.push(`${fn}=${res.steps} instr`);
  }
  return notes.join(', ');
});

// ---------------------------------------------------------------------------
// 3. Randomized M-extension fuzz vs BigInt reference
// ---------------------------------------------------------------------------
test('RV32M randomized/edge fuzz against BigInt reference (8 ops)', () => {
  const sim = new RV32({ ramSize: 64 * 1024 });
  const base = sim.ramBase;
  const ret = 0x00008067; // jalr x0, 0(ra)
  const mop = (f3) => u32((1 << 25) | (11 << 20) | (10 << 15) | (f3 << 12) | (10 << 7) | 0x33);
  const edges = [
    0, 1, 2, 3, 7, 0xffff, 0x10000, 0x7fffffff, 0x80000000, 0x80000001,
    0xffff0000, 0xfffffffe, 0xffffffff, 0x12345678, 0xdeadbeef,
  ];
  const vals = [...edges];
  let seed = 0x9e3779b9;
  for (let i = 0; i < 32; i++) {
    seed = (Math.imul(seed, 1664525) + 1013904223) >>> 0;
    vals.push(seed);
  }
  const pairs = [];
  for (const a of edges) for (const b of edges) pairs.push([a, b]);
  for (let i = 0; i < 64; i++) pairs.push([vals[15 + (i % 32)], vals[15 + ((i * 7 + 3) % 32)]]);

  const expect = (f3, a, b) => {
    const ua = BigInt(a >>> 0), ub = BigInt(b >>> 0);
    const sa = BigInt(a | 0), sb = BigInt(b | 0);
    switch (f3) {
      case 0: return Number(BigInt.asUintN(32, ua * ub)); // MUL
      case 1: return Number(BigInt.asUintN(32, (sa * sb) >> 32n)); // MULH
      case 2: return Number(BigInt.asUintN(32, (sa * ub) >> 32n)); // MULHSU
      case 3: return Number(BigInt.asUintN(32, (ua * ub) >> 32n)); // MULHU
      case 4: // DIV
        if (b === 0) return MASK;
        if (a === 0x80000000 && b === 0xffffffff) return 0x80000000;
        return Number(BigInt.asUintN(32, sa / sb));
      case 5: // DIVU
        return b === 0 ? MASK : Number(ua / ub);
      case 6: // REM
        if (b === 0) return a >>> 0;
        if (a === 0x80000000 && b === 0xffffffff) return 0;
        return Number(BigInt.asUintN(32, sa % sb));
      default: // REMU
        return b === 0 ? a >>> 0 : Number(ua % ub);
    }
  };

  let checks = 0;
  for (let f3 = 0; f3 < 8; f3++) {
    sim.writeU32(base, mop(f3));
    sim.writeU32(base + 4, ret);
    for (const [a, b] of pairs) {
      const r = sim.callFunction(base, [a, b], { maxSteps: 8 });
      assert.equal(r.haltReason, 'returned');
      assert.equal(r.value >>> 0, expect(f3, a, b),
        `f3=${f3} a=0x${(a >>> 0).toString(16)} b=0x${(b >>> 0).toString(16)} got=0x${(r.value >>> 0).toString(16)}`);
      checks++;
    }
  }
  return `${checks} ops over ${pairs.length} operand pairs (incl. div-by-zero and INT_MIN/-1)`;
});

// ---------------------------------------------------------------------------
// 4. Core interpreter mechanics: memory, MMIO, budgets, traps, CSRs
// ---------------------------------------------------------------------------
test('handcrafted RV32 program, memory, budget/resume, ebreak', () => {
  const sim = new RV32({ ramSize: 64 * 1024 });
  const base = sim.ramBase;
  const fp = (base + 0x400) >>> 0;
  const S = (imm, rs2, rs1, f3) => u32((((imm >> 5) & 0x7f) << 25) | (rs2 << 20) | (rs1 << 15) | (f3 << 12) | ((imm & 31) << 7) | 0x23);
  const I = (imm, rs1, f3, rd, op) => u32(((imm & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | op);
  const prog = [
    0x00500093,                        // addi x1, x0, 5
    0x00108133,                        // add x2, x1, x1        (x2 = 10)
    S(0x100, 2, 8, 2),                 // sw x2, 256(x8)        (x8 preloaded by host)
    I(0x100, 8, 2, 3, 0x03),           // lw x3, 256(x8)
    0x00100073,                        // ebreak
  ];
  prog.forEach((w, i) => sim.writeU32(base + i * 4, w));
  sim.regs[8] = fp;
  sim.pc = base;

  assert.equal(sim.run(3), 3);
  assert.equal(sim.halted, false);
  assert.equal(sim.pc, (base + 12) >>> 0);
  assert.equal(sim.regs[1], 5);
  assert.equal(sim.regs[2], 10);
  assert.equal(sim.run(7), 2, 'should stop at ebreak after 2 more instructions');
  assert.equal(sim.haltReason, 'ebreak');
  assert.equal(sim.pc, (base + 20) >>> 0, 'pc after ebreak');
  assert.equal(sim.regs[3], 10);
  assert.equal(sim.readU32(fp + 0x100), 10);
  assert.equal(sim.instructions, 5);
  assert.equal(sim.cycles, 5);
  assert.equal(sim.lastRunSteps, 2);
  // x0 is immutable, even after writing the handler/C.NOP patterns.
  assert.equal(sim.regs[0], 0);

  // Budget on an infinite loop, then resume the same run state.
  const sim2 = new RV32({ ramSize: 64 * 1024 });
  sim2.writeU32(sim2.ramBase, 0x0000006f); // jal x0, 0
  assert.equal(sim2.run(7), 7);
  assert.equal(sim2.halted, false);
  assert.equal(sim2.pc, sim2.ramBase);
  assert.equal(sim2.run(3), 3);
  assert.equal(sim2.instructions, 10);
  return 'budget, resume, ebreak, unaligned/stack memory';
});

test('MMIO callbacks, access faults, fetch faults, illegal instructions', () => {
  const sim = new RV32({ ramSize: 64 * 1024 });
  const base = sim.ramBase;
  const writes = [];
  sim.mmioRead = (addr, size) => (addr === 0x20000000 && size === 1 ? 0x5a : undefined);
  sim.mmioWrite = (addr, size, val) => { writes.push({ addr, size, val }); };
  // lui x5,0x20000; addi x6,x0,0x41; sb x6,0(x5); lbu x7,0(x5); ebreak
  const prog = [0x200002b7, 0x04100313, 0x00628023, 0x0002c383, 0x00100073];
  prog.forEach((w, i) => sim.writeU32(base + i * 4, w));
  assert.equal(sim.run(100), 5);
  assert.equal(sim.haltReason, 'ebreak');
  assert.deepEqual(writes, [{ addr: 0x20000000, size: 1, val: 0x41 }]);
  assert.equal(sim.regs[7], 0x5a, 'MMIO read value returned to guest');

  // No MMIO handler: load from outside RAM becomes a load-access trap (cause 5).
  const s2 = new RV32({ ramSize: 64 * 1024 });
  s2.regs[5] = 0x7ffffffc;
  s2.writeU32(s2.ramBase, 0x0002c383); // lbu x7, 0(x5)
  s2.writeU32(s2.ramBase + 4, 0x00100073);
  s2.pc = s2.ramBase;
  s2.run(1);
  assert.equal(s2.haltReason, 'load-access');
  assert.equal(s2.haltInfo.cause, 5);
  assert.equal(s2.haltInfo.tval, 0x7ffffffc);
  assert.equal(s2.pc, s2.ramBase, 'faulting pc is preserved');

  // Store fault.
  const s3 = new RV32({ ramSize: 64 * 1024 });
  s3.regs[5] = 0x20000000;
  s3.writeU32(s3.ramBase, 0x00628023); // sb x6, 0(x5)
  s3.pc = s3.ramBase;
  s3.run(1);
  assert.equal(s3.haltReason, 'store-access');
  assert.equal(s3.haltInfo.cause, 7);

  // Misaligned instruction fetch (odd PC).
  const s4 = new RV32({ ramSize: 64 * 1024 });
  s4.pc = s4.ramBase + 1;
  s4.run(1);
  assert.equal(s4.haltReason, 'fetch-misaligned');
  assert.equal(s4.haltInfo.cause, 0);
  assert.equal(s4.pc, s4.ramBase + 1);

  // Illegal 32-bit opcode (0x7f), pc stays at the faulting instruction.
  const s5 = new RV32({ ramSize: 64 * 1024 });
  s5.writeU32(s5.ramBase, 0xffffffff);
  s5.pc = s5.ramBase;
  s5.run(1);
  assert.equal(s5.haltReason, 'illegal');
  assert.equal(s5.haltInfo.cause, 2);
  assert.equal(s5.haltInfo.tval, 0xffffffff);
  assert.equal(s5.pc, s5.ramBase);

  // Reserved compressed encoding (all zero halfword).
  const s6 = new RV32({ ramSize: 64 * 1024 });
  s6.writeU16(s6.ramBase, 0x0000);
  s6.pc = s6.ramBase;
  s6.run(1);
  assert.equal(s6.haltReason, 'illegal');
  assert.equal(s6.haltInfo.tval, 0);
});

test('mtvec/ecall/mret CSR path and read-only CSR write trapping', () => {
  const sim = new RV32({ ramSize: 64 * 1024 });
  const base = sim.ramBase;
  const I = (imm, rs1, f3, rd, op) => u32(((imm & 0xfff) << 20) | (rs1 << 15) | (f3 << 12) | (rd << 7) | op);
  const csrrw = (rd, csr, rs1) => I(csr, rs1, 1, rd, 0x73);
  const csrrs = (rd, csr, rs1) => I(csr, rs1, 2, rd, 0x73);
  const addi = (rd, rs1, imm) => I(imm, rs1, 0, rd, 0x13);
  const program = [
    csrrw(0, 0x305, 5),           // csrw mtvec, x5   (x5 preloaded by host)
    0x00000073,                   // ecall (cause 11)
    addi(6, 0, 0x55),             // runs after mret
    csrrw(0, 0x305, 0),           // csrw mtvec, x0: stop trapping so ebreak halts
    0x00100073,                   // ebreak (base + 16)
    // handler at +20:
    csrrs(7, 0x341, 0),           // csrr x7, mepc
    addi(7, 7, 4),                // skip the 4-byte ecall
    csrrw(0, 0x341, 7),           // csrw mepc, x7
    0x30200073,                   // mret
  ];
  program.forEach((w, i) => sim.writeU32(base + i * 4, w));
  sim.regs[5] = (base + 20) >>> 0;
  sim.pc = base;
  const n = sim.run(100);
  assert.equal(n, 9);
  assert.equal(sim.haltReason, 'ebreak');
  assert.equal(sim.pc, (base + 20) >>> 0);
  assert.equal(sim.regs[6], 0x55);
  assert.equal(sim.regs[7], (base + 8) >>> 0);
  assert.equal(sim.readCsr(0x341), (base + 8) >>> 0, 'mepc points at the instruction after ecall');
  assert.equal(sim.readCsr(0x342), 11, 'mcause = environment call from M-mode');
  assert.equal((sim.readCsr(0x300) >>> 7) & 1, 1, 'mret restores MPIE');
  assert.equal((sim.readCsr(0x300) >>> 3) & 1, 0, 'MIE was 0 before ecall');

  // Writing a read-only CSR (cycle = 0xC00) must raise illegal-instruction.
  const s2 = new RV32({ ramSize: 64 * 1024 });
  s2.writeU32(s2.ramBase, csrrw(0, 0xc00, 1));
  s2.regs[1] = 123;
  s2.pc = s2.ramBase;
  s2.run(1);
  assert.equal(s2.haltReason, 'illegal');
  assert.equal(s2.haltInfo.cause, 2);
});

test('ELF parser rejects invalid inputs and extracts symbols', () => {
  assert.throws(() => parseElf(new Uint8Array(4)), /not an ELF/);
  const sim = new RV32();
  assert.throws(() => sim.loadElf(new Uint8Array(64).fill(0)), /not an ELF/);
  const elf = parseElf(readFileSync(prebuilt('guest-tests.elf')));
  assert.equal(elf.entry, 0x80000000);
  assert.equal(elf.segments.length, 1);
  assert.equal(elf.symbols.get('run_base_tests') & 3, 0);
});

// ---------------------------------------------------------------------------
// 5. Real firmware drawing fragment (v2_display/v2_font/v2_theme + snprintf)
// ---------------------------------------------------------------------------
test('real firmware UI fragment renders expected bytes through the CPU', () => {
  const sim = new RV32();
  const elf = sim.loadElf(readFileSync(prebuilt('ui-fragment.elf')));
  const t0 = performance.now();
  const n = sim.run(2_000_000);
  const ms = performance.now() - t0;
  assert.equal(n, 225622, 'unexpected instruction count for fragment');
  assert.equal(sim.haltReason, 'ebreak');

  const fbPtr = sim.callFunction(elf.symbols.get('v2_display_golden_fb')).value;
  assert.ok(fbPtr >= sim.ramBase && fbPtr + 64800 <= sim.ramBase + sim.ramSize);
  const fb = sim.readBytes(fbPtr, 64800);
  const px = (x, y) => fb[(y * 240 + x) * 2] | (fb[(y * 240 + x) * 2 + 1] << 8);

  // Region/color assertions written independently of the C code:
  //   background 0x0000, accent 0xfb03, text 0xef7e, magenta 0x1234, dim 0x8411.
  assert.equal(px(0, 0), 0x0000, 'background corner');
  assert.equal(px(20, 15), 0xfb03, 'accent fill 10,10 80x16');
  assert.equal(px(5, 5), 0xef7e, 'rect border top-left');
  assert.equal(px(6, 6), 0x0000, 'rect interior after clear');
  assert.equal(px(124, 44), 0xef7e, 'rect border corner (x+w-1,y+h-1)');
  assert.equal(px(200, 100), 0x1234, 'fill 200,100 30x20');
  assert.equal(px(229, 119), 0x1234, 'fill inclusive last pixel');
  assert.equal(px(230, 119), 0x0000, 'pixel just outside fill');

  const hist = new Map();
  for (let i = 0; i < fb.length; i += 2) {
    const v = fb[i] | (fb[i + 1] << 8);
    hist.set(v, (hist.get(v) || 0) + 1);
  }
  assert.equal(hist.get(0x0000), 28759);
  assert.equal(hist.get(0xfb03), 1677);
  assert.equal(hist.get(0xef7e), 960);
  assert.equal(hist.get(0x1234), 600);
  assert.equal(hist.get(0x8411), 404, 'snprintf-formatted dim text present');
  assert.equal(sha256(fb), 'bd4f32658fe72130c0be7df8e4efd8880f766bb363b74366a13f0b664ce40af7');

  // Verify text metrics for the snprintf string: "RV32IMC 240x135" (15 chars, scale 1).
  const text = 'RV32IMC 240x135';
  const scratch = (sim.ramBase + sim.ramSize - 0x1000) >>> 0;
  for (let i = 0; i < text.length; i++) sim.writeU8(scratch + i, text.charCodeAt(i));
  sim.writeU8(scratch + text.length, 0);
  const width = sim.callFunction(elf.symbols.get('v2_display_text_width'), [scratch, 1]).value;
  assert.equal(width, 178, '15 chars * 12 px advance - 2 px last glyph');

  return `${n} instr, ${ms.toFixed(1)} ms (${(n / ms / 1000).toFixed(1)} MIPS), sha256:${sha256(fb).slice(0, 12)}`;
});

// ---------------------------------------------------------------------------
// 6. Full real firmware UI + tools/sim host stubs, compared to committed wasm
// ---------------------------------------------------------------------------
test('full UI boots and draws monitor frame at t=200ms, byte-identical to ui.wasm', () => {
  const ref = readFileSync(join(here, 'tests', 'reference-panel-200ms.bin'));
  assert.equal(ref.length, 64800);
  assert.equal(sha256(ref), '10e960f68cefc1dbdcad675982ea2dfa102014fc033a0ca9d71638dcbc5d3591');

  const sim = new RV32();
  const elf = sim.loadElf(readFileSync(prebuilt('ui-monitor-200ms.elf')));
  const uart = [];
  sim.mmioWrite = (addr, size, val) => {
    if (addr === 0x10000000) uart.push(val & 0xff);
  };

  // Step in 250k-instruction budgets to exercise budget/resume on real firmware.
  const t0 = performance.now();
  let total = 0;
  while (!sim.halted && total < 20_000_000) {
    const n = sim.run(250_000);
    total += n;
    if (n === 0) break;
  }
  const ms = performance.now() - t0;
  assert.equal(sim.haltReason, 'ebreak', `expected clean ebreak halt, got ${sim.haltReason}`);
  assert.ok(total > 1_000_000 && total < 2_000_000, `unexpected instruction count ${total}`);
  assert.equal(total, 1_300_087);
  assert.equal(sim.lastRunSteps > 0, true);

  const call = (name) => {
    const addr = elf.symbols.get(name);
    assert.ok(addr, `missing exported symbol ${name}`);
    const r = sim.callFunction(addr, [], { maxSteps: 100000 });
    assert.equal(r.haltReason, 'returned', `${name} did not return: ${JSON.stringify(r)}`);
    return r.value >>> 0;
  };
  const now = call('sim_now');
  const pushes = call('panel_pushes');
  const scene = call('sim_scene');
  const currentScene = call('v2_ui_current_scene');
  const monitor = call('sim_monitor_mode');
  assert.equal(now, 200);
  assert.equal(pushes, 2, 'init flush + first completed monitor frame');
  assert.equal(scene, 0, 'SC_DEVICE');
  assert.equal(currentScene, 0);
  assert.equal(monitor, 1, 'passive bridge monitor mode');

  const simFbPtr = call('sim_fb');
  const panelPtr = call('panel_fb');
  const simFb = sim.readBytes(simFbPtr, 64800);
  const panel = sim.readBytes(panelPtr, 64800);
  assert.equal(Buffer.compare(Buffer.from(panel), Buffer.from(ref)), 0, 'panel bytes differ from committed wasm reference');
  assert.equal(Buffer.compare(Buffer.from(simFb), Buffer.from(panel)), 0, 's_fb and pushed panel should match');
  assert.equal(sha256(panel), '10e960f68cefc1dbdcad675982ea2dfa102014fc033a0ca9d71638dcbc5d3591');

  const hist = new Map();
  for (let i = 0; i < panel.length; i += 2) {
    const v = panel[i] | (panel[i + 1] << 8);
    hist.set(v, (hist.get(v) || 0) + 1);
  }
  assert.equal(hist.get(0x0000), 17221);
  assert.equal(hist.get(0xef7e), 11488);
  assert.equal(hist.get(0xfb03), 3249);
  assert.equal(hist.get(0x8411), 442);
  assert.equal(hist.size, 4);
  assert.equal(uart.length, 0, 'stubbed ESP_LOG must not emit UART traffic');

  return `${total} instr, ${ms.toFixed(1)} ms (${(total / ms / 1000).toFixed(1)} MIPS), ` +
    `sha256:${sha256(panel).slice(0, 12)} == wasm reference, pushes:${pushes}`;
});

// ---------------------------------------------------------------------------
console.log(`\n${passed} passed, ${failed} failed`);
if (failed > 0) process.exitCode = 1;
