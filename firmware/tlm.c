// TLM, 10 Hz, lowest priority. Seals a frame with CRC-32, stores it in the
// flight recorder, audits an older record and transmits the frame.
#include "app.h"

#define FRAME_WORDS 12
#define RECORDS 128

static u32 recorder[RECORDS][FRAME_WORDS];
static u32 count, bad_records;

static u32 crc32(const u32 *w, int n) {
  u32 c = ~0u;
  for (int i = 0; i < n; i++) {
    c ^= w[i];
    for (int b = 0; b < 32; b++) c = (c >> 1) ^ (0xedb88320u & -(c & 1));
  }
  return ~c;
}

STEP tlm_step(void) {
  u32 *f = recorder[count % RECORDS];
  i32 nav[S_COUNT];
  if (!nav_read(nav)) return;
  f[0] = 0xb17fa110u;
  f[1] = count;
  for (int i = 0; i < S_COUNT; i++) f[2 + i] = (u32)nav[i];
  f[9] = (u32)cmd_box.throttle;
  f[10] = bad_records;
  f[11] = crc32(f, FRAME_WORDS - 1);

  const u32 stored = count < RECORDS ? count + 1 : RECORDS;
  const u32 *old = recorder[(count * 7 + 3) % stored];
  if (crc32(old, FRAME_WORDS - 1) != old[FRAME_WORDS - 1]) bad_records++;

  for (int i = 0; i < FRAME_WORDS; i++) TLM_TX = f[i];
  count++;
}

void tlm_main(void) {
  for (;;) {
    tlm_step();
    wait_period();
  }
}
