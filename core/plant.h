// Planar lunar-lander dynamics.
//
// Uses only + - * / so results are bit-identical on every IEEE-754 target
// (the build disables fused multiply-add contraction).
#pragma once
#include "machine.h"

namespace bf {

constexpr double PI = 3.14159265358979323846;
constexpr double GRAVITY = 1.62;           // m/s^2, Moon
constexpr double DRY_MASS = 900.0;         // kg
constexpr double FUEL_START = 220.0;       // kg
constexpr double THRUST_MAX = 5200.0;      // N
constexpr double BURN_RATE = 5.0;          // kg/s at full throttle
constexpr double ANG_ACC_MAX = 0.9;        // rad/s^2 at full torque
constexpr double PAD_HALF_WIDTH = 12.0;    // m
constexpr double SAFE_VY = 2.5, SAFE_VX = 1.5, SAFE_TH = 0.18;
constexpr double DT = 1.0 / PHYS_HZ;

inline double wrap_angle(double a) {
  while (a > PI) a -= 2 * PI;
  while (a < -PI) a += 2 * PI;
  return a;
}
// Taylor series on [-pi/2, pi/2] after folding; error below 1e-9, which is far
// under sensor noise and, more importantly, the same everywhere.
inline double sin_det(double a) {
  a = wrap_angle(a);
  if (a > PI / 2) a = PI - a;
  if (a < -PI / 2) a = -PI - a;
  const double z = a * a;
  return a * (1 + z * (-1.0 / 6 + z * (1.0 / 120 + z * (-1.0 / 5040 + z * (1.0 / 362880 +
         z * (-1.0 / 39916800 + z * (1.0 / 6227020800.0)))))));
}
inline double cos_det(double a) { return sin_det(a + PI / 2); }

inline u64 rng_next(u64& s) {              // SplitMix64
  u64 z = (s += 0x9e3779b97f4a7c15ull);
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
  return z ^ (z >> 31);
}
inline double rng_unit(u64& s) { return (double)(rng_next(s) >> 11) * (1.0 / 9007199254740992.0); }
inline double rng_noise(u64& s) { return rng_unit(s) + rng_unit(s) - 1.0; }  // triangular on (-1, 1)

inline i32 to_q16(double v) {
  v *= 65536.0;
  if (v > 2147483000.0) v = 2147483000.0;
  if (v < -2147483000.0) v = -2147483000.0;
  return (i32)v;
}

inline void plant_sense(Plant& p) {
  p.sensor[0] = to_q16(p.y + 0.15 * rng_noise(p.rng));
  p.sensor[1] = to_q16(p.vy + 0.08 * rng_noise(p.rng));
  p.sensor[2] = to_q16(p.x + 0.20 * rng_noise(p.rng));
  p.sensor[3] = to_q16(p.vx + 0.08 * rng_noise(p.rng));
  p.sensor[4] = to_q16(p.th + 0.004 * rng_noise(p.rng));
  p.sensor[5] = to_q16(p.om + 0.004 * rng_noise(p.rng));
  p.sensor[6] = to_q16(p.fuel);
}

inline void plant_init(Plant& p, u64 seed) {
  p.rng = seed * 0x2545f4914f6cdd1dull + 1;
  p.x = -150.0 + 60.0 * rng_unit(p.rng);
  p.y = 230.0 + 40.0 * rng_unit(p.rng);
  p.vx = 8.0 + 5.0 * rng_unit(p.rng);
  p.vy = -(8.0 + 6.0 * rng_unit(p.rng));
  p.th = 0.25 * rng_noise(p.rng);
  p.om = 0.05 * rng_noise(p.rng);
  p.fuel = FUEL_START;
  p.flight = Flight::Flying;
  plant_sense(p);
}

inline double clamp(double v, double lo, double hi) { return v < lo ? lo : v > hi ? hi : v; }

// Positive theta tilts the nose towards +x.
inline void plant_step(Plant& p, u32 throttle_q16, u32 torque_q16) {
  p.throttle = p.fuel > 0 ? clamp((i32)throttle_q16 / 65536.0, 0.0, 1.0) : 0.0;
  p.torque = clamp((i32)torque_q16 / 65536.0, -1.0, 1.0);
  const double mass = DRY_MASS + p.fuel;
  const double acc = p.throttle * THRUST_MAX / mass;
  p.vx += acc * sin_det(p.th) * DT;
  p.vy += (acc * cos_det(p.th) - GRAVITY) * DT;
  p.om += p.torque * ANG_ACC_MAX * DT;
  p.x += p.vx * DT;
  p.y += p.vy * DT;
  p.th = wrap_angle(p.th + p.om * DT);
  p.fuel -= p.throttle * BURN_RATE * DT;
  if (p.fuel < 0) p.fuel = 0;
  p.steps++;
  if (p.y <= 0) {
    const bool ok = p.vy >= -SAFE_VY && p.vx <= SAFE_VX && p.vx >= -SAFE_VX && p.th <= SAFE_TH &&
                    p.th >= -SAFE_TH && p.x <= PAD_HALF_WIDTH && p.x >= -PAD_HALF_WIDTH;
    p.flight = ok ? Flight::Landed : Flight::Crashed;
  } else if (p.steps >= MISSION_TIMEOUT_S * PHYS_HZ || p.y > 3000 || p.x > 3000 || p.x < -3000) {
    p.flight = Flight::Timeout;
  }
  plant_sense(p);
}

}  // namespace bf
