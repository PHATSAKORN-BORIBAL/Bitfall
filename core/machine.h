// Complete state of the simulated flight computer and the vehicle it controls.
//
// Everything lives in one trivially copyable struct with no pointers, so that
//   * a snapshot is a memcpy,
//   * "has this faulty run converged back to the golden run?" is a memcmp,
//   * the native and WebAssembly builds can be proven identical by hashing it.
#pragma once
#include <stddef.h>
#include "ecc.h"
#include "isa.h"

namespace bf {

// ---- Memory map ------------------------------------------------------------
constexpr u32 ROM_BASE = 0x00010000, ROM_SIZE = 0x8000;   // 32 KiB flash, execute + read
constexpr u32 RAM_BASE = 0x00020000, RAM_SIZE = 0x4000;   // 16 KiB SRAM, never executable
constexpr u32 ROM_WORDS = ROM_SIZE / 4, RAM_WORDS = RAM_SIZE / 4;

enum Mmio : u32 {
  MMIO_BASE = 0x40000000, MMIO_END = 0x40000600,
  // Timer
  MTIME = 0x40000000, MTIMEH = 0x40000004, MTIMECMP = 0x40000008, MTIMECMPH = 0x4000000c,
  // Sensors, Q16.16, latched together once per physics step
  SENS_Y = 0x40000100, SENS_VY = 0x40000104, SENS_X = 0x40000108, SENS_VX = 0x4000010c,
  SENS_TH = 0x40000110, SENS_OM = 0x40000114, SENS_FUEL = 0x40000118,
  // Actuators, Q16.16, latched into the plant at each physics step
  ACT_THROTTLE = 0x40000200, ACT_TORQUE = 0x40000204,
  // Telemetry radio
  TLM_TX = 0x40000300,
  // Watchdog
  WDT_KICK = 0x40000400,
  // System
  SYS_CONFIG = 0x40000500, SYS_RESET_CAUSE = 0x40000504, SYS_NOTE = 0x40000508,
};
constexpr u32 WDT_MAGIC = 0x5afe5afe;

// ---- Timing ----------------------------------------------------------------
constexpr u32 CLOCK_HZ = 500000;
constexpr u32 PHYS_HZ = 100;
constexpr u32 PHYS_PERIOD = CLOCK_HZ / PHYS_HZ;
constexpr u32 WDT_TIMEOUT = CLOCK_HZ / 1000 * 70;      // 70 ms = 3.5 control periods
constexpr u32 SCRUB_PERIOD = 128;                      // one word per 128 cycles: full pass ~1 s
constexpr u32 MISSION_TIMEOUT_S = 90;
constexpr u32 DIV_STALL = 32, MUL_STALL = 1;

// ---- Protection mechanisms -------------------------------------------------
enum ConfigFlag : u32 {
  CFG_ECC = 1,        // hardware: SEC-DED on SRAM plus background scrubber
  CFG_WDT = 2,        // hardware: watchdog reset
  CFG_ISOLATE = 4,    // kernel: PMP-confined user tasks, restart a task that traps
  CFG_LOCKSTEP = 8,   // hardware: second core checks every bus transaction
  CFG_SHADOW = 16,    // compiler: shadow-register duplication (selects the hardened ROM)
  CFG_ALL = 31,
};

// ---- CPU state -------------------------------------------------------------
// Pipeline latch flags: bit 0 = valid, bits 1..5 = exception cause + 1.
constexpr u32 F_VALID = 1;
constexpr u32 exc_flag(u32 cause) { return (cause + 1) << 1; }
constexpr u32 exc_of(u32 flags) { return (flags >> 1) & 31; }

struct IfId { u32 pc, instr, flags; };
struct IdEx { u32 pc, instr, a, b, flags; };
struct ExMem { u32 pc, instr, res, sdata, flags; };
struct MemWb { u32 pc, instr, val, flags; };

constexpr int PMP_N = 8;
struct Csrs {
  u32 mstatus, mie, mtvec, mscratch, mepc, mcause, mtval, priv;
  u32 pmpcfg[2], pmpaddr[PMP_N];
};

struct Core {
  u32 pc;
  u32 regs[32];
  IfId ifid;
  IdEx idex;
  ExMem exmem;
  MemWb memwb;
  Csrs csr;
  u32 ex_wait;    // remaining stall cycles of a multi-cycle mul/div
  u32 mem_wait;   // elapsed stall cycles of the access in MEM
  u32 sleeping;   // WFI parked in MEM and the pipeline is static
};

// ---- Vehicle ---------------------------------------------------------------
enum class Flight : u32 { Flying, Landed, Crashed, Timeout };

struct Plant {
  double x, y, vx, vy, th, om, fuel;   // metres, m/s, radians, rad/s, kilograms
  double throttle, torque;             // actuator values used during the last step
  u64 rng;
  i32 sensor[8];
  u32 steps;
  Flight flight;
};

// ---- Observations that must not influence behaviour ------------------------
enum class Ev : u32 {
  None, Inject, EccCorrected, EccUncorrectable, Trap, ShadowMismatch, WatchdogReset,
  LockstepReset, TaskRestart, KernelPanic, Boot, Touchdown,
};
struct Event { u64 cycle; Ev kind; u32 pc, info, info2; };
constexpr u32 EVENT_RING = 64, MINOR_RING = 32;

struct Stats {
  u64 instret, active_cycles;
  u32 ecc_corrected, ecc_uncorrectable, traps, shadow_hits, wdt_resets, lockstep_resets;
  u32 task_restarts, panics, boots, pad;
  u64 first_detect;                 // cycle of the first detection, 0 if none
  u64 max_task_cycles;
  // Injections and ECC repairs come by the hundred in a storm. They get their own
  // ring so that they can never push an alarm out of the log.
  u32 ev_count, minor_count;
  Event ev[EVENT_RING], minor[MINOR_RING];
};

struct Machine {
  // --- compared / hashed region ---
  u32 cfg, done;
  u64 cycle;
  Core core[2];                     // core[1] is only clocked under CFG_LOCKSTEP
  u32 ram[RAM_WORDS];
  u8 ecc[RAM_WORDS];
  u64 mtimecmp, wdt_deadline, next_phys, next_scrub, next_event;
  u32 scrub_ptr, reset_cause;
  u32 act_throttle, act_torque;     // actuator latches, survive a CPU reset
  Plant plant;
  u64 act_hash, tlm_hash;           // running hashes of actuator commands and telemetry
  // --- observation only ---
  Stats st;
};
constexpr size_t COMPARE_BYTES = offsetof(Machine, st);

}  // namespace bf
