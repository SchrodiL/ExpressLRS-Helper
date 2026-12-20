/*
 * Device simulator: runs the REAL firmware UI (main/v2/v2_ui.c and the other
 * firmware translation units) compiled to a bare-metal RV32IMC ELF, executing
 * the actual RISC-V instructions on the in-page RV32 CPU interpreter and
 * painting the panel to a canvas.
 *
 * The ELF (vendor/ui.rv32.elf) is built by tools/rv32sim/build.mjs with
 * riscv32-esp-elf-gcc from the same 14 translation units as the former wasm
 * build, plus the host hardware-boundary shim in tools/sim/host.c. This module
 * is a thin compatibility export so the editor keeps one simulator surface:
 *   load(url), step(ms), boot(container), loadContainer(bytes), press(),
 *   longPress(), keyDown(), keyUp(), readPanel(), pageCount, ex.sim_*().
 */

export {
  Rv32Simulator as Simulator,
  Rv32Simulator,
  KEY_ADC,
  paintPanel,
} from './rv32-simulator.js';
