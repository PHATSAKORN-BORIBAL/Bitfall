// Reference instruction-set simulator: one instruction at a time, no timing.
//
// Written directly from the RISC-V unprivileged and privileged manuals and kept
// independent of core/isa.h and core/cpu.h on purpose. It is the "second
// opinion" the pipeline is checked against after every retired instruction.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>

class ReferenceIss {
 public:
  struct Step {
    bool trapped = false;
    uint32_t cause = 0, tval = 0;
    uint32_t pc = 0, instr = 0;
    int rd = 0;             // 0 when nothing was written
    uint32_t value = 0;
    bool needs_mmio = false; // load from a device: the caller supplies the value
  };

  uint32_t pc = 0x10000, x[32] = {};
  int priv = 3;
  std::map<uint32_t, uint32_t> csr = {{0x300, 0}, {0x304, 0}, {0x305, 0}, {0x340, 0}, {0x341, 0}, {0x342, 0},
                                      {0x343, 0}, {0x3a0, 0}, {0x3a1, 0}, {0x3b0, 0}, {0x3b1, 0}, {0x3b2, 0},
                                      {0x3b3, 0}, {0x3b4, 0}, {0x3b5, 0}, {0x3b6, 0}, {0x3b7, 0}};
  uint8_t ram[0x4000] = {};

  explicit ReferenceIss(const uint32_t* rom_words) { std::memcpy(rom_, rom_words, sizeof rom_); }

  void interrupt(uint32_t cause) { enter_trap(cause, pc, 0); }

  // Executes one instruction. `device_value` answers reads the ISS cannot know.
  Step step(uint32_t device_value) {
    Step s;
    s.pc = pc;
    if (pc < 0x10000 || pc >= 0x18000 || pc % 4 || !allowed(pc, 4, 'x')) return fault(s, 1, pc);
    std::memcpy(&s.instr, rom_ + (pc - 0x10000), 4);
    const uint32_t in = s.instr;
    auto bits = [in](int hi, int lo) { return (in >> lo) & ((1u << (hi - lo + 1)) - 1); };
    auto sext = [](uint32_t v, int width) { return (int32_t)(v << (32 - width)) >> (32 - width); };
    const int rd = (int)bits(11, 7), a = (int)bits(19, 15), b = (int)bits(24, 20);
    const uint32_t f3 = bits(14, 12), f7 = bits(31, 25), A = x[a], B = x[b];
    const int32_t sA = (int32_t)A, sB = (int32_t)B;
    uint32_t next = pc + 4, out = 0;
    bool write = false;
    auto set = [&](uint32_t v) { out = v; write = true; };

    switch (bits(6, 0)) {
      case 0b0110111: set(in & ~0xfffu); break;
      case 0b0010111: set(pc + (in & ~0xfffu)); break;
      case 0b1101111: {
        const uint32_t off = (uint32_t)sext(bits(31, 31) << 20 | bits(19, 12) << 12 | bits(20, 20) << 11 | bits(30, 21) << 1, 21);
        set(pc + 4);
        next = pc + off;
        if (next % 4) return fault(s, 0, next);
        break;
      }
      case 0b1100111:
        if (f3) return fault(s, 2, in);
        set(pc + 4);
        next = (A + (uint32_t)sext(bits(31, 20), 12)) & ~1u;
        if (next % 4) return fault(s, 0, next);
        break;
      case 0b1100011: {
        bool t;
        switch (f3) {
          case 0b000: t = A == B; break;
          case 0b001: t = A != B; break;
          case 0b100: t = sA < sB; break;
          case 0b101: t = !(sA < sB); break;
          case 0b110: t = A < B; break;
          case 0b111: t = !(A < B); break;
          default: return fault(s, 2, in);
        }
        if (t) {
          next = pc + (uint32_t)sext(bits(31, 31) << 12 | bits(7, 7) << 11 | bits(30, 25) << 5 | bits(11, 8) << 1, 13);
          if (next % 4) return fault(s, 0, next);
        }
        break;
      }
      case 0b0000011: {
        const int width = f3 == 0 || f3 == 4 ? 1 : f3 == 1 || f3 == 5 ? 2 : f3 == 2 ? 4 : 0;
        if (!width) return fault(s, 2, in);
        const uint32_t addr = A + (uint32_t)sext(bits(31, 20), 12);
        if (addr % (uint32_t)width) return fault(s, 4, addr);
        if (!allowed(addr, width, 'r')) return fault(s, 5, addr);
        uint32_t v = 0;
        if (addr >= 0x20000 && addr < 0x24000) std::memcpy(&v, ram + (addr - 0x20000), (size_t)width);
        else if (addr >= 0x10000 && addr < 0x18000) std::memcpy(&v, rom_ + (addr - 0x10000), (size_t)width);
        else if (width == 4 && device(addr, false)) { v = device_value; s.needs_mmio = true; }
        else return fault(s, 5, addr);
        set(f3 == 0 ? (uint32_t)sext(v, 8) : f3 == 1 ? (uint32_t)sext(v, 16) : v);
        break;
      }
      case 0b0100011: {
        if (f3 > 2) return fault(s, 2, in);
        const uint32_t width = 1u << f3, addr = A + (uint32_t)sext(bits(31, 25) << 5 | bits(11, 7), 12);
        if (addr % width) return fault(s, 6, addr);
        if (!allowed(addr, (int)width, 'w')) return fault(s, 7, addr);
        if (addr >= 0x20000 && addr < 0x24000) std::memcpy(ram + (addr - 0x20000), &B, width);
        else if (width != 4 || !device(addr, true)) return fault(s, 7, addr);
        break;
      }
      case 0b0010011: {
        const uint32_t imm = (uint32_t)sext(bits(31, 20), 12), sh = bits(24, 20);
        switch (f3) {
          case 0: set(A + imm); break;
          case 2: set(sA < (int32_t)imm); break;
          case 3: set(A < imm); break;
          case 4: set(A ^ imm); break;
          case 6: set(A | imm); break;
          case 7: set(A & imm); break;
          case 1: if (f7) return fault(s, 2, in); set(A << sh); break;
          case 5:
            if (f7 == 0) set(A >> sh);
            else if (f7 == 0b0100000) set((uint32_t)(sA >> sh));
            else return fault(s, 2, in);
            break;
        }
        break;
      }
      case 0b0110011: {
        const uint32_t key = f7 << 3 | f3;
        switch (key) {
          case 0b0000000'000: set(A + B); break;
          case 0b0100000'000: set(A - B); break;
          case 0b0000000'001: set(A << (B % 32)); break;
          case 0b0000000'010: set(sA < sB); break;
          case 0b0000000'011: set(A < B); break;
          case 0b0000000'100: set(A ^ B); break;
          case 0b0000000'101: set(A >> (B % 32)); break;
          case 0b0100000'101: set((uint32_t)(sA >> (B % 32))); break;
          case 0b0000000'110: set(A | B); break;
          case 0b0000000'111: set(A & B); break;
          case 0b0000001'000: set((uint32_t)((uint64_t)A * B)); break;
          case 0b0000001'001: set((uint32_t)((uint64_t)((int64_t)sA * sB) >> 32)); break;
          case 0b0000001'010: set((uint32_t)((uint64_t)((int64_t)sA * (int64_t)(uint64_t)B) >> 32)); break;
          case 0b0000001'011: set((uint32_t)(((uint64_t)A * B) >> 32)); break;
          case 0b0000001'100: set(!B ? 0xffffffffu : (uint32_t)((int64_t)sA / sB)); break;
          case 0b0000001'101: set(!B ? 0xffffffffu : A / B); break;
          case 0b0000001'110: set(!B ? A : (uint32_t)((int64_t)sA % sB)); break;
          case 0b0000001'111: set(!B ? A : A % B); break;
          default: return fault(s, 2, in);
        }
        break;
      }
      case 0b0001111: break;
      case 0b1110011: {
        if (f3 == 0) {
          if (in == 0x00000073) return fault(s, priv == 3 ? 11 : 8, 0);
          if (in == 0x00100073) return fault(s, 3, pc);
          if (in == 0x10500073) break;                 // wfi: a hint
          if (in == 0x30200073) {
            if (priv != 3) return fault(s, 2, in);
            uint32_t& st = csr[0x300];
            priv = (st >> 11) & 3 ? 3 : 0;
            const bool mpie = st & 0x80;
            st = 0x80 | (mpie ? 8 : 0);
            next = csr[0x341];
            break;
          }
          return fault(s, 2, in);
        }
        if (f3 == 4) return fault(s, 2, in);
        const uint32_t num = bits(31, 20);
        if (priv != 3) return fault(s, 2, in);
        const bool wants_write = f3 == 1 || f3 == 5 || a != 0;
        uint32_t old;
        if (num == 0xb00 || num == 0xb80 || num == 0x344) { old = device_value; s.needs_mmio = true; }
        else if (num == 0xf14) old = 0;
        else if (csr.count(num)) old = csr[num];
        else return fault(s, 2, in);
        if (wants_write) {
          if (!csr.count(num)) return fault(s, 2, in);
          const uint32_t src = f3 & 4 ? (uint32_t)a : A;
          const uint32_t want = (f3 & 3) == 1 ? src : (f3 & 3) == 2 ? (old | src) : (old & ~src);
          csr[num] = legalise(num, want);
        }
        set(old);
        break;
      }
      default: return fault(s, 2, in);
    }
    if (write && rd) { x[rd] = out; s.rd = rd; s.value = out; }
    pc = next;
    return s;
  }

 private:
  uint8_t rom_[0x8000];

  // Device registers that respond, from the memory map in docs/ARCHITECTURE.md.
  static bool device(uint32_t addr, bool write) {
    const uint32_t page = addr & ~0xffu, off = addr & 0xff;
    switch (page) {
      case 0x40000000: return write ? off == 8 || off == 12 : off <= 12;
      case 0x40000100: return !write && off <= 24;
      case 0x40000200: return off <= 4;
      case 0x40000300: case 0x40000400: return write && off == 0;
      case 0x40000500: return write ? off == 8 : off <= 4;
      default: return false;
    }
  }

  static uint32_t legalise(uint32_t num, uint32_t v) {
    if (num == 0x300) { v &= 0x1888; if ((v & 0x1800) != 0x1800) v &= ~0x1800u; return v; }
    if (num == 0x304) return v & 0x80;
    if (num == 0x305 || num == 0x341) return v & ~3u;
    if (num == 0x3a0 || num == 0x3a1) return v & 0x1f1f1f1f;
    if (num >= 0x3b0) return v & 0x3fffffff;
    return v;
  }

  // Byte-wise PMP: slower and structured differently from the hardware model.
  bool allowed(uint32_t addr, int bytes, char kind) {
    if (priv == 3) return true;
    int decided = -1;
    for (int i = 0; i < bytes; i++) {
      const int e = match(addr + (uint32_t)i);
      if (e < 0) return false;
      if (decided < 0) decided = e;
      if (e != decided) return false;
    }
    const uint32_t cfg = csr[0x3a0 + (uint32_t)decided / 4] >> (decided % 4 * 8);
    return cfg & (kind == 'r' ? 1 : kind == 'w' ? 2 : 4);
  }
  int match(uint32_t byte) {
    for (uint32_t i = 0; i < 8; i++) {
      const uint32_t mode = (csr[0x3a0 + i / 4] >> (i % 4 * 8 + 3)) & 3;
      const uint64_t top = (uint64_t)csr[0x3b0 + i] << 2, here = byte;
      if (mode == 1 && here >= (i ? (uint64_t)csr[0x3b0 + i - 1] << 2 : 0) && here < top) return (int)i;
      if (mode == 2 && here >= top && here < top + 4) return (int)i;
      if (mode == 3) {
        uint32_t ones = 0;
        while (ones < 30 && (csr[0x3b0 + i] >> ones) & 1) ones++;
        const uint64_t size = 8ull << ones, base = top & ~(size - 1);
        if (here >= base && here < base + size) return (int)i;
      }
    }
    return -1;
  }

  Step fault(Step s, uint32_t cause, uint32_t tval) {
    s.trapped = true;
    s.cause = cause;
    s.tval = tval;
    enter_trap(cause, pc, tval);
    return s;
  }
  void enter_trap(uint32_t cause, uint32_t epc, uint32_t tval) {
    csr[0x341] = epc & ~3u;
    csr[0x342] = cause;
    csr[0x343] = tval;
    uint32_t& st = csr[0x300];
    st = (st & 8 ? 0x80u : 0u) | (uint32_t)priv << 11;
    priv = 3;
    pc = csr[0x305];
  }
};
