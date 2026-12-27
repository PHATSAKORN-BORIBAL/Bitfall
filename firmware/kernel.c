// A small preemptive fixed-priority kernel.
//
// * Tasks run in U-mode; the kernel runs in M-mode with interrupts disabled.
// * Time is absolute: the tick number is derived from the hardware timer, never
//   counted, so it is still right after a corrupted variable or a CPU reset.
// * With CFG_ISOLATE each task sees only its own RAM, the mailboxes and one
//   peripheral page, and a task that traps or overruns is restarted alone.
// * The watchdog is kicked by the kernel, and only when both flight-critical
//   tasks have completed a period since the last kick.
#include "app.h"

#define TICK_CYCLES 5000u  // 10 ms
#define TICK_PHASE 50u            // run just after the sensors latch
enum { NAV, GNC, TLM, IDLE, TASKS };
enum { WAITING, READY };
#define CRITICAL ((1u << NAV) | (1u << GNC))

typedef struct {
  u32 ctx[32];                    // [0] = pc, [n] = xn; layout known to start.S
  u32 state, overruns;
} tcb_t;

typedef struct {
  void (*entry)(void);
  u32 ram, ram_size, mmio, mmio_perm;
  u32 period, max_overruns;
} task_def_t;

extern void idle_main(void);
extern void panic(u32 why) __attribute__((noreturn));

#define PMP_R 1u
#define PMP_W 2u
#define PMP_X 4u
#define PMP_NAPOT 0x18u

static const task_def_t defs[TASKS] = {
    [NAV] = {nav_main, 0x21000, 0x800, SENSORS_BASE, PMP_R, 2, 0},
    [GNC] = {gnc_main, 0x21800, 0x800, ACTUATORS_BASE, PMP_R | PMP_W, 2, 0},
    [TLM] = {tlm_main, 0x22000, 0x2000, RADIO_BASE, PMP_W, 10, 1},
    [IDLE] = {idle_main, 0x21000, 0, SENSORS_BASE, 0, 0, 0},
};

static tcb_t tcb[TASKS];
static u32 current, alive;

#define csr_write(name, v) __asm__ volatile("csrw " name ", %0" : : "r"(v))
static inline u32 napot(u32 base, u32 size) { return (base >> 2) | ((size >> 3) - 1); }

static void task_reset(u32 t) {
  u32 *c = tcb[t].ctx;
  for (int i = 0; i < 32; i++) c[i] = 0;
  c[0] = (u32)defs[t].entry;
  c[2] = c[18] = defs[t].ram + defs[t].ram_size;   // sp and its shadow
  tcb[t].state = READY;
  tcb[t].overruns = ~0u;          // the first period is cut short by whatever started us
}

static void task_restart(u32 t, u32 why) {
  SYS_NOTE = (1u << 24) | (why & 0xffff) << 8 | t;
  task_reset(t);
}

// Reprogrammed on every switch, which also repairs a corrupted PMP register.
static void load_protection(u32 t) {
  if (SYS_CONFIG & CFG_ISOLATE) {
    const u32 ram_perm = defs[t].ram_size ? PMP_R | PMP_W | PMP_NAPOT : 0;
    csr_write("pmpaddr0", napot(ROM_BASE, ROM_SIZE));
    csr_write("pmpaddr1", napot(defs[t].ram, 0x800u > defs[t].ram_size ? 0x800u : defs[t].ram_size));
    csr_write("pmpaddr2", napot(0x20c00u, 0x400u));
    csr_write("pmpaddr3", napot(defs[t].mmio, 0x100u));
    csr_write("pmpcfg0", (PMP_R | PMP_X | PMP_NAPOT) | ram_perm << 8 | (PMP_R | PMP_W | PMP_NAPOT) << 16 |
                             (defs[t].mmio_perm | PMP_NAPOT) << 24);
  } else {
    csr_write("pmpaddr0", 0x3fffffffu);
    csr_write("pmpcfg0", PMP_R | PMP_W | PMP_X | PMP_NAPOT);
  }
}

static u32 *schedule(void) {
  u32 t = 0;
  while (t < IDLE && tcb[t].state != READY) t++;
  current = t;
  load_protection(t);
  return tcb[t].ctx;
}

static u32 arm_timer(void) {
  const u32 tick = MTIME / TICK_CYCLES;
  MTIMECMPH = ~0u;                                 // no spurious match between the two writes
  MTIMECMP = (tick + 1) * TICK_CYCLES + TICK_PHASE;
  MTIMECMPH = 0;
  return tick;
}

static void on_tick(void) {
  const u32 tick = arm_timer();
  if (tick % defs[GNC].period == 0 && (alive & CRITICAL) == CRITICAL) {
    WDT_KICK = WDT_MAGIC;
    alive = 0;
  }
  for (u32 t = 0; t < IDLE; t++) {
    if (tick % defs[t].period) continue;
    if (tcb[t].state == READY && ++tcb[t].overruns > defs[t].max_overruns && (SYS_CONFIG & CFG_ISOLATE)) {
      task_restart(t, 0x100);                      // still busy with its previous period
    }
    tcb[t].state = READY;
  }
}

u32 *ktrap(u32 cause, u32 tval) {
  (void)tval;
  const u32 t = current;
  if (cause == 0x80000007u) {
    on_tick();
  } else if (cause == 8) {                         // ecall from a task: wait for next period
    tcb[t].ctx[0] += 4;
    tcb[t].state = WAITING;
    tcb[t].overruns = 0;
    alive |= 1u << t;
  } else if (SYS_CONFIG & CFG_ISOLATE) {
    task_restart(t, cause);
  } else {
    panic(cause);
  }
  return schedule();
}

u32 *kmain(void) {
  // Tasks start at their first periodic release, not whenever booting happens to
  // finish, so the flight does not depend on how fast this build of the code is.
  for (u32 t = 0; t < TASKS; t++) {
    task_reset(t);
    if (t != IDLE) tcb[t].state = WAITING;
  }
  arm_timer();
  csr_write("mie", 1u << 7);
  csr_write("mstatus", 1u << 7);                   // mret -> U-mode with interrupts on
  return schedule();
}
