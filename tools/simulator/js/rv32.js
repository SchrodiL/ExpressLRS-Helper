/*
 * Minimal, dependency-free RV32IMC interpreter (JavaScript ES module).
 *
 * Works in Node and browsers.  Memory is one contiguous RAM region (default
 * 0x80000000, 8 MiB, matching QEMU's bare-metal virt layout); anything outside
 * RAM is delegated to optional mmioRead/mmioWrite callbacks.  The interpreter
 * implements RV32I, the M extension, the C extension (expanded to RV32I on the
 * fly), Zicsr, a practical subset of machine-mode CSRs, ecall/ebreak/mret, and
 * an instruction budget.
 *
 * Prototype for the pure-JS/offline firmware UI simulator under tools/rv32sim.
 */

export const RV32_DEFAULT_RAM_BASE = 0x80000000;
export const RV32_DEFAULT_RAM_SIZE = 8 * 1024 * 1024;

/** A faulting memory access (outside RAM with no MMIO handler, or misaligned fetch). */
export class BusError extends Error {
  constructor(addr, size = 4, write = false, cause = null) {
    super(`${write ? 'store' : 'load'} fault at 0x${(addr >>> 0).toString(16)}`);
    this.name = 'BusError';
    this.addr = addr >>> 0;
    this.size = size;
    this.write = write;
    this.cause = cause;
  }
}

function sext(value, bits) {
  const shift = 32 - bits;
  return (value << shift) >> shift;
}

function encodeI(op, rd, f3, rs1, imm) {
  return (op | (rd << 7) | (f3 << 12) | (rs1 << 15) | ((imm & 0xfff) << 20)) >>> 0;
}
function encodeR(op, rd, f3, rs1, rs2, f7) {
  return (op | (rd << 7) | (f3 << 12) | (rs1 << 15) | (rs2 << 20) | (f7 << 25)) >>> 0;
}
function encodeS(op, f3, rs1, rs2, imm) {
  return (op | ((imm & 0x1f) << 7) | (f3 << 12) | (rs1 << 15) | (rs2 << 20) |
    (((imm >> 5) & 0x7f) << 25)) >>> 0;
}
function encodeB(op, f3, rs1, rs2, imm) {
  return (op | (((imm >> 1) & 0xf) << 8) | (((imm >> 11) & 1) << 7) |
    (f3 << 12) | (rs1 << 15) | (rs2 << 20) | (((imm >> 5) & 0x3f) << 25) |
    (((imm >> 12) & 1) << 31)) >>> 0;
}
function encodeU(op, rd, upperImm) {
  return (op | (rd << 7) | (upperImm & 0xfffff000)) >>> 0;
}
function encodeJ(op, rd, imm) {
  return (op | (rd << 7) | (imm & 0xff000) | (((imm >> 11) & 1) << 20) |
    (((imm >> 1) & 0x3ff) << 21) | (((imm >> 20) & 1) << 31)) >>> 0;
}

function ciImm(c) {
  return sext(((c >>> 2) & 0x1f) | (((c >>> 12) & 1) << 5), 6);
}
function addi16spImm(c) {
  let imm = 0;
  if (c & 0x1000) imm |= 0x200;      // imm[9] <- inst[12]
  if (c & 0x0040) imm |= 0x010;      // imm[4] <- inst[6]
  if (c & 0x0020) imm |= 0x040;      // imm[6] <- inst[5]
  if (c & 0x0010) imm |= 0x100;      // imm[8] <- inst[4]
  if (c & 0x0008) imm |= 0x080;      // imm[7] <- inst[3]
  if (c & 0x0004) imm |= 0x020;      // imm[5] <- inst[2]
  return sext(imm, 10);
}
function cjImm(c) {
  const imm = (((c >>> 12) & 1) << 11) | (((c >>> 11) & 1) << 4) |
    (((c >>> 9) & 3) << 8) | (((c >>> 8) & 1) << 10) |
    (((c >>> 7) & 1) << 6) | (((c >>> 6) & 1) << 7) |
    (((c >>> 3) & 7) << 1) | (((c >>> 2) & 1) << 5);
  return sext(imm, 12);
}
function cbImm(c) {
  const imm = (((c >>> 12) & 1) << 8) | (((c >>> 10) & 3) << 3) |
    (((c >>> 5) & 3) << 6) | (((c >>> 3) & 3) << 1) |
    (((c >>> 2) & 1) << 5);
  return sext(imm, 9);
}

/**
 * Expand one 16-bit RVC instruction into the equivalent RV32I 32-bit encoding.
 * Returns 0 for reserved / unsupported (F/D-only) encodings.
 */
export function expandCompressed(raw) {
  const c = raw & 0xffff;
  const op = c & 3;
  const f3 = (c >>> 13) & 7;
  if (op === 0) {
    const rdp = 8 + ((c >>> 2) & 7);
    const rs1p = 8 + ((c >>> 7) & 7);
    if (f3 === 0) {
      const nzuimm = (((c >>> 7) & 0xf) << 6) | (((c >>> 11) & 3) << 4) |
        (((c >>> 5) & 1) << 3) | (((c >>> 6) & 1) << 2);
      if (nzuimm === 0) return 0;
      return encodeI(0x13, rdp, 0, 2, nzuimm); // c.addi4spn
    }
    const uimm = (((c >>> 10) & 7) << 3) | (((c >>> 6) & 1) << 2) |
      (((c >>> 5) & 1) << 6);
    if (f3 === 2) return encodeI(0x03, rdp, 2, rs1p, uimm); // c.lw
    if (f3 === 6) {
      const rs2p = 8 + ((c >>> 2) & 7);
      return encodeS(0x23, 2, rs1p, rs2p, uimm); // c.sw
    }
    return 0;
  }
  if (op === 1) {
    const rd = (c >>> 7) & 31;
    switch (f3) {
      case 0: return encodeI(0x13, rd, 0, rd, ciImm(c));       // c.addi / c.nop
      case 1: return encodeJ(0x6f, 1, cjImm(c));               // c.jal (RV32)
      case 2: return encodeI(0x13, rd, 0, 0, ciImm(c));        // c.li
      case 3: {
        if (rd === 2) {
          const imm = addi16spImm(c);
          if (imm === 0) return 0;
          return encodeI(0x13, 2, 0, 2, imm);                  // c.addi16sp
        }
        const imm6 = ciImm(c);
        if (imm6 === 0) return 0;
        return encodeU(0x37, rd, imm6 << 12);                  // c.lui
      }
      case 4: {
        const f2 = (c >>> 10) & 3;
        const rdp = 8 + ((c >>> 7) & 7);
        if (f2 === 0) {
          if (c & 0x1000) return 0; // shamt[5] must be 0 on RV32
          return encodeI(0x13, rdp, 5, rdp, (c >>> 2) & 31);   // c.srli
        }
        if (f2 === 1) {
          if (c & 0x1000) return 0;
          return encodeI(0x13, rdp, 5, rdp, 0x400 | ((c >>> 2) & 31)); // c.srai
        }
        if (f2 === 2) return encodeI(0x13, rdp, 7, rdp, ciImm(c)); // c.andi
        if (c & 0x1000) return 0;
        const sub = (c >>> 5) & 3;
        const rs2p = 8 + ((c >>> 2) & 7);
        if (sub === 0) return encodeR(0x33, rdp, 0, rdp, rs2p, 0x20); // c.sub
        if (sub === 1) return encodeR(0x33, rdp, 4, rdp, rs2p, 0);    // c.xor
        if (sub === 2) return encodeR(0x33, rdp, 6, rdp, rs2p, 0);    // c.or
        return encodeR(0x33, rdp, 7, rdp, rs2p, 0);                   // c.and
      }
      case 5: return encodeJ(0x6f, 0, cjImm(c));               // c.j
      case 6:
      case 7: {
        const rs1p = 8 + ((c >>> 7) & 7);
        return encodeB(0x63, f3 === 6 ? 0 : 1, rs1p, 0, cbImm(c)); // c.beqz/bnez
      }
      default: return 0;
    }
  }
  if (op === 2) {
    const rd = (c >>> 7) & 31;
    const rs2 = (c >>> 2) & 31;
    switch (f3) {
      case 0:
        if (c & 0x1000) return 0;
        return encodeI(0x13, rd, 1, rd, rs2);                  // c.slli
      case 2: {
        if (rd === 0) return 0;
        const uimm = (((c >>> 2) & 3) << 6) | (((c >>> 4) & 7) << 2) |
          (((c >>> 12) & 1) << 5);
        return encodeI(0x03, rd, 2, 2, uimm);                  // c.lwsp
      }
      case 4: {
        const bit12 = (c >>> 12) & 1;
        if (!bit12) {
          if (rs2 === 0) {
            if (rd === 0) return 0;
            return encodeI(0x67, 0, 0, rd, 0);                 // c.jr
          }
          return encodeR(0x33, rd, 0, 0, rs2, 0);              // c.mv
        }
        if (rd === 0 && rs2 === 0) return 0x00100073;          // c.ebreak
        if (rs2 === 0) return encodeI(0x67, 1, 0, rd, 0);       // c.jalr
        return encodeR(0x33, rd, 0, rd, rs2, 0);               // c.add
      }
      case 6: {
        const uimm = (((c >>> 9) & 0xf) << 2) | (((c >>> 7) & 3) << 6);
        return encodeS(0x23, 2, 2, rs2, uimm);                 // c.swsp
      }
      default: return 0;
    }
  }
  return 0;
}

/** Unsigned high 32 bits of a 32x32->64-bit unsigned multiply. */
function mulhu(a, b) {
  a >>>= 0; b >>>= 0;
  const a0 = a & 0xffff, a1 = a >>> 16;
  const b0 = b & 0xffff, b1 = b >>> 16;
  const p00 = a0 * b0;
  const p01 = a0 * b1;
  const p10 = a1 * b0;
  const p11 = a1 * b1;
  const mid = (p00 >>> 16) + (p01 & 0xffff) + (p10 & 0xffff);
  return (p11 + (p01 >>> 16) + (p10 >>> 16) + (mid >>> 16)) >>> 0;
}

/** Decode ELF32 little-endian RISC-V executables, returning loadable segments and symbols. */
export function parseElf(image) {
  const bytes = image instanceof Uint8Array ? image : new Uint8Array(image);
  const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (bytes.length < 52 || bytes[0] !== 0x7f || bytes[1] !== 0x45 ||
      bytes[2] !== 0x4c || bytes[3] !== 0x46) {
    throw new Error('not an ELF file');
  }
  if (bytes[4] !== 1 || bytes[5] !== 1) throw new Error('expected ELF32 little-endian');
  if (dv.getUint16(18, true) !== 243) throw new Error('not a RISC-V ELF (e_machine != 243)');
  const entry = dv.getUint32(24, true);
  const phoff = dv.getUint32(28, true);
  const shoff = dv.getUint32(32, true);
  const phentsize = dv.getUint16(42, true);
  const phnum = dv.getUint16(44, true);
  const shentsize = dv.getUint16(46, true);
  const shnum = dv.getUint16(48, true);
  const segments = [];
  for (let i = 0; i < phnum; i++) {
    const p = phoff + i * phentsize;
    if (dv.getUint32(p, true) !== 1) continue; // PT_LOAD
    const seg = {
      offset: dv.getUint32(p + 4, true),
      vaddr: dv.getUint32(p + 8, true),
      paddr: dv.getUint32(p + 12, true),
      filesz: dv.getUint32(p + 16, true),
      memsz: dv.getUint32(p + 20, true),
      flags: dv.getUint32(p + 24, true),
    };
    if (seg.offset + seg.filesz > bytes.length) throw new Error('ELF segment out of file bounds');
    segments.push(seg);
  }
  const sections = [];
  const symbols = new Map();
  const allSymbols = [];
  for (let i = 0; i < shnum; i++) {
    const s = shoff + i * shentsize;
    if (s + 40 > bytes.length) break;
    const sh = {
      nameOff: dv.getUint32(s, true), type: dv.getUint32(s + 4, true),
      flags: dv.getUint32(s + 8, true), addr: dv.getUint32(s + 12, true),
      offset: dv.getUint32(s + 16, true), size: dv.getUint32(s + 20, true),
      link: dv.getUint32(s + 24, true), info: dv.getUint32(s + 28, true),
      entsize: dv.getUint32(s + 36, true),
    };
    sections.push(sh);
  }
  const readCString = (off) => {
    let end = off;
    while (end < bytes.length && bytes[end] !== 0) end++;
    let str = '';
    for (let j = off; j < end; j++) str += String.fromCharCode(bytes[j]);
    return str;
  };
  for (const sh of sections) {
    if (sh.type !== 2) continue; // SHT_SYMTAB
    const strtab = sections[sh.link];
    if (!strtab) continue;
    const count = sh.entsize ? Math.floor(sh.size / sh.entsize) : Math.floor(sh.size / 16);
    for (let i = 0; i < count; i++) {
      const e = sh.offset + i * (sh.entsize || 16);
      if (e + 16 > bytes.length) break;
      const nameOff = dv.getUint32(e, true);
      const value = dv.getUint32(e + 4, true);
      const size = dv.getUint32(e + 8, true);
      const info = bytes[e + 12];
      const shndx = dv.getUint16(e + 14, true);
      if (nameOff === 0 || shndx === 0) continue;
      const name = readCString(strtab.offset + nameOff);
      const sym = { name, value, size, info, shndx };
      allSymbols.push(sym);
      // Prefer the first defined occurrence, as C static symbols can repeat.
      if (!symbols.has(name)) symbols.set(name, value);
    }
  }
  return { entry, segments, sections, symbols, allSymbols };
}

export class RV32 {
  constructor({
    ramBase = RV32_DEFAULT_RAM_BASE,
    ramSize = RV32_DEFAULT_RAM_SIZE,
    mmioRead = null,
    mmioWrite = null,
  } = {}) {
    this.ramBase = ramBase >>> 0;
    this.ramSize = ramSize >>> 0;
    this.ram = new Uint8Array(this.ramSize);
    this.view = new DataView(this.ram.buffer);
    this.mmioRead = mmioRead;
    this.mmioWrite = mmioWrite;
    this.regs = new Uint32Array(32);
    this.pc = this.ramBase;
    this.csr = new Uint32Array(4096);
    this.csr[0x300] = 0x1800; // mstatus: MPP = M
    this.csr[0x301] = 0x40001104; // misa: RV32 I M C
    this.halted = false;
    this.haltReason = null;
    this.haltInfo = null;
    this.instructions = 0;
    this.cycles = 0;
    this.lastRunSteps = 0;
    this.symbols = new Map();
    this.entry = this.ramBase;
  }

  reset({ pc = this.ramBase, clearRam = false } = {}) {
    if (clearRam) this.ram.fill(0);
    this.regs.fill(0);
    this.csr.fill(0);
    this.csr[0x300] = 0x1800;
    this.csr[0x301] = 0x40001104;
    this.pc = pc >>> 0;
    this.halted = false;
    this.haltReason = null;
    this.haltInfo = null;
    this.instructions = 0;
    this.cycles = 0;
  }

  /** Halt from outside the CPU (e.g. an MMIO callback). */
  halt(reason = 'external', info = null) {
    this.halted = true;
    this.haltReason = reason;
    this.haltInfo = info;
  }

  /** Load an ELF32 image into RAM, set PC to its entry point, and record symbols. */
  loadElf(image) {
    const elf = parseElf(image);
    const bytes = image instanceof Uint8Array ? image : new Uint8Array(image);
    for (const seg of elf.segments) {
      const off = (seg.paddr - this.ramBase) >>> 0;
      if (off > this.ramSize || seg.filesz > this.ramSize - off) {
        throw new Error(`ELF segment 0x${seg.paddr.toString(16)}+0x${seg.memsz.toString(16)} is outside RAM`);
      }
      this.ram.set(bytes.subarray(seg.offset, seg.offset + seg.filesz), off);
      if (seg.memsz > seg.filesz) this.ram.fill(0, off + seg.filesz, off + seg.memsz);
    }
    this.pc = elf.entry >>> 0;
    this.entry = elf.entry >>> 0;
    this.symbols = elf.symbols;
    this.halted = false;
    return elf;
  }

  /** Load a flat binary at an explicit address. */
  loadBinary(addr, bytes) {
    const off = (addr - this.ramBase) >>> 0;
    if (off > this.ramSize || bytes.length > this.ramSize - off) throw new Error('binary outside RAM');
    this.ram.set(bytes, off);
  }

  // ---- memory -------------------------------------------------------------

  _mmioRead(addr, size) {
    if (this.mmioRead) {
      const v = this.mmioRead(addr >>> 0, size);
      if (v !== undefined && v !== null) return Number(v) >>> 0;
    }
    throw new BusError(addr, size, false);
  }

  _mmioWrite(addr, size, value) {
    if (this.mmioWrite) {
      this.mmioWrite(addr >>> 0, size, value >>> 0);
      return;
    }
    throw new BusError(addr, size, true);
  }

  readU8(addr) {
    const off = (addr - this.ramBase) >>> 0;
    if (off < this.ramSize) return this.ram[off];
    return this._mmioRead(addr, 1) & 0xff;
  }

  readU16(addr) {
    const off = (addr - this.ramBase) >>> 0;
    if (off <= this.ramSize - 2) return this.view.getUint16(off, true);
    return this._mmioRead(addr, 2) & 0xffff;
  }

  readU32(addr) {
    const off = (addr - this.ramBase) >>> 0;
    if (off <= this.ramSize - 4) return this.view.getUint32(off, true);
    return this._mmioRead(addr, 4) >>> 0;
  }

  writeU8(addr, value) {
    const off = (addr - this.ramBase) >>> 0;
    if (off < this.ramSize) {
      this.ram[off] = value & 0xff;
      return;
    }
    this._mmioWrite(addr, 1, value);
  }

  writeU16(addr, value) {
    const off = (addr - this.ramBase) >>> 0;
    if (off <= this.ramSize - 2) {
      this.view.setUint16(off, value & 0xffff, true);
      return;
    }
    this._mmioWrite(addr, 2, value);
  }

  writeU32(addr, value) {
    const off = (addr - this.ramBase) >>> 0;
    if (off <= this.ramSize - 4) {
      this.view.setUint32(off, value >>> 0, true);
      return;
    }
    this._mmioWrite(addr, 4, value);
  }

  readBytes(addr, length) {
    const out = new Uint8Array(length);
    for (let i = 0; i < length; i++) out[i] = this.readU8((addr + i) >>> 0);
    return out;
  }

  writeBytes(addr, bytes) {
    for (let i = 0; i < bytes.length; i++) this.writeU8((addr + i) >>> 0, bytes[i]);
  }

  /** Read a NUL-terminated ASCII string from guest memory. */
  readCString(addr, max = 4096) {
    let out = '';
    for (let i = 0; i < max; i++) {
      const b = this.readU8((addr + i) >>> 0);
      if (b === 0) break;
      out += String.fromCharCode(b);
    }
    return out;
  }

  // ---- CSRs ---------------------------------------------------------------

  _csrRead(addr, instretNow, cyclesNow) {
    addr &= 0xfff;
    switch (addr) {
      case 0xb00: case 0xc00: return cyclesNow >>> 0;
      case 0xb01: case 0xc01: return cyclesNow >>> 0;
      case 0xb02: case 0xc02: return instretNow >>> 0;
      case 0xb80: case 0xc80: case 0xb81: case 0xc81: case 0xb82: case 0xc82:
        return 0;
      case 0xf11: case 0xf12: case 0xf13: case 0xf14: case 0xf15:
        return 0; // mvendorid, marchid, mimpid, mhartid, mconfigptr
      default:
        return this.csr[addr] >>> 0;
    }
  }

  _csrWrite(addr, value) {
    addr &= 0xfff;
    if (((addr >>> 10) & 3) === 3) return false; // read-only CSR
    value >>>= 0;
    switch (addr) {
      case 0x301: return true; // misa is WARL; keep the RV32IMC value
      case 0xb00: case 0xb02: case 0xb80: case 0xb82:
        this.csr[addr] = value;
        return true;
      case 0x300: // mstatus: keep MIE/MPIE/MPP and the common writable fields
        this.csr[addr] = value & 0x0007f819;
        return true;
      case 0x305: // mtvec: direct mode, 4-byte aligned base
        this.csr[addr] = value & 0xfffffffc;
        return true;
      default:
        this.csr[addr] = value;
        return true;
    }
  }

  /** Programmatic CSR access for hosts/tests. */
  readCsr(addr) {
    return this._csrRead(addr, this.instructions, this.cycles);
  }
  writeCsr(addr, value) {
    return this._csrWrite(addr, value);
  }

  // ---- traps --------------------------------------------------------------

  _raise(cause, tval, pc) {
    const mtvec = this.csr[0x305] >>> 0;
    const base = (mtvec & 0xfffffffc) >>> 0;
    if (base !== 0) {
      this.csr[0x341] = pc >>> 0; // mepc
      this.csr[0x342] = cause >>> 0; // mcause
      this.csr[0x343] = tval >>> 0; // mtval
      let ms = this.csr[0x300] >>> 0;
      const mie = (ms >>> 3) & 1;
      ms = (ms & ~((1 << 7) | (1 << 3) | (3 << 11))) | (mie << 7) | (3 << 11);
      this.csr[0x300] = ms >>> 0;
      this.pc = base;
      return true;
    }
    const reasons = {
      0: 'fetch-misaligned', 1: 'fetch-access', 2: 'illegal', 3: 'ebreak',
      4: 'load-misaligned', 5: 'load-access', 6: 'store-misaligned',
      7: 'store-access', 11: 'ecall', 12: 'ecall',
    };
    this.halted = true;
    this.haltReason = reasons[cause] || 'trap';
    this.haltInfo = { pc: pc >>> 0, cause, tval: tval >>> 0 };
    return false;
  }

  _illegal(raw, pc) {
    const handled = this._raise(2, raw >>> 0, pc);
    if (!handled) this.pc = pc >>> 0;
    return handled;
  }

  // ---- execution ----------------------------------------------------------

  _fetch16(addr) {
    const off = (addr - this.ramBase) >>> 0;
    if ((off & 1) !== 0) throw new BusError(addr, 2, false, 0);
    if (off <= this.ramSize - 2) return this.ram[off] | (this.ram[off + 1] << 8);
    return this._mmioRead(addr, 2) & 0xffff;
  }

  _fetchInstruction(pc) {
    const lo = this._fetch16(pc);
    if ((lo & 3) !== 3) return { insn: expandCompressed(lo), len: 2, raw: lo };
    const hi = this._fetch16((pc + 2) >>> 0);
    return { insn: (lo | (hi << 16)) >>> 0, len: 4, raw: (lo | (hi << 16)) >>> 0 };
  }

  /**
   * Execute up to maxSteps instructions (default 1,000,000).
   * Returns the number of instructions executed in this call.
   */
  run(maxSteps = 1000000) {
    const regs = this.regs;
    const ram = this.ram;
    const view = this.view;
    const ramBase = this.ramBase;
    const ramSize = this.ramSize;
    const csr = this.csr;
    let steps = 0;
    const self = this;

    // Local fast accessors; the cold path handles MMIO and throws BusError.
    const read8 = (addr) => {
      const off = (addr - ramBase) >>> 0;
      if (off < ramSize) return ram[off];
      return self._mmioRead(addr, 1) & 0xff;
    };
    const read16 = (addr) => {
      const off = (addr - ramBase) >>> 0;
      if (off <= ramSize - 2) return view.getUint16(off, true);
      return self._mmioRead(addr, 2) & 0xffff;
    };
    const read32 = (addr) => {
      const off = (addr - ramBase) >>> 0;
      if (off <= ramSize - 4) return view.getUint32(off, true);
      return self._mmioRead(addr, 4) >>> 0;
    };
    const write8 = (addr, val) => {
      const off = (addr - ramBase) >>> 0;
      if (off < ramSize) { ram[off] = val & 0xff; return; }
      self._mmioWrite(addr, 1, val);
    };
    const write16 = (addr, val) => {
      const off = (addr - ramBase) >>> 0;
      if (off <= ramSize - 2) { view.setUint16(off, val & 0xffff, true); return; }
      self._mmioWrite(addr, 2, val);
    };
    const write32 = (addr, val) => {
      const off = (addr - ramBase) >>> 0;
      if (off <= ramSize - 4) { view.setUint32(off, val >>> 0, true); return; }
      self._mmioWrite(addr, 4, val);
    };
    const fetch16 = (addr) => {
      const off = (addr - ramBase) >>> 0;
      if ((off & 1) !== 0) throw new BusError(addr, 2, false, 0);
      if (off <= ramSize - 2) return ram[off] | (ram[off + 1] << 8);
      return self._mmioRead(addr, 2) & 0xffff;
    };

    while (steps < maxSteps && !self.halted) {
      const pc = self.pc >>> 0;
      let insn;
      let len;
      let raw;
      try {
        const lo = fetch16(pc);
        if ((lo & 3) !== 3) {
          raw = lo;
          insn = expandCompressed(lo);
          len = 2;
        } else {
          const hi = fetch16((pc + 2) >>> 0);
          raw = (lo | (hi << 16)) >>> 0;
          insn = raw;
          len = 4;
        }
      } catch (e) {
        if (e instanceof BusError) {
          steps++;
          const cause = e.cause !== null ? e.cause : 1;
          const handled = self._raise(cause, e.addr, pc);
          if (!handled) self.pc = pc;
          continue;
        }
        throw e;
      }
      steps++;
      self.pc = (pc + len) >>> 0; // default sequential next PC

      if (insn === 0) {
        // Reserved/unsupported compressed encoding (raw is 16-bit) or 0x00000000.
        self._illegal(raw, pc);
        continue;
      }

      try {
        const opcode = insn & 0x7f;
        const rd = (insn >>> 7) & 31;
        const f3 = (insn >>> 12) & 7;
        const rs1 = (insn >>> 15) & 31;
        const rs2 = (insn >>> 20) & 31;
        const f7 = insn >>> 25;
        const a = regs[rs1];
        const b = regs[rs2];

        switch (opcode) {
          case 0x37: // LUI
            if (rd !== 0) regs[rd] = (insn & 0xfffff000) >>> 0;
            break;
          case 0x17: // AUIPC
            if (rd !== 0) regs[rd] = (pc + (insn & 0xfffff000)) >>> 0;
            break;
          case 0x6f: { // JAL
            const immJ = ((insn & 0xff000) | ((insn >>> 9) & 0x800) |
              (((insn >>> 21) & 0x3ff) << 1) | (((insn >>> 31) & 1) << 20));
            const off = (immJ << 11) >> 11; // sign extend 21 bits
            if (rd !== 0) regs[rd] = (pc + len) >>> 0;
            self.pc = (pc + off) >>> 0;
            break;
          }
          case 0x67: { // JALR
            if (f3 !== 0) { self._illegal(raw, pc); break; }
            const target = ((a + ((insn | 0) >> 20)) & 0xfffffffe) >>> 0;
            if (rd !== 0) regs[rd] = (pc + len) >>> 0;
            self.pc = target;
            break;
          }
          case 0x63: { // branches
            let taken = false;
            switch (f3) {
              case 0: taken = a === b; break;
              case 1: taken = a !== b; break;
              case 4: taken = (a | 0) < (b | 0); break;
              case 5: taken = (a | 0) >= (b | 0); break;
              case 6: taken = a < b; break;
              case 7: taken = a >= b; break;
              default: self._illegal(raw, pc); break;
            }
            if (taken) {
              const immB = (((insn >>> 8) & 0xf) << 1) | (((insn >>> 25) & 0x3f) << 5) |
                (((insn >>> 7) & 1) << 11) | ((((insn | 0) >> 31)) << 12);
              self.pc = (pc + immB) >>> 0;
            }
            break;
          }
          case 0x03: { // loads
            const addr = (a + ((insn | 0) >> 20)) >>> 0;
            let val;
            switch (f3) {
              case 0: val = (read8(addr) << 24) >> 24; break; // LB
              case 1: val = (read16(addr) << 16) >> 16; break; // LH
              case 2: val = read32(addr); break; // LW
              case 4: val = read8(addr); break; // LBU
              case 5: val = read16(addr); break; // LHU
              default: self._illegal(raw, pc); continue;
            }
            if (rd !== 0) regs[rd] = val >>> 0;
            break;
          }
          case 0x23: { // stores
            const addr = (a + ((((insn | 0) >> 25) << 5) | ((insn >>> 7) & 0x1f))) >>> 0;
            if (f3 === 0) write8(addr, b);
            else if (f3 === 1) write16(addr, b);
            else if (f3 === 2) write32(addr, b);
            else self._illegal(raw, pc);
            break;
          }
          case 0x13: { // OP-IMM
            const imm = (insn | 0) >> 20;
            let val;
            switch (f3) {
              case 0: val = (a + imm) >>> 0; break; // ADDI
              case 2: val = ((a | 0) < imm) ? 1 : 0; break; // SLTI
              case 3: val = a < (imm >>> 0) ? 1 : 0; break; // SLTIU
              case 4: val = (a ^ imm) >>> 0; break;
              case 6: val = (a | imm) >>> 0; break;
              case 7: val = (a & imm) >>> 0; break;
              case 1: // SLLI
                if (f7 !== 0) { self._illegal(raw, pc); continue; }
                val = (a << ((insn >>> 20) & 31)) >>> 0;
                break;
              case 5: // SRLI / SRAI
                if (f7 === 0) val = a >>> ((insn >>> 20) & 31);
                else if (f7 === 0x20) val = ((a | 0) >> ((insn >>> 20) & 31)) >>> 0;
                else { self._illegal(raw, pc); continue; }
                break;
              default: self._illegal(raw, pc); continue;
            }
            if (rd !== 0) regs[rd] = val >>> 0;
            break;
          }
          case 0x33: { // OP + M
            let val;
            if (f7 === 1) {
              switch (f3) {
                case 0: val = Math.imul(a, b) >>> 0; break; // MUL
                case 1: val = (mulhu(a, b) - (((a | 0) < 0) ? b : 0) - (((b | 0) < 0) ? a : 0)) >>> 0; break; // MULH
                case 2: val = (mulhu(a, b) - (((a | 0) < 0) ? b : 0)) >>> 0; break; // MULHSU
                case 3: val = mulhu(a, b); break; // MULHU
                case 4: // DIV
                  if (b === 0) val = 0xffffffff;
                  else if (a === 0x80000000 && b === 0xffffffff) val = 0x80000000;
                  else val = ((a | 0) / (b | 0)) >>> 0;
                  break;
                case 5: // DIVU
                  val = b === 0 ? 0xffffffff : Math.floor(a / b) >>> 0;
                  break;
                case 6: // REM
                  if (b === 0) val = a;
                  else if (a === 0x80000000 && b === 0xffffffff) val = 0;
                  else val = ((a | 0) % (b | 0)) >>> 0;
                  break;
                case 7: // REMU
                  val = b === 0 ? a : (a % b) >>> 0;
                  break;
                default: self._illegal(raw, pc); continue;
              }
            } else if (f7 === 0) {
              switch (f3) {
                case 0: val = (a + b) >>> 0; break;
                case 1: val = (a << (b & 31)) >>> 0; break;
                case 2: val = ((a | 0) < (b | 0)) ? 1 : 0; break;
                case 3: val = a < b ? 1 : 0; break;
                case 4: val = (a ^ b) >>> 0; break;
                case 5: val = a >>> (b & 31); break;
                case 6: val = (a | b) >>> 0; break;
                case 7: val = (a & b) >>> 0; break;
                default: self._illegal(raw, pc); continue;
              }
            } else if (f7 === 0x20) {
              if (f3 === 0) val = (a - b) >>> 0;
              else if (f3 === 5) val = ((a | 0) >> (b & 31)) >>> 0;
              else { self._illegal(raw, pc); continue; }
            } else {
              self._illegal(raw, pc);
              continue;
            }
            if (rd !== 0) regs[rd] = val >>> 0;
            break;
          }
          case 0x0f: { // MISC-MEM: fence / fence.i / pause (Zihintpause)
            if (f3 !== 0 && f3 !== 1 && insn !== 0x0100000f) { self._illegal(raw, pc); }
            break;
          }
          case 0x73: { // SYSTEM / Zicsr
            if (f3 === 0) {
              const imm = (insn >>> 20) & 0xfff;
              if (imm === 0x000) { // ECALL
                const handled = self._raise(11, 0, pc);
                if (!handled) self.pc = (pc + len) >>> 0;
              } else if (imm === 0x001) { // EBREAK
                const handled = self._raise(3, 0, pc);
                if (!handled) self.pc = (pc + len) >>> 0;
              } else if (imm === 0x302) { // MRET
                let ms = csr[0x300] >>> 0;
                const mpie = (ms >>> 7) & 1;
                ms = (ms & ~((1 << 3) | (1 << 7) | (3 << 11))) | (mpie << 3) | (1 << 7);
                csr[0x300] = ms >>> 0;
                self.pc = csr[0x341] >>> 0;
              } else if (imm === 0x105) { // WFI (single hart, no interrupts): nop
              } else {
                self._illegal(raw, pc);
              }
              break;
            }
            if (f3 !== 1 && f3 !== 2 && f3 !== 3 && f3 !== 5 && f3 !== 6 && f3 !== 7) {
              self._illegal(raw, pc);
              continue;
            }
            const caddr = (insn >>> 20) & 0xfff;
            const now = (self.instructions + steps) >>> 0;
            const old = self._csrRead(caddr, now, now);
            const src = (f3 >= 5) ? rs1 : a;
            let write = false;
            let newVal = 0;
            if (f3 === 1 || f3 === 5) { write = true; newVal = src; }
            else if (f3 === 2 || f3 === 6) { if (rs1 !== 0) { write = true; newVal = old | src; } }
            else { if (rs1 !== 0) { write = true; newVal = old & ~src; } }
            if (write && !self._csrWrite(caddr, newVal)) {
              self._illegal(raw, pc);
              continue;
            }
            if (rd !== 0) regs[rd] = old >>> 0;
            break;
          }
          default:
            self._illegal(raw, pc);
            break;
        }
      } catch (e) {
        if (e instanceof BusError) {
          const handled = self._raise(e.write ? 7 : 5, e.addr, pc);
          if (!handled) self.pc = pc;
          continue;
        }
        throw e;
      }
    }
    this.instructions = (this.instructions + steps) >>> 0;
    this.cycles = (this.cycles + steps) >>> 0;
    this.lastRunSteps = steps;
    return steps;
  }

  /** Execute a single instruction. */
  step() {
    return this.run(1) === 1;
  }

  /**
   * Call a guest function (cdecl) until it returns to a sentinel address.
   * The function must return via `ret` (ra = sentinel).  The stop sentinel
   * causes an instruction fetch fault at an unmapped address, which we catch.
   */
  callFunction(fnAddr, args = [], { maxSteps = 10000000 } = {}) {
    const sp = (this.ramBase + this.ramSize - 16) >>> 0;
    const sentinel = 0xfffffff0; // outside RAM, 2-byte aligned, never mapped
    this.regs[2] = sp;
    for (let i = 0; i < Math.min(args.length, 8); i++) this.regs[10 + i] = args[i] >>> 0;
    this.regs[1] = sentinel;
    this.pc = fnAddr >>> 0;
    this.halted = false;
    this.haltReason = null;
    let total = 0;
    while (!this.halted && total < maxSteps) {
      const n = this.run(Math.min(1000000, maxSteps - total));
      total += n;
      if (n === 0) break;
    }
    if (this.haltReason === 'fetch-access' && this.haltInfo && this.haltInfo.pc === sentinel) {
      this.haltReason = 'returned';
      this.haltInfo = null;
      return { value: this.regs[10] >>> 0, steps: total, haltReason: 'returned' };
    }
    return { value: this.regs[10] >>> 0, steps: total, haltReason: this.haltReason, haltInfo: this.haltInfo };
  }
}

export default RV32;
