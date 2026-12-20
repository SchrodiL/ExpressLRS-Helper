#!/usr/bin/env node
/*
 * Reproducible micro-benchmarks for tools/rv32sim:
 *   node tools/rv32sim/bench.mjs
 *
 * Reports a synthetic tight-loop ceiling plus the real compiled firmware
 * fragment and full UI boot+frame (median of 5 timed runs after warmup).
 */
import { readFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';
import { RV32 } from './rv32.js';

const here = dirname(fileURLToPath(import.meta.url));
const median = (xs) => [...xs].sort((a, b) => a - b)[Math.floor(xs.length / 2)];
const fmt = (n, ms) => `${n.toLocaleString()} instr in ${ms.toFixed(1)} ms = ${(n / ms / 1000).toFixed(1)} M instr/s`;

console.log(`node ${process.version} on ${cpus()[0]?.model || process.platform}/${process.arch}`);

// 1. Synthetic loop: addi x5,x5,1 ; jal x0,0  (2 instructions/iteration)
{
  const sim = new RV32();
  sim.writeU32(sim.ramBase, 0x00128293);     // addi x5, x5, 1
  sim.writeU32(sim.ramBase + 4, 0x0000006f); // jal x0, 0
  sim.pc = sim.ramBase;
  const N = 25_000_000;
  sim.run(5_000_000); // warm V8
  const times = [];
  for (let i = 0; i < 5; i++) {
    const t0 = performance.now();
    const n = sim.run(N);
    times.push(performance.now() - t0);
    if (n !== N) throw new Error(`short run ${n}`);
  }
  console.log(`synthetic loop (RV32I):           ${fmt(N, median(times))}`);
}

// 2. Real UI fragment
{
  const elf = readFileSync(join(here, 'prebuilt', 'ui-fragment.elf'));
  const one = () => {
    const sim = new RV32();
    sim.loadElf(elf);
    const t0 = performance.now();
    const n = sim.run(2_000_000);
    const ms = performance.now() - t0;
    if (sim.haltReason !== 'ebreak') throw new Error('fragment did not halt');
    return { n, ms };
  };
  one(); // warmup
  const runs = Array.from({ length: 5 }, one);
  const n = runs[0].n;
  console.log(`firmware fragment (run+render):   ${fmt(n, median(runs.map((r) => r.ms)))}`);
}

// 3. Full UI boot + first monitor frame (t=200 ms)
{
  const elf = readFileSync(join(here, 'prebuilt', 'ui-monitor-200ms.elf'));
  const one = () => {
    const sim = new RV32();
    sim.loadElf(elf);
    const t0 = performance.now();
    const n = sim.run(20_000_000);
    const ms = performance.now() - t0;
    if (sim.haltReason !== 'ebreak') throw new Error(`UI did not halt cleanly: ${sim.haltReason}`);
    return { n, ms };
  };
  one(); // warmup
  const runs = Array.from({ length: 5 }, one);
  const n = runs[0].n;
  console.log(`full UI boot+frame (real 14 TUs): ${fmt(n, median(runs.map((r) => r.ms)))}`);
}
