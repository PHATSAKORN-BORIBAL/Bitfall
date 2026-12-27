// GNC, 50 Hz. Guidance follows a braking curve towards the pad; attitude is a
// PD loop on the tilt needed to produce the wanted horizontal acceleration.
#include "app.h"

cmd_box_t cmd_box __attribute__((section(".mailbox")));

static i32 torque_state;      // slew-limited torque command

// Square root of a non-negative Q16.16 value.
static i32 qsqrt(i32 v) {
  u32 rem = 0, root = 0, x = (u32)(v < 0 ? 0 : v);
  for (int i = 0; i < 24; i++) {                  // 16 integer pairs + 8 fractional pairs
    root <<= 1;
    rem = (rem << 2) | (x >> 30);
    x <<= 2;
    if (root < rem) { rem -= root | 1; root += 2; }
  }
  return (i32)(root >> 1);
}

static i32 vertical_target(i32 y) {
  // v^2 = 2 a h with 1.1 m/s^2 of braking margin, then a gentle final descent.
  const i32 h = y > Q(3.0) ? y - Q(3.0) : 0;
  return -clampi(qsqrt(qmul(h, Q(2.2))) + Q(0.9), Q(0.9), Q(12.0));
}

static i32 horizontal_target(i32 x) {
  // Brake at 0.6 m/s^2 towards x = 0, blending into a linear law near the pad.
  const i32 d = x < 0 ? -x : x;
  const i32 v = mini(mini(qsqrt(qmul(d, Q(1.2))), qmul(d, Q(0.35))), Q(10.0));
  return x < 0 ? v : -v;
}

STEP gnc_step(void) {
  i32 s[S_COUNT];
  if (!nav_read(s)) return;
  const i32 ax = clampi(horizontal_target(s[S_X]) - s[S_VX], Q(-1.6), Q(1.6));
  const i32 ay = clampi(Q(1.62) + qmul(vertical_target(s[S_Y]) - s[S_VY], Q(1.3)), Q(1.3), Q(4.6));
  i32 th = clampi((ax * 64) / (ay >> 10), Q(-0.55), Q(0.55));       // ax/ay, tan ~ angle
  if (s[S_Y] < Q(4.0)) th = clampi(th, Q(-0.08), Q(0.08));          // land upright

  const i32 want = clampi(qmul(th - s[S_TH], Q(4.5)) - qmul(s[S_OM], Q(4.0)), Q(-1.0), Q(1.0));
  // Clamping the state itself lets it heal within one period from any value.
  torque_state = clampi(torque_state, Q(-1.0), Q(1.0));
  torque_state += clampi(want - torque_state, Q(-0.5), Q(0.5));

  // throttle = (mass / thrust_max) * ay / cos(theta)
  const i32 mass = Q(900.0) + s[S_FUEL];
  const i32 mass_per_thrust = (i32)(((i64)mass * 825955) >> 32);    // 2^32 / 5200 N
  const i32 sec = Q(1.0) + (qmul(s[S_TH], s[S_TH]) >> 1);
  const i32 throttle = clampi(qmul(qmul(ay, mass_per_thrust), sec), 0, Q(1.0));

  ACT_THROTTLE = (u32)throttle;
  ACT_TORQUE = (u32)torque_state;
  cmd_box.throttle = throttle;
  cmd_box.torque = torque_state;
}

void gnc_main(void) {
  for (;;) {
    gnc_step();
    wait_period();
  }
}
