// Services and shared data available to the unprivileged flight tasks.
#pragma once
#include "soc.h"

// Q16.16 fixed point
#define Q(x) ((i32)((x) * 65536.0))
static inline i32 qmul(i32 a, i32 b) { return (i32)(((i64)a * b) >> 16); }
static inline i32 mini(i32 a, i32 b) { return a < b ? a : b; }
static inline i32 clampi(i32 v, i32 lo, i32 hi) { return v < lo ? lo : v > hi ? hi : v; }

// Blocks until the next periodic release of the calling task.
static inline void wait_period(void) {
  register u32 t0 __asm__("t0") = 1;
  __asm__ volatile("ecall" : : "r"(t0) : "memory");
}

// NAV -> {GNC, TLM} state estimate. Single writer; readers retry on a torn copy.
typedef struct {
  volatile u32 seq;               // odd while NAV is writing
  volatile i32 v[S_COUNT];
} nav_box_t;
// GNC -> TLM last commands
typedef struct { volatile i32 throttle, torque; } cmd_box_t;

extern nav_box_t nav_box;
extern cmd_box_t cmd_box;

static inline int nav_read(i32 out[S_COUNT]) {
  for (int tries = 0; tries < 4; tries++) {
    const u32 s = nav_box.seq;
    for (int i = 0; i < S_COUNT; i++) out[i] = nav_box.v[i];
    if (!(s & 1) && s == nav_box.seq) return s != 0;
  }
  return 0;
}

// Each task does one period of work in a function of its own. Without this the
// compiler hoists constants and addresses out of the endless loop and spills
// them to the stack once, where a single flipped bit then stays fatal for the
// rest of the flight (see DEVELOPMENT_LOG.md, "Immortal spills").
#define STEP static __attribute__((noinline)) void

void nav_main(void);
void gnc_main(void);
void tlm_main(void);
