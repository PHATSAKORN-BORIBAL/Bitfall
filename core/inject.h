// The fault model: which bits exist, and how to flip one.
//
// Every storage element of the simulated chip is addressable as (Target, bit).
// Flash is not a target: the program store is assumed to be immune.
#pragma once
#include "soc.h"

namespace bf {

enum class Target : u32 { Ram, EccBits, Regs, Pipeline, Csrs, Pc, Devices, Count };
constexpr u32 TARGET_COUNT = (u32)Target::Count;

inline const char* target_name(Target t) {
  switch (t) {
    case Target::Ram: return "ram";
    case Target::EccBits: return "ecc-bits";
    case Target::Regs: return "regfile";
    case Target::Pipeline: return "pipeline";
    case Target::Csrs: return "csr";
    case Target::Pc: return "pc";
    case Target::Devices: return "devices";
    default: return "?";
  }
}

struct BitRef { u32* word; u32 bit; };

// Real storage bits of the pipeline latches (32-bit fields plus 6 flag bits each).
constexpr u32 PIPE_BITS = (2 * 32 + 6) + (4 * 32 + 6) + (4 * 32 + 6) + (3 * 32 + 1);
// mstatus(4) mie(1) mtvec(30) mscratch(32) mepc(30) mcause(5) mtval(32) priv(1) pmpcfg(8*5) pmpaddr(8*30)
constexpr u32 CSR_BITS = 4 + 1 + 30 + 32 + 30 + 5 + 32 + 1 + 40 + 240;
// mtimecmp(64), watchdog deadline(32), two 32-bit actuator latches
constexpr u32 DEV_BITS = 64 + 32 + 64;

inline u32 target_bits(Target t, u32 cfg) {
  const u32 cores = cfg & CFG_LOCKSTEP ? 2 : 1;
  switch (t) {
    case Target::Ram: return RAM_WORDS * 32;
    case Target::EccBits: return cfg & CFG_ECC ? RAM_WORDS * 7 : 0;
    case Target::Regs: return 31 * 32 * cores;
    case Target::Pipeline: return PIPE_BITS * cores;
    case Target::Csrs: return CSR_BITS * cores;
    case Target::Pc: return 30 * cores;
    case Target::Devices: return DEV_BITS;
    default: return 0;
  }
}

inline BitRef pipe_bit(Core& c, u32 b) {
  struct Field { u32* w; u32 n; };
  const Field f[] = {
      {&c.ifid.pc, 32}, {&c.ifid.instr, 32}, {&c.ifid.flags, 6},
      {&c.idex.pc, 32}, {&c.idex.instr, 32}, {&c.idex.a, 32}, {&c.idex.b, 32}, {&c.idex.flags, 6},
      {&c.exmem.pc, 32}, {&c.exmem.instr, 32}, {&c.exmem.res, 32}, {&c.exmem.sdata, 32}, {&c.exmem.flags, 6},
      {&c.memwb.pc, 32}, {&c.memwb.instr, 32}, {&c.memwb.val, 32}, {&c.memwb.flags, 1},
  };
  for (const Field& x : f) { if (b < x.n) return {x.w, b}; b -= x.n; }
  return {nullptr, 0};
}

inline BitRef csr_bit(Csrs& s, u32 b) {
  static constexpr u8 MSTATUS_POS[4] = {3, 7, 11, 12};
  static constexpr u8 MCAUSE_POS[5] = {0, 1, 2, 3, 31};
  if (b < 4) return {&s.mstatus, MSTATUS_POS[b]};
  b -= 4;
  if (b < 1) return {&s.mie, 7};
  b -= 1;
  if (b < 30) return {&s.mtvec, b + 2};
  b -= 30;
  if (b < 32) return {&s.mscratch, b};
  b -= 32;
  if (b < 30) return {&s.mepc, b + 2};
  b -= 30;
  if (b < 5) return {&s.mcause, MCAUSE_POS[b]};
  b -= 5;
  if (b < 32) return {&s.mtval, b};
  b -= 32;
  if (b < 1) return {&s.priv, 0};
  b -= 1;
  if (b < 40) return {&s.pmpcfg[b / 20], (b % 20) / 5 * 8 + b % 5};
  b -= 40;
  return {&s.pmpaddr[b / 30], b % 30};
}

// Flips one bit. Returns the word index for RAM faults so callers can report symbols.
inline void flip(Machine& m, Target t, u32 bit) {
  if (bit >= target_bits(t, m.cfg)) return;     // never write outside the modelled storage
  const u32 per_core = target_bits(t, 0);
  Core& c = m.core[t != Target::Ram && t != Target::EccBits && t != Target::Devices && bit >= per_core ? 1 : 0];
  const u32 b = per_core ? bit % per_core : bit;
  switch (t) {
    case Target::Ram: m.ram[bit / 32] ^= 1u << (bit % 32); break;
    case Target::EccBits: m.ecc[bit / 7] ^= (u8)(1u << (bit % 7)); break;
    case Target::Regs: c.regs[1 + b / 32] ^= 1u << (b % 32); break;
    case Target::Pipeline: { const BitRef r = pipe_bit(c, b); *r.word ^= 1u << r.bit; break; }
    case Target::Csrs: {
      const BitRef r = csr_bit(c.csr, b);
      *r.word ^= r.word == &c.csr.priv ? 3u : 1u << r.bit;   // one storage bit encodes U(0)/M(3)
      break;
    }
    case Target::Pc: c.pc ^= 1u << (b + 2); break;
    case Target::Devices:
      if (bit < 64) m.mtimecmp ^= 1ull << bit;
      else if (bit < 96) m.wdt_deadline ^= 1ull << (bit - 64);
      else if (bit < 128) m.act_throttle ^= 1u << (bit - 96);
      else m.act_torque ^= 1u << (bit - 128);
      refresh_next_event(m);
      break;
    default: break;
  }
  m.core[0].sleeping = m.core[1].sleeping = 0;   // re-evaluate WFI with the new state
}

inline void inject(Machine& m, Target t, u32 bit) {
  note(m, Ev::Inject, m.core[0].pc, (u32)t, bit);
  flip(m, t, bit);
}

// Second bit of a two-bit upset: the adjacent cell of the same memory word, check
// byte, register or latch bank. Always a valid bit of the same target.
inline u32 neighbour_bit(Target t, u32 bit) {
  const u32 group = t == Target::Ram ? 32 : t == Target::EccBits ? 7 : target_bits(t, 0);
  const u32 base = bit - bit % group, at = bit - base;
  return base + ((at ^ 1) < group ? at ^ 1 : at - 1);
}

}  // namespace bf
