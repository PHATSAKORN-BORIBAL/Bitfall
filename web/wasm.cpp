// Browser binding. Compiled freestanding to wasm32: no libc, no allocator, no
// imports. The simulator core is the same header set the native tools use.
#include "disasm.h"
#include "firmware_images.h"
#include "inject.h"

using namespace bf;

#define EXPORT extern "C" __attribute__((visibility("default")))

// The compiler may lower struct copies to these.
extern "C" void* memset(void* d, int v, size_t n) { u8* p = (u8*)d; while (n--) *p++ = (u8)v; return d; }
extern "C" void* memcpy(void* d, const void* s, size_t n) { u8* a = (u8*)d; const u8* b = (const u8*)s; while (n--) *a++ = *b++; return d; }

namespace {
constexpr u32 MACHINES = 3;          // left, right, fault-free ghost
constexpr u32 SNAPSHOTS = 400;       // rewind buffer
Machine machines[MACHINES];
Machine history[SNAPSHOTS][MACHINES];
char text[96];

const u32* rom_of(const Machine& m) { return firmware_for(m.cfg).rom; }
u32 emit(const char* s) {
  u32 n = 0;
  while (s[n] && n < sizeof text - 1) { text[n] = s[n]; n++; }
  text[n] = 0;
  return n;
}
}  // namespace

EXPORT void init(u32 i, u32 cfg, u32 seed) { machine_init(machines[i], cfg, seed); }
EXPORT void run_until(u32 i, double cycle) { machine_run(machines[i], rom_of(machines[i]), (u64)cycle); }
EXPORT void step(u32 i) { if (!machines[i].done) { NoHooks h; machine_cycle(machines[i], rom_of(machines[i]), h); } }
EXPORT void strike(u32 i, u32 target, u32 bit) { inject(machines[i], (Target)target, bit); }
EXPORT u32 bits_in(u32 target, u32 cfg) { return target_bits((Target)target, cfg); }

EXPORT void save(u32 slot) { memcpy(history[slot], machines, sizeof machines); }
EXPORT void load(u32 slot) { memcpy(machines, history[slot], sizeof machines); }
EXPORT u32 snapshot_slots() { return SNAPSHOTS; }

EXPORT double cycle(u32 i) { return (double)machines[i].cycle; }
EXPORT double active_cycles(u32 i) { return (double)machines[i].st.active_cycles; }
EXPORT u32 done(u32 i) { return machines[i].done; }
EXPORT u32 flight(u32 i) { return (u32)machines[i].plant.flight; }
EXPORT u32 hash_lo(u32 i) { return (u32)machine_hash(machines[i]); }
EXPORT u32 hash_hi(u32 i) { return (u32)(machine_hash(machines[i]) >> 32); }

// x, y, vx, vy, tilt, spin, fuel, throttle, torque
EXPORT double plant(u32 i, u32 k) { return k < 9 ? ((const double*)&machines[i].plant)[k] : 0; }

EXPORT const u32* ram(u32 i) { return machines[i].ram; }
EXPORT const u32* regs(u32 i) { return machines[i].core[0].regs; }

// what: 0 pc, 1 instruction word, 2 valid
EXPORT u32 stage(u32 i, u32 s, u32 what) {
  const Core& c = machines[i].core[0];
  const u32 v[5][3] = {{c.pc, 0, 1},
                       {c.ifid.pc, c.ifid.instr, c.ifid.flags & 1},
                       {c.idex.pc, c.idex.instr, c.idex.flags & 1},
                       {c.exmem.pc, c.exmem.instr, c.exmem.flags & 1},
                       {c.memwb.pc, c.memwb.instr, c.memwb.flags & 1}};
  return s < 5 && what < 3 ? v[s][what] : 0;
}
EXPORT u32 sleeping(u32 i) { return machines[i].core[0].sleeping; }

// what: 0 instructions, 1 ecc fixes, 2 traps, 3 shadow hits, 4 restarts, 5 boots, 6 resets by lockstep, 7 panics
EXPORT double stat(u32 i, u32 what) {
  const Stats& s = machines[i].st;
  switch (what) {
    case 0: return (double)s.instret;
    case 1: return s.ecc_corrected;
    case 2: return s.traps;
    case 3: return s.shadow_hits;
    case 4: return s.task_restarts;
    case 5: return s.boots;
    case 6: return s.lockstep_resets;
    case 7: return s.panics;
    default: return 0;
  }
}
// 1 once anything on board has noticed a fault.
EXPORT u32 alarm_raised(u32 i) { return machines[i].st.first_detect != 0; }
EXPORT u32 event_count(u32 i) { return machines[i].st.ev_count; }
// what: 0 kind, 1 pc, 2 info, 3 info2
EXPORT u32 event(u32 i, u32 n, u32 what) {
  const Event& e = machines[i].st.ev[n % EVENT_RING];
  return what == 0 ? (u32)e.kind : what == 1 ? e.pc : what == 2 ? e.info : e.info2;
}
EXPORT double event_cycle(u32 i, u32 n) { return (double)machines[i].st.ev[n % EVENT_RING].cycle; }

EXPORT const char* text_ptr() { return text; }
EXPORT u32 disassemble_at(u32 word, u32 pc) {
  char t[64];
  disassemble(word, pc, t);
  return emit(t);
}
// Name of the firmware function or variable containing `addr`.
EXPORT u32 symbol(u32 cfg, u32 addr) {
  const FirmwareImage& fw = firmware_for(cfg);
  const bool rom = addr >= ROM_BASE && addr < ROM_BASE + ROM_SIZE;
  const Symbol* best = nullptr;
  for (u32 i = 0; i < fw.symbol_count; i++) {
    const Symbol& s = fw.symbols[i];
    if ((s.addr < ROM_BASE + ROM_SIZE) == rom && s.addr <= addr) best = &s;
  }
  if (!best || (!rom && best->size && addr >= best->addr + best->size)) {
    if (rom) return emit("?");
    if (addr >= 0x20800 && addr < 0x20c00) return emit("kernel stack");
    if (addr >= 0x21000 && addr < 0x21800) return emit("navigation stack");
    if (addr >= 0x21800 && addr < 0x22000) return emit("guidance stack");
    if (addr >= 0x23800) return emit("telemetry stack");
    return emit("unused");
  }
  return emit(best->name);
}
