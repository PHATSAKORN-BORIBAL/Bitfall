// NAV, 50 Hz, highest priority. Fuses the raw sensors into a state estimate
// with a constant-gain predictor/corrector and gates implausible samples.
#include "app.h"

#define DT Q(0.02)
#define MAX_REJECTS 4

nav_box_t nav_box __attribute__((section(".mailbox")));

static i32 est[S_COUNT];
static u32 rejects[S_COUNT];

static const i32 gain[S_COUNT] = {Q(0.35), Q(0.45), Q(0.35), Q(0.45), Q(0.60), Q(0.60), Q(0.50)};
static const i32 gate[S_COUNT] = {Q(6.0), Q(3.0), Q(6.0), Q(3.0), Q(0.25), Q(0.35), Q(5.0)};

static void publish(void) {
  const u32 s = nav_box.seq | 1;
  nav_box.seq = s;
  for (int i = 0; i < S_COUNT; i++) nav_box.v[i] = est[i];
  nav_box.seq = s + 1;
}

STEP nav_step(void) {
  est[S_Y] += qmul(est[S_VY], DT);
  est[S_X] += qmul(est[S_VX], DT);
  est[S_TH] += qmul(est[S_OM], DT);
  for (int i = 0; i < S_COUNT; i++) {
    const i32 innovation = (i32)SENSOR(i) - est[i];
    if ((innovation > gate[i] || innovation < -gate[i]) && rejects[i] < MAX_REJECTS) {
      rejects[i]++;
      continue;
    }
    if (rejects[i]) { est[i] = (i32)SENSOR(i); rejects[i] = 0; continue; }   // believe the sensor
    est[i] += qmul(innovation, gain[i]);
  }
  publish();
}

void nav_main(void) {
  for (int i = 0; i < S_COUNT; i++) est[i] = (i32)SENSOR(i);   // also the warm-start path
  for (;;) {
    nav_step();
    wait_period();
  }
}
