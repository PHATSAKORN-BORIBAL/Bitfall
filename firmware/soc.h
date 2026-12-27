// Register-level view of the flight computer, shared by kernel and tasks.
// Addresses mirror core/machine.h; tests/test_tools.py asserts that they agree.
#pragma once
#include <stdint.h>
typedef uint32_t u32;
typedef int32_t i32;
typedef int64_t i64;

#define REG32(a) (*(volatile u32 *)(a))

#define ROM_BASE 0x00010000u
#define ROM_SIZE 0x8000u
#define RAM_BASE 0x00020000u
#define RAM_SIZE 0x4000u

#define MTIME REG32(0x40000000u)
#define MTIMECMP REG32(0x40000008u)
#define MTIMECMPH REG32(0x4000000cu)
#define SENSORS_BASE 0x40000100u
#define SENSOR(i) REG32(SENSORS_BASE + 4u * (i))
#define ACTUATORS_BASE 0x40000200u
#define ACT_THROTTLE REG32(0x40000200u)
#define ACT_TORQUE REG32(0x40000204u)
#define RADIO_BASE 0x40000300u
#define TLM_TX REG32(0x40000300u)
#define WDT_KICK REG32(0x40000400u)
#define WDT_MAGIC 0x5afe5afeu
#define SYS_CONFIG REG32(0x40000500u)
#define SYS_NOTE REG32(0x40000508u)

#define CFG_ISOLATE 4u

enum { S_Y, S_VY, S_X, S_VX, S_TH, S_OM, S_FUEL, S_COUNT };
