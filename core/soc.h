// System-on-chip: bus, ECC memory, timer, watchdog, lockstep comparator, and the
// event-driven run loop that couples the CPU to the vehicle.
#pragma once
#include "cpu.h"
#include "plant.h"

namespace bf {

inline void note(Machine& m, Ev kind, u32 pc, u32 info = 0, u32 info2 = 0) {
  const Event e{m.cycle, kind, pc, info, info2};
  if (kind == Ev::Inject || kind == Ev::EccCorrected) m.st.minor[m.st.minor_count++ % MINOR_RING] = e;
  else m.st.ev[m.st.ev_count++ % EVENT_RING] = e;
}
inline void detected(Machine& m) {
  if (!m.st.first_detect) m.st.first_detect = m.cycle ? m.cycle : 1;
}
// Two independent streams: how radio words interleave with actuator updates is a
// timing detail, not an output, and differs between firmware builds.
inline void hash_mix(u64& h, u32 v) {
  h = (h ^ v) * 0x100000001b3ull;
  h ^= h >> 29;
}

inline void refresh_next_event(Machine& m) {
  u64 n = m.next_phys;
  if ((m.cfg & CFG_WDT) && m.wdt_deadline < n) n = m.wdt_deadline;
  if ((m.cfg & CFG_ECC) && m.next_scrub < n) n = m.next_scrub;
  m.next_event = n;
}

// Default observer; the host tools derive from it to trace retirement and RAM use.
struct NoHooks {
  static constexpr bool enabled = false;
  void retire(const Machine&, const MemWb&) {}
  void trap(const Machine&, u32, u32, u32) {}
  void reg_read(const Machine&, u32 /*reg*/) {}
  void ram(const Machine&, u32 /*word*/, u32 /*byte mask*/, bool /*write*/) {}
};

// ---- Memory ----------------------------------------------------------------
// Returns false on an uncorrectable error.
inline bool ram_scrub_word(Machine& m, u32 w, u32 pc) {
  switch (ecc_check(m.ram[w], m.ecc[w])) {
    case EccStatus::Clean: return true;
    case EccStatus::Corrected:
      m.st.ecc_corrected++;
      detected(m);
      note(m, Ev::EccCorrected, pc, RAM_BASE + w * 4);
      return true;
    default:
      m.st.ecc_uncorrectable++;
      detected(m);
      note(m, Ev::EccUncorrectable, pc, RAM_BASE + w * 4);
      return false;
  }
}

template <class Hooks>
inline BusResp ram_access(Machine& m, const BusReq& q, Hooks& h) {
  const u32 w = (q.addr - RAM_BASE) >> 2, sh = (q.addr & 3) * 8;
  const u32 lanes = ((1u << (1u << q.size_log2)) - 1) << (q.addr & 3);
  const bool ecc = m.cfg & CFG_ECC;
  if (q.kind == 1) {
    h.ram(m, w, lanes, false);
    if (ecc && !ram_scrub_word(m, w, q.pc)) return {0, true};
    return {m.ram[w] >> sh, false};
  }
  h.ram(m, w, lanes, true);
  if (q.size_log2 == 2) {
    m.ram[w] = q.wdata;
  } else {
    if (ecc && !ram_scrub_word(m, w, q.pc)) return {0, true};   // read-modify-write
    const u32 mask = (q.size_log2 ? 0xffffu : 0xffu) << sh;
    m.ram[w] = (m.ram[w] & ~mask) | ((q.wdata << sh) & mask);
  }
  if (ecc) m.ecc[w] = ecc_encode(m.ram[w]);
  return {0, false};
}

// ---- Peripherals -----------------------------------------------------------
inline BusResp mmio_read(Machine& m, u32 a) {
  switch (a) {
    case MTIME: return {(u32)m.cycle, false};
    case MTIMEH: return {(u32)(m.cycle >> 32), false};
    case MTIMECMP: return {(u32)m.mtimecmp, false};
    case MTIMECMPH: return {(u32)(m.mtimecmp >> 32), false};
    case ACT_THROTTLE: return {m.act_throttle, false};
    case ACT_TORQUE: return {m.act_torque, false};
    case SYS_CONFIG: return {m.cfg, false};
    case SYS_RESET_CAUSE: return {m.reset_cause, false};
    default:
      if (a >= SENS_Y && a <= SENS_FUEL) return {(u32)m.plant.sensor[(a - SENS_Y) / 4], false};
      return {0, true};
  }
}
inline BusResp mmio_write(Machine& m, u32 a, u32 v, u32 pc) {
  switch (a) {
    case MTIMECMP: m.mtimecmp = (m.mtimecmp & ~0xffffffffull) | v; break;
    case MTIMECMPH: m.mtimecmp = (m.mtimecmp & 0xffffffffull) | ((u64)v << 32); break;
    case ACT_THROTTLE: m.act_throttle = v; break;
    case ACT_TORQUE: m.act_torque = v; break;
    case TLM_TX: hash_mix(m.tlm_hash, v); break;
    case WDT_KICK:
      if (v == WDT_MAGIC) { m.wdt_deadline = m.cycle + WDT_TIMEOUT; refresh_next_event(m); }
      break;
    case SYS_NOTE:
      // The kernel reports what it did; purely informational.
      if ((v >> 24) == 1) { m.st.task_restarts++; note(m, Ev::TaskRestart, pc, v & 0xff, (v >> 8) & 0xffff); }
      if ((v >> 24) == 2) { m.st.panics++; note(m, Ev::KernelPanic, pc, v & 0xff); }
      break;
    default: return {0, true};
  }
  return {0, false};
}

template <class Hooks>
inline BusResp bus_access(Machine& m, const BusReq& q, Hooks& h) {
  if (q.addr - RAM_BASE < RAM_SIZE) return ram_access(m, q, h);
  if (q.addr >= MMIO_BASE && q.addr < MMIO_END) {
    if (q.size_log2 != 2) return {0, true};
    return q.kind == 1 ? mmio_read(m, q.addr) : mmio_write(m, q.addr, q.wdata, q.pc);
  }
  return {0, true};
}

inline BusResp rom_read(const u32* rom, u32 addr) {
  return {rom[(addr - ROM_BASE) >> 2] >> ((addr & 3) * 8), false};
}

// ---- Core environments -----------------------------------------------------
struct Transaction { BusReq req; BusResp resp; u32 fetch_pc; };

template <class Hooks>
struct MainPort {
  Machine& m;
  const u32* rom;
  Hooks& h;
  Transaction t;

  MainPort(Machine& machine, const u32* flash, Hooks& hooks) : m(machine), rom(flash), h(hooks) {
    t.req.kind = 0;          // everything else is written before it is read
    t.fetch_pc = 0;
  }

  u32 fetch(u32 pc, bool& fault) {
    t.fetch_pc = pc;
    if (pc - ROM_BASE >= ROM_SIZE || (pc & 3)) { fault = true; return INSTR_NOP; }
    return rom[(pc - ROM_BASE) >> 2];
  }
  BusResp bus(const BusReq& q) {
    t.req = q;
    if (q.addr - ROM_BASE < ROM_SIZE && q.kind == 1) t.resp = rom_read(rom, q.addr);
    else t.resp = bus_access(m, q, h);
    return t.resp;
  }
  u32 load_latency(u32 addr) const { return (m.cfg & CFG_ECC) && addr - RAM_BASE < RAM_SIZE ? 1 : 0; }
  bool timer_pending() const { return m.cycle >= m.mtimecmp; }
  u64 cycle() const { return m.cycle; }
  void on_retire(const MemWb& w) { m.st.instret++; h.retire(m, w); }
  void on_reg_read(u32 r) { h.reg_read(m, r); }
  void on_trap(u32 cause, u32 epc, u32 tval) {
    if (!(cause & IRQ_BIT) && cause != EXC_ECALL_U) {
      m.st.traps++;
      detected(m);
      if (cause == EXC_BREAKPOINT) { m.st.shadow_hits++; note(m, Ev::ShadowMismatch, epc); }
      else note(m, Ev::Trap, epc, cause, tval);
    }
    h.trap(m, cause, epc, tval);
  }
};

// The checker core never drives the bus. It sees the main core's responses and
// raises `mismatch` when the two would have done different things.
struct CheckerPort {
  const Machine& m;
  const u32* rom;
  const Transaction& main;
  bool mismatch = false, used = false;
  u32 fetch_pc = 0;

  u32 fetch(u32 pc, bool& fault) {
    fetch_pc = pc;
    if (pc - ROM_BASE >= ROM_SIZE || (pc & 3)) { fault = true; return INSTR_NOP; }
    return rom[(pc - ROM_BASE) >> 2];
  }
  BusResp bus(const BusReq& q) {
    used = true;
    const BusReq& a = main.req;
    if (a.kind != q.kind || a.addr != q.addr || a.size_log2 != q.size_log2 || a.wdata != q.wdata) mismatch = true;
    return main.resp;
  }
  u32 load_latency(u32 addr) const { return (m.cfg & CFG_ECC) && addr - RAM_BASE < RAM_SIZE ? 1 : 0; }
  bool timer_pending() const { return m.cycle >= m.mtimecmp; }
  u64 cycle() const { return m.cycle; }
  void on_retire(const MemWb&) {}
  void on_reg_read(u32) {}
  void on_trap(u32, u32, u32) {}
};

// ---- Reset and initialisation ----------------------------------------------
enum ResetCause : u32 { RESET_POWER = 0, RESET_WATCHDOG = 1, RESET_LOCKSTEP = 2 };

inline void cpu_reset(Machine& m, u32 cause) {
  core_reset(m.core[0]);
  if (m.cfg & CFG_LOCKSTEP) m.core[1] = m.core[0];   // both cores restart in the same state
  m.mtimecmp = ~0ull;
  m.wdt_deadline = m.cycle + WDT_TIMEOUT;
  m.reset_cause = cause;
  m.st.boots++;
  note(m, Ev::Boot, ROM_BASE, cause);
  refresh_next_event(m);
}

inline void machine_init(Machine& m, u32 cfg, u64 seed) {
  __builtin_memset(&m, 0, sizeof m);
  m.cfg = cfg & CFG_ALL;
  m.next_phys = PHYS_PERIOD;
  m.next_scrub = SCRUB_PERIOD;
  m.act_hash = m.tlm_hash = 0xcbf29ce484222325ull;
  plant_init(m.plant, seed);
  cpu_reset(m, RESET_POWER);
}

// ---- Time ------------------------------------------------------------------
inline void service_events(Machine& m) {
  if (m.cycle >= m.next_phys) {
    hash_mix(m.act_hash, m.act_throttle);
    hash_mix(m.act_hash, m.act_torque);
    plant_step(m.plant, m.act_throttle, m.act_torque);
    m.next_phys += PHYS_PERIOD;
    if (m.plant.flight != Flight::Flying) {
      m.done = 1;
      note(m, Ev::Touchdown, 0, (u32)m.plant.flight);
    }
  }
  if ((m.cfg & CFG_ECC) && m.cycle >= m.next_scrub) {
    // An uncorrectable word is only counted once per pass; the CPU traps if it reads it.
    ram_scrub_word(m, m.scrub_ptr, 0);
    m.scrub_ptr = (m.scrub_ptr + 1) % RAM_WORDS;
    m.next_scrub += SCRUB_PERIOD;
  }
  if ((m.cfg & CFG_WDT) && m.cycle >= m.wdt_deadline) {
    m.st.wdt_resets++;
    detected(m);
    note(m, Ev::WatchdogReset, m.core[0].pc);
    cpu_reset(m, RESET_WATCHDOG);
  }
  refresh_next_event(m);
}

template <class Hooks>
inline void machine_cycle(Machine& m, const u32* rom, Hooks& h) {
  if (m.cycle >= m.next_event) {
    service_events(m);
    if (m.done) return;
  }
  MainPort<Hooks> a(m, rom, h);
  core_cycle(m.core[0], a);
  if (m.cfg & CFG_LOCKSTEP) {
    CheckerPort b{m, rom, a.t};
    core_cycle(m.core[1], b);
    if (b.mismatch || b.used != (a.t.req.kind != 0) || b.fetch_pc != a.t.fetch_pc) {
      m.st.lockstep_resets++;
      detected(m);
      note(m, Ev::LockstepReset, m.core[0].pc);
      cpu_reset(m, RESET_LOCKSTEP);
    }
  }
  m.st.active_cycles++;
  m.cycle++;
}

// Advances to exactly `until` (or mission end). While the CPU sleeps in WFI its
// state is static, so time jumps straight to the next thing that can happen.
template <class Hooks>
inline void machine_run(Machine& m, const u32* rom, u64 until, Hooks& h, bool fast_forward = true) {
  while (m.cycle < until && !m.done) {
    if (fast_forward && m.core[0].sleeping && (!(m.cfg & CFG_LOCKSTEP) || m.core[1].sleeping)) {
      u64 next = m.next_event < m.mtimecmp ? m.next_event : m.mtimecmp;
      if (next > until) next = until;
      if (next > m.cycle) { m.cycle = next; continue; }
    }
    machine_cycle(m, rom, h);
  }
}

inline void machine_run(Machine& m, const u32* rom, u64 until, bool fast_forward = true) {
  NoHooks h;
  machine_run(m, rom, until, h, fast_forward);
}

inline u64 machine_hash(const Machine& m) {
  const u8* p = (const u8*)&m;
  u64 h = 0xcbf29ce484222325ull;
  for (size_t i = 0; i < COMPARE_BYTES; i++) h = (h ^ p[i]) * 0x100000001b3ull;
  return h;
}

}  // namespace bf
