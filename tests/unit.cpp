// Component and whole-system tests of the simulated computer.
#include <cmath>
#include <cstring>
#include <memory>
#include <set>
#include "check.h"
#include "firmware_images.h"
#include "inject.h"

using namespace bf;

static std::unique_ptr<Machine> boot(u32 cfg, u64 seed = 1) {
  auto m = std::make_unique<Machine>();
  machine_init(*m, cfg, seed);
  return m;
}
static void fly(Machine& m) { machine_run(m, firmware_for(m.cfg).rom, ~0ull); }
constexpr u32 ISO = CFG_WDT | CFG_ISOLATE;

// ---- ECC ---------------------------------------------------------------------
static bool ecc_word_ok(u32 word) {
  const u8 check = ecc_encode(word);
  const auto flip_bit = [](u32& w, u8& c, int b) { if (b < 32) w ^= 1u << b; else c ^= (u8)(1u << (b - 32)); };
  for (int a = 0; a < 39; a++) {
    u32 w = word; u8 c = check;
    flip_bit(w, c, a);
    if (ecc_check(w, c) != EccStatus::Corrected || w != word || c != check) return false;
    for (int b = a + 1; b < 39; b++) {
      u32 w2 = word; u8 c2 = check;
      flip_bit(w2, c2, a); flip_bit(w2, c2, b);
      if (ecc_check(w2, c2) != EccStatus::Uncorrectable) return false;
    }
  }
  u32 w = word; u8 c = check;
  return ecc_check(w, c) == EccStatus::Clean;
}
TEST(ecc_corrects_every_single_and_detects_every_double_flip) {
  u64 rng = 5;
  CHECK(ecc_word_ok(0));
  CHECK(ecc_word_ok(~0u));
  for (int b = 0; b < 32; b++) CHECK(ecc_word_ok(1u << b));
  for (int i = 0; i < 2000; i++) CHECK(ecc_word_ok((u32)rng_next(rng)));
}

// ---- Memory protection -------------------------------------------------------
TEST(pmp_regions_and_priorities) {
  Csrs c{};
  c.priv = PRIV_U;
  CHECK(!pmp_allows(c, 0x20000, 4, Access::Read));                    // no entry: deny
  c.pmpaddr[0] = (0x21000 >> 2) | ((0x800 >> 3) - 1);                 // NAPOT 2 KiB, read-only
  c.pmpcfg[0] = 0x19;
  CHECK(pmp_allows(c, 0x21000, 4, Access::Read));
  CHECK(pmp_allows(c, 0x217fc, 4, Access::Read));
  CHECK(!pmp_allows(c, 0x21800, 4, Access::Read));
  CHECK(!pmp_allows(c, 0x20ffc, 4, Access::Read));
  CHECK(!pmp_allows(c, 0x21000, 4, Access::Write));
  c.pmpaddr[1] = 0x3fffffff;                                          // everything, rwx, lower priority
  c.pmpcfg[0] |= 0x1f << 8;
  CHECK(!pmp_allows(c, 0x21000, 4, Access::Write));                   // entry 0 still decides
  CHECK(pmp_allows(c, 0x22000, 4, Access::Write));
  Csrs t{};
  t.priv = PRIV_U;
  t.pmpaddr[0] = 0x20000 >> 2; t.pmpaddr[1] = 0x20100 >> 2;           // TOR [0x20000, 0x20100)
  t.pmpcfg[0] = 0x0b << 8;
  CHECK(pmp_allows(t, 0x20000, 4, Access::Write));
  CHECK(!pmp_allows(t, 0x20100, 4, Access::Read));
  CHECK(!pmp_allows(t, 0x1fffc, 4, Access::Read));
  t.priv = PRIV_M;
  CHECK(pmp_allows(t, 0x90000000, 4, Access::Write));
}

// ---- Pipeline timing ---------------------------------------------------------
static u64 cycles_to_retire(std::initializer_list<u32> body, u32 cfg = 0) {
  static u32 rom[ROM_WORDS];
  for (u32& w : rom) w = INSTR_NOP;
  u32 n = 0;
  for (const u32 w : body) rom[n++] = w;
  struct Stop : NoHooks { u32 last; u64 at = 0; void retire(const Machine& m, const MemWb& w) { if (w.pc == last) at = m.cycle; } } h;
  h.last = ROM_BASE + 4 * n;                                          // first instruction after the body
  auto m = boot(cfg);
  machine_run(*m, rom, 400, h);
  return h.at;
}
TEST(pipeline_hazard_costs) {
  constexpr u32 ADDI = 0x00108093;       // addi x1, x1, 1
  constexpr u32 LUI_RAM = 0x00020137;    // lui  x2, 0x20
  constexpr u32 LW = 0x00012083;         // lw   x1, 0(x2)
  constexpr u32 DIV = 0x0220c0b3;        // div  x1, x1, x2
  constexpr u32 MUL = 0x022080b3;        // mul  x1, x1, x2
  constexpr u32 BEQ_TAKEN = 0x00000463;  // beq  x0, x0, +8
  const u64 base = cycles_to_retire({ADDI, ADDI});
  CHECK_EQ(cycles_to_retire({ADDI, ADDI, ADDI}), base + 1);           // one per cycle, fully forwarded
  CHECK_EQ(cycles_to_retire({LUI_RAM, LW, INSTR_NOP}), base + 1);     // independent use: no bubble
  CHECK_EQ(cycles_to_retire({LUI_RAM, LW, ADDI}), base + 2);          // load-use: one bubble
  CHECK_EQ(cycles_to_retire({LUI_RAM, LW, ADDI}, CFG_ECC), base + 3); // plus one ECC decode cycle
  CHECK_EQ(cycles_to_retire({ADDI, MUL}), base + MUL_STALL);
  CHECK_EQ(cycles_to_retire({ADDI, DIV}), base + DIV_STALL);
  CHECK_EQ(cycles_to_retire({BEQ_TAKEN, ADDI}), base + 1);            // skips one, pays two
}

// ---- Simulation engine -------------------------------------------------------
TEST(fast_forward_is_exact) {
  for (const u32 cfg : {0u, ISO | CFG_ECC, ISO | CFG_ECC | CFG_LOCKSTEP}) {
    auto a = boot(cfg), b = boot(cfg);
    const u32* rom = firmware_for(cfg).rom;
    machine_run(*a, rom, 3000000, true);
    machine_run(*b, rom, 3000000, false);
    CHECK_EQ(machine_hash(*a), machine_hash(*b));
  }
}
TEST(run_stops_exactly_where_asked) {
  auto m = boot(ISO);
  const u32* rom = firmware_for(ISO).rom;
  u64 rng = 77, at = 0;
  for (int i = 0; i < 3000; i++) {              // many of these stops fall into idle time
    at += 1 + (u64)(rng_unit(rng) * 2000);
    machine_run(*m, rom, at);
    CHECK_EQ(m->cycle, at);
  }
}
TEST(snapshots_resume_exactly) {
  const u32 cfg = ISO | CFG_SHADOW | CFG_ECC;
  auto a = boot(cfg, 9), b = std::make_unique<Machine>();
  machine_run(*a, firmware_for(cfg).rom, 4321987);
  std::memcpy((void*)b.get(), a.get(), sizeof(Machine));
  fly(*a);
  fly(*b);
  CHECK(a->done && machine_hash(*a) == machine_hash(*b));
}
TEST(every_injectable_bit_exists_once) {
  const u32 cfg = CFG_ALL;
  auto m = boot(cfg);
  auto pristine = std::make_unique<Machine>();
  std::memcpy((void*)pristine.get(), m.get(), sizeof(Machine));
  const u64 clean = machine_hash(*m);
  for (u32 t = 0; t < TARGET_COUNT; t++) {
    std::set<u64> seen;
    const u32 bits = target_bits((Target)t, cfg), step = bits > 5000 ? 97 : 1;
    for (u32 b = 0; b < bits; b += step) {
      flip(*m, (Target)t, b);
      const u64 h = machine_hash(*m);
      if (h == clean || !seen.insert(h).second) std::printf("    target %s bit %u\n", target_name((Target)t), b);
      CHECK(h != clean);
      flip(*m, (Target)t, b);
      CHECK_EQ(machine_hash(*m), clean);
    }
    CHECK_EQ(seen.size(), (size_t)((bits + step - 1) / step));
  }
}

TEST(double_upsets_stay_inside_their_target) {
  for (const u32 cfg : {(u32)CFG_ECC, (u32)CFG_ECC | CFG_LOCKSTEP})
    for (u32 t = 0; t < TARGET_COUNT; t++) {
      const u32 bits = target_bits((Target)t, cfg), core = t == (u32)Target::Ram ? 32 : t == (u32)Target::EccBits ? 7 : target_bits((Target)t, 0);
      for (u32 b = 0; b < bits; b++) {
        const u32 n = neighbour_bit((Target)t, b);
        CHECK(n < bits && n != b && n / core == b / core);
      }
    }
  auto m = boot(0);
  const u64 before = machine_hash(*m);
  flip(*m, Target::EccBits, 0);                                        // does not exist without ECC
  flip(*m, Target::Csrs, CSR_BITS);
  CHECK_EQ(machine_hash(*m), before);
}

// ---- Vehicle -----------------------------------------------------------------
TEST(trigonometry_is_accurate) {
  for (double a = -7; a < 7; a += 0.0137) {
    CHECK(std::fabs(sin_det(a) - std::sin(a)) < 1e-8);
    CHECK(std::fabs(cos_det(a) - std::cos(a)) < 1e-8);
  }
}
TEST(free_fall_matches_closed_form) {
  Plant p{};
  plant_init(p, 3);
  p.y = 500; p.vy = 0;
  for (int i = 0; i < 1000; i++) plant_step(p, 0, 0);
  CHECK(std::fabs(p.vy + GRAVITY * 10) < 1e-9);
  CHECK(std::fabs(p.y - (500 - 0.5 * GRAVITY * 100)) < 0.1);          // semi-implicit Euler, 10 ms
}

// ---- Flight software ---------------------------------------------------------
TEST(every_profile_lands_unharmed) {
  for (const u32 cfg : {0u, (u32)CFG_WDT, ISO, ISO | CFG_ECC, ISO | CFG_SHADOW, ISO | CFG_ECC | CFG_SHADOW, ISO | CFG_ECC | CFG_LOCKSTEP})
    for (u64 seed = 1; seed <= 40; seed++) {
      auto m = boot(cfg, seed);
      fly(*m);
      if (m->plant.flight != Flight::Landed) std::printf("    cfg %u seed %llu\n", cfg, (unsigned long long)seed);
      CHECK(m->plant.flight == Flight::Landed);
      CHECK_EQ(m->st.first_detect, 0ull);                             // no false alarms
      CHECK(m->st.boots == 1 && m->st.task_restarts == 0);
    }
}
TEST(protection_does_not_change_the_flight) {
  for (u64 seed = 50; seed < 60; seed++) {
    auto ref = boot(0, seed);
    fly(*ref);
    for (const u32 cfg : {ISO | CFG_SHADOW, ISO | CFG_ECC | CFG_SHADOW, ISO | CFG_ECC | CFG_LOCKSTEP}) {
      auto m = boot(cfg, seed);
      fly(*m);
      CHECK_EQ(m->act_hash, ref->act_hash);                           // bit-identical actuator commands
    }
  }
}

TEST(tasks_are_isolated_while_they_run) {
  // Sample the live PMP registers whenever a task runs and probe the memory map with them.
  auto m = boot(ISO);
  const FirmwareImage& fw = firmware_for(ISO);
  const auto owner = [&](u32 pc) -> int {
    const char* name = "";
    for (u32 i = 0; i < fw.symbol_count; i++) if (fw.symbols[i].addr <= pc && fw.symbols[i].addr < RAM_BASE) name = fw.symbols[i].name;
    return !std::strncmp(name, "nav_", 4) ? 0 : !std::strncmp(name, "gnc_", 4) ? 1 : !std::strncmp(name, "tlm_", 4) ? 2 : -1;
  };
  struct View { u32 lo, hi, read_page, write_page; } const view[3] = {
      {0x21000, 0x21800, SENS_Y, 0}, {0x21800, 0x22000, ACT_THROTTLE, ACT_THROTTLE}, {0x22000, 0x24000, 0, TLM_TX}};
  int samples[3] = {};
  machine_run(*m, fw.rom, 300000);
  for (int i = 0; i < 60000; i++) {
    NoHooks h;
    machine_cycle(*m, fw.rom, h);
    const Core& c = m->core[0];
    const int t = (c.exmem.flags & F_VALID) && c.csr.priv == PRIV_U ? owner(c.exmem.pc) : -1;
    if (t < 0 || samples[t]++ > 40) continue;
    for (u32 a = RAM_BASE; a < RAM_BASE + RAM_SIZE; a += 64) {
      const bool mine = (a >= view[t].lo && a < view[t].hi) || (a >= 0x20c00 && a < 0x21000);
      CHECK_EQ(pmp_allows(c.csr, a, 4, Access::Write), mine);
      CHECK(!pmp_allows(c.csr, a, 4, Access::Execute));
    }
    for (const u32 page : {(u32)MTIME, (u32)SENS_Y, (u32)ACT_THROTTLE, (u32)TLM_TX, (u32)WDT_KICK, (u32)SYS_CONFIG}) {
      CHECK_EQ(pmp_allows(c.csr, page, 4, Access::Read), page == view[t].read_page);
      CHECK_EQ(pmp_allows(c.csr, page, 4, Access::Write), page == view[t].write_page);
    }
    CHECK(pmp_allows(c.csr, ROM_BASE, 4, Access::Execute) && !pmp_allows(c.csr, ROM_BASE, 4, Access::Write));
  }
  CHECK(samples[0] > 0 && samples[1] > 0 && samples[2] > 0);
}

// ---- Failure simulation ------------------------------------------------------
static std::unique_ptr<Machine> strike(u32 cfg, double seconds, Target t, u32 bit, u32 bit2 = ~0u) {
  auto m = boot(cfg);
  machine_run(*m, firmware_for(cfg).rom, (u64)(seconds * CLOCK_HZ));
  inject(*m, t, bit);
  if (bit2 != ~0u) flip(*m, t, bit2);
  fly(*m);
  return m;
}
TEST(dead_timer_is_fatal_without_watchdog_and_survivable_with_it) {
  CHECK(strike(0, 15, Target::Devices, 60)->plant.flight == Flight::Crashed);
  auto m = strike(CFG_WDT, 15, Target::Devices, 60);
  CHECK(m->plant.flight == Flight::Landed);
  CHECK_EQ(m->st.wdt_resets, 1u);
}
TEST(wild_program_counter_is_contained) {
  CHECK(strike(0, 15.00012, Target::Pc, 28)->plant.flight == Flight::Crashed);
  auto m = strike(ISO, 15.00012, Target::Pc, 28);
  CHECK(m->plant.flight == Flight::Landed && m->st.traps >= 1);
}
TEST(ecc_hides_any_single_memory_fault) {
  auto ref = boot(ISO | CFG_ECC);
  fly(*ref);
  u64 rng = 11;
  for (int i = 0; i < 40; i++) {
    auto m = strike(ISO | CFG_ECC, 2 + 20 * rng_unit(rng), Target::Ram, (u32)(rng_unit(rng) * RAM_WORDS * 32));
    CHECK_EQ(m->act_hash, ref->act_hash);
    CHECK_EQ(m->tlm_hash, ref->tlm_hash);
  }
}
TEST(uncorrectable_memory_error_is_never_silent) {
  // Two bits in the first word of the NAV estimate.
  const u32 bit = (0x21000 - RAM_BASE) * 8;
  auto m = strike(ISO | CFG_ECC, 12, Target::Ram, bit + 20, bit + 21);
  CHECK(m->st.ecc_uncorrectable > 0);
  CHECK(m->plant.flight == Flight::Landed);
}
TEST(lockstep_catches_a_diverging_core_quickly) {
  for (const u32 core : {0u, 1u}) {
    auto m = strike(ISO | CFG_ECC | CFG_LOCKSTEP, 15.00012, Target::Pc, 5 + 30 * core);
    CHECK(m->st.lockstep_resets >= 1);
    CHECK(m->st.first_detect - (u64)(15.00012 * CLOCK_HZ) <= 1);        // wrong fetch address
    CHECK(m->plant.flight == Flight::Landed);
  }
  // One core performs a store the other one skips.
  const u32 cfg = ISO | CFG_ECC | CFG_LOCKSTEP;
  constexpr u32 EXMEM_VALID = (32 + 32 + 6) + (4 * 32 + 6) + 4 * 32;    // bit index inside the pipeline target
  for (const u32 core : {0u, 1u}) {
    auto m = boot(cfg);
    machine_run(*m, firmware_for(cfg).rom, 5000000);
    while (!((m->core[0].exmem.flags & F_VALID) && is_store(m->core[0].exmem.instr))) machine_run(*m, firmware_for(cfg).rom, m->cycle + 1);
    const u64 hit = m->cycle;
    flip(*m, Target::Pipeline, EXMEM_VALID + PIPE_BITS * core);
    CHECK((m->core[core].exmem.flags & F_VALID) == 0);
    machine_run(*m, firmware_for(cfg).rom, hit + 1);
    CHECK_EQ(m->st.lockstep_resets, 1u);
  }
}
TEST(shadow_registers_catch_a_corrupt_register) {
  // Hit each register bank bit while a task is running; nothing may go wrong silently.
  auto ref = boot(ISO | CFG_SHADOW);
  fly(*ref);
  u64 rng = 21;
  int caught = 0;
  for (int i = 0; i < 60; i++) {
    const double at = 5 + 0.02 * (double)(i * 10) + 0.0005 + 0.003 * rng_unit(rng);
    auto m = strike(ISO | CFG_SHADOW, at, Target::Regs, (u32)(rng_unit(rng) * 15 * 32));
    CHECK(m->plant.flight == Flight::Landed);
    caught += m->st.shadow_hits > 0;
    if (!m->st.first_detect) CHECK_EQ(m->act_hash, ref->act_hash);
  }
  std::printf("    %d of 60 strikes caught by the shadow bank, the rest were harmless\n", caught);
  CHECK(caught > 15);
}
