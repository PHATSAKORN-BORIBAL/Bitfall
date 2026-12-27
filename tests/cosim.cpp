// Lockstep co-simulation: the pipeline against the reference ISS, comparing every
// retired instruction, trap and interrupt on random programs and real firmware.
#include <memory>
#include "check.h"
#include "firmware_images.h"
#include "iss.h"
#include "soc.h"

using namespace bf;

struct Cosim : NoHooks {
  static constexpr bool enabled = true;
  ReferenceIss iss;
  u64 retired = 0, traps = 0, interrupts = 0;
  bool failed = false;
  explicit Cosim(const u32* rom) : iss(rom) {}

  void report(const char* what, u32 pc, u32 instr, u32 dut, u32 ref) {
    if (!failed) std::printf("    mismatch: %s at pc=%08x instr=%08x pipeline=%08x reference=%08x (retired %llu)\n",
                             what, pc, instr, dut, ref, (unsigned long long)retired);
    failed = true;
  }
  void retire(const Machine&, const MemWb& w) {
    if (failed) return;
    retired++;
    const auto s = iss.step(w.val);
    if (s.trapped) return report("reference trapped", w.pc, w.instr, 0, s.cause);
    if (s.pc != w.pc) return report("pc", w.pc, w.instr, w.pc, s.pc);
    if (s.instr != w.instr) return report("instruction", w.pc, w.instr, w.instr, s.instr);
    const u32 dut_rd = writes_rd(w.instr) ? rd(w.instr) : 0;
    if ((u32)s.rd != dut_rd) return report("rd", w.pc, w.instr, dut_rd, (u32)s.rd);
    if (dut_rd && s.value != w.val) return report("value", w.pc, w.instr, w.val, s.value);
  }
  void trap(const Machine&, u32 cause, u32 epc, u32 tval) {
    if (failed) return;
    if (cause & IRQ_BIT) {
      interrupts++;
      if (iss.pc != epc) return report("interrupt pc", epc, 0, epc, iss.pc);
      iss.interrupt(cause);
      return;
    }
    traps++;
    const auto s = iss.step(0);
    if (!s.trapped) return report("pipeline trapped", epc, s.instr, cause, 0);
    if (s.pc != epc) return report("epc", epc, s.instr, epc, s.pc);
    if (s.cause != cause) return report("cause", epc, s.instr, cause, s.cause);
    if (s.tval != tval) return report("tval", epc, s.instr, tval, s.tval);
  }
  bool same_state(const Machine& m) {
    if (failed) return false;
    for (u32 i = 1; i < 32; i++) if (m.core[0].regs[i] != iss.x[i]) { report("final register", i, 0, m.core[0].regs[i], iss.x[i]); return false; }
    for (u32 w = 0; w < RAM_WORDS; w++) {
      u32 r; std::memcpy(&r, iss.ram + w * 4, 4);
      if (r != m.ram[w]) { report("final memory", RAM_BASE + w * 4, 0, m.ram[w], r); return false; }
    }
    return true;
  }
};

// ---- Random program generator ----------------------------------------------
struct Rng { u64 s; u32 operator()(u32 n) { return (u32)(rng_next(s) >> 20) % n; } u32 word() { return (u32)rng_next(s); } };

static u32 enc_r(u32 f7, u32 r2, u32 r1, u32 f3, u32 d, u32 op) { return f7 << 25 | r2 << 20 | r1 << 15 | f3 << 12 | d << 7 | op; }
static u32 enc_i(u32 imm, u32 r1, u32 f3, u32 d, u32 op) { return (imm & 0xfff) << 20 | r1 << 15 | f3 << 12 | d << 7 | op; }
static u32 enc_s(u32 imm, u32 r2, u32 r1, u32 f3) { return ((imm >> 5) & 0x7f) << 25 | r2 << 20 | r1 << 15 | f3 << 12 | (imm & 31) << 7 | OP_STORE; }
static u32 enc_b(u32 imm, u32 r2, u32 r1, u32 f3) {
  return ((imm >> 12) & 1) << 31 | ((imm >> 5) & 0x3f) << 25 | r2 << 20 | r1 << 15 | f3 << 12 | ((imm >> 1) & 15) << 8 | ((imm >> 11) & 1) << 7 | OP_BRANCH;
}
static u32 enc_j(u32 imm, u32 d) {
  return ((imm >> 20) & 1) << 31 | ((imm >> 1) & 0x3ff) << 21 | ((imm >> 11) & 1) << 20 | ((imm >> 12) & 0xff) << 12 | d << 7 | OP_JAL;
}

constexpr u32 HANDLER = 1024;  // word index of the trap handler

// x31 is the RAM base and x30 is handler scratch. Everything else is fair game.
static void random_program(u32* rom, u64 seed) {
  Rng r{seed};
  for (u32 i = 0; i < ROM_WORDS; i++) rom[i] = INSTR_NOP;
  u32 n = 0;
  auto li = [&](u32 d, u32 v) {
    rom[n++] = ((v + 0x800) & 0xfffff000) | d << 7 | OP_LUI;
    rom[n++] = enc_i(v, d, 0, d, OP_IMM);
  };
  li(30, ROM_BASE + HANDLER * 4);
  rom[n++] = enc_i(CSR_MTVEC, 30, 1, 0, OP_SYSTEM);
  li(31, RAM_BASE + 0x800);
  li(29, 0x40000000);
  li(28, 700 + r(400));                      // first timer interrupt
  rom[n++] = enc_s(12, 0, 29, 2);
  rom[n++] = enc_s(8, 28, 29, 2);
  rom[n++] = enc_i(MIE_MTIE, 0, 0, 28, OP_IMM);
  rom[n++] = enc_i(CSR_MIE, 28, 1, 0, OP_SYSTEM);
  // Permit user mode everywhere through a random but usable PMP layout.
  li(28, 0x3fffffff);
  rom[n++] = enc_i(CSR_PMPADDR0 + 3, 28, 1, 0, OP_SYSTEM);
  li(28, (0x1fu << 24) | (r(2) ? (u32)(0x19 << 8) : 0));
  rom[n++] = enc_i(CSR_PMPCFG0, 28, 1, 0, OP_SYSTEM);
  li(28, (RAM_BASE + 0x900) >> 2 | 15);      // read-only window when enabled above
  rom[n++] = enc_i(CSR_PMPADDR0 + 1, 28, 1, 0, OP_SYSTEM);
  for (u32 d = 1; d < 16; d++) li(d, r(3) ? r.word() : (u32)(int)(r(5) - 2));
  if (r(2)) {                                // drop to U-mode, interrupts on
    li(28, ROM_BASE + (n + 7) * 4);
    rom[n++] = enc_i(CSR_MEPC, 28, 1, 0, OP_SYSTEM);
    rom[n++] = enc_i(MSTATUS_MPIE, 0, 0, 28, OP_IMM);
    rom[n++] = enc_i(CSR_MSTATUS, 28, 1, 0, OP_SYSTEM);
    rom[n++] = INSTR_MRET;
    rom[n++] = INSTR_NOP;
  } else {
    rom[n++] = enc_i(CSR_MSTATUS, 8, 6, 0, OP_SYSTEM);   // csrsi mstatus, MIE
  }

  auto reg = [&] { return r(16); };          // small set: lots of hazards
  while (n < HANDLER - 8) {
    const u32 k = r(100);
    if (k < 30) {
      static const u32 f7s[] = {0, 0, 1, 1, 0x20};
      u32 f7 = f7s[r(5)], f3 = r(8);
      if (f7 == 0x20 && f3 != 0 && f3 != 5) f7 = 0;
      rom[n++] = enc_r(f7, reg(), reg(), f3, reg(), OP_REG);
    } else if (k < 50) {
      const u32 f3 = r(8);
      const u32 imm = f3 == 1 ? r(32) : f3 == 5 ? r(32) | (r(2) << 10) : r.word();
      rom[n++] = enc_i(imm, reg(), f3, reg(), OP_IMM);
    } else if (k < 64) {
      static const u32 f3s[] = {0, 1, 2, 2, 4, 5};
      const u32 f3 = f3s[r(6)], mis = r(12) == 0;
      const u32 off = (r(256) * 4 + (mis ? r(4) : (f3 & 3) == 0 ? r(4) : (f3 & 3) == 1 ? r(2) * 2 : 0));
      rom[n++] = enc_i(off, r(20) ? 31 : reg(), f3, reg(), OP_LOAD);
    } else if (k < 76) {
      const u32 f3 = r(3), mis = r(12) == 0;
      const u32 off = (r(256) * 4 + (mis ? r(4) : f3 == 0 ? r(4) : f3 == 1 ? r(2) * 2 : 0));
      rom[n++] = enc_s(off, reg(), r(20) ? 31 : reg(), f3);
    } else if (k < 88) {
      static const u32 f3s[] = {0, 1, 4, 5, 6, 7};
      rom[n++] = enc_b((1 + r(6)) * 4 - (r(40) == 0 ? 2 : 0), reg(), reg(), f3s[r(6)]);
    } else if (k < 91) rom[n++] = enc_j((1 + r(5)) * 4, reg());
    else if (k < 92) { rom[n++] = reg() << 7 | OP_AUIPC; const u32 d = rd(rom[n - 1]); rom[n++] = enc_i(8 + r(3) * 4, d, 0, reg(), OP_JALR); }
    else if (k < 95) rom[n++] = (r.word() & 0xfffff000) | reg() << 7 | (r(2) ? OP_LUI : OP_AUIPC);
    else if (k < 97) {
      static const u32 csrs[] = {CSR_MSCRATCH, CSR_MTVAL, CSR_MCAUSE, CSR_MHARTID, CSR_MCYCLE, 0x123};
      static const u32 f3s[] = {1, 2, 3, 5, 6, 7};
      rom[n++] = enc_i(csrs[r(6)], reg(), f3s[r(6)], reg(), OP_SYSTEM);
    } else if (k < 98) rom[n++] = r(2) ? INSTR_ECALL : INSTR_EBREAK;
    else if (k < 99) rom[n++] = r.word();     // usually illegal
    else rom[n++] = 0x0000000f;               // fence
  }
  rom[n] = enc_j(0, 0);                       // park

  // Handler: skip the faulting instruction, or re-arm the timer on an interrupt.
  n = HANDLER;
  auto put = [&](u32 w) { rom[n++] = w; };
  put(enc_i(CSR_MCAUSE, 0, 2, 30, OP_SYSTEM));
  const u32 bltz = n++;
  put(enc_i(CSR_MEPC, 0, 2, 30, OP_SYSTEM));
  put(enc_i(4, 30, 0, 30, OP_IMM));
  put(enc_i(CSR_MEPC, 30, 1, 0, OP_SYSTEM));
  put(INSTR_MRET);
  rom[bltz] = enc_b((n - bltz) * 4, 0, 30, 4);
  put(0x40000000 | 30 << 7 | OP_LUI);
  put(enc_i(0, 30, 2, 28, OP_LOAD));
  put(enc_i(200 + (u32)(seed % 97), 28, 0, 28, OP_IMM));
  put(enc_s(8, 28, 30, 2));
  put(INSTR_MRET);
}

static void fuzz(u32 cfg, u64 first, int programs, u64 cycles) {
  auto m = std::make_unique<Machine>();
  static u32 rom[ROM_WORDS];
  u64 retired = 0, traps = 0, irqs = 0;
  for (int p = 0; p < programs; p++) {
    random_program(rom, first + (u64)p);
    machine_init(*m, cfg, 1);
    Cosim h(rom);
    machine_run(*m, rom, cycles, h);
    // Drain the pipeline: retired state and committed memory must line up.
    while (!h.failed && (m->core[0].memwb.flags & F_VALID)) machine_cycle(*m, rom, h);
    if (h.failed) { std::printf("    seed %llu\n", (unsigned long long)(first + (u64)p)); CHECK(!h.failed); }
    CHECK(h.same_state(*m));
    retired += h.retired; traps += h.traps; irqs += h.interrupts;
  }
  std::printf("    %d programs, %llu instructions, %llu exceptions, %llu interrupts compared\n", programs,
              (unsigned long long)retired, (unsigned long long)traps, (unsigned long long)irqs);
  CHECK(retired > (u64)programs * 500 && traps > 0 && irqs > 0);
}

#ifdef QUICK
constexpr int PROGRAMS = 600;      // sanitizer builds
#else
constexpr int PROGRAMS = 20000;
#endif
TEST(random_programs_match_reference) { fuzz(0, 1000, PROGRAMS, 6000); }
TEST(random_programs_match_reference_with_ecc) { fuzz(CFG_ECC, 900000, PROGRAMS / 20, 6000); }

static void whole_mission(u32 cfg) {
  auto m = std::make_unique<Machine>();
  const u32* rom = firmware_for(cfg).rom;
  machine_init(*m, cfg, 7);
  Cosim h(rom);
  machine_run(*m, rom, ~0ull, h);
  CHECK(!h.failed);
  CHECK(m->plant.flight == Flight::Landed);
  std::printf("    %llu instructions, %llu system calls, %llu interrupts compared\n", (unsigned long long)h.retired,
              (unsigned long long)h.traps, (unsigned long long)h.interrupts);
}
TEST(full_landing_matches_reference) { whole_mission(CFG_WDT | CFG_ISOLATE); }
TEST(full_landing_matches_reference_hardened) { whole_mission(CFG_WDT | CFG_ISOLATE | CFG_ECC | CFG_SHADOW); }
