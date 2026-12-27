// RV32IM + Zicsr encodings and the small decode helpers shared by the pipeline
// and the disassembler. The reference model in tests/iss.h deliberately does NOT
// include this file, so a decoding mistake here cannot hide in both models.
#pragma once
#include <stdint.h>

namespace bf {

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i64 = int64_t;

enum Opcode : u32 {
  OP_LOAD = 0x03, OP_FENCE = 0x0f, OP_IMM = 0x13, OP_AUIPC = 0x17, OP_STORE = 0x23,
  OP_REG = 0x33, OP_LUI = 0x37, OP_BRANCH = 0x63, OP_JALR = 0x67, OP_JAL = 0x6f, OP_SYSTEM = 0x73,
};

constexpr u32 INSTR_NOP = 0x00000013;
constexpr u32 INSTR_ECALL = 0x00000073;
constexpr u32 INSTR_EBREAK = 0x00100073;
constexpr u32 INSTR_MRET = 0x30200073;
constexpr u32 INSTR_WFI = 0x10500073;

enum Cause : u32 {
  EXC_FETCH_MISALIGNED = 0, EXC_FETCH_ACCESS = 1, EXC_ILLEGAL = 2, EXC_BREAKPOINT = 3,
  EXC_LOAD_MISALIGNED = 4, EXC_LOAD_ACCESS = 5, EXC_STORE_MISALIGNED = 6, EXC_STORE_ACCESS = 7,
  EXC_ECALL_U = 8, EXC_ECALL_M = 11,
  IRQ_BIT = 0x80000000u, IRQ_TIMER = 0x80000007u,
};

enum CsrAddr : u32 {
  CSR_MSTATUS = 0x300, CSR_MIE = 0x304, CSR_MTVEC = 0x305, CSR_MSCRATCH = 0x340, CSR_MEPC = 0x341,
  CSR_MCAUSE = 0x342, CSR_MTVAL = 0x343, CSR_MIP = 0x344, CSR_PMPCFG0 = 0x3a0, CSR_PMPCFG1 = 0x3a1,
  CSR_PMPADDR0 = 0x3b0, CSR_MCYCLE = 0xb00, CSR_MCYCLEH = 0xb80, CSR_MHARTID = 0xf14,
};

constexpr u32 MSTATUS_MIE = 1u << 3, MSTATUS_MPIE = 1u << 7, MSTATUS_MPP = 3u << 11;
constexpr u32 MIE_MTIE = 1u << 7;
constexpr u32 PRIV_U = 0, PRIV_M = 3;

constexpr u32 opcode(u32 i) { return i & 0x7f; }
constexpr u32 rd(u32 i) { return (i >> 7) & 31; }
constexpr u32 funct3(u32 i) { return (i >> 12) & 7; }
constexpr u32 rs1(u32 i) { return (i >> 15) & 31; }
constexpr u32 rs2(u32 i) { return (i >> 20) & 31; }
constexpr u32 funct7(u32 i) { return i >> 25; }

constexpr u32 imm_i(u32 i) { return (u32)((i32)i >> 20); }
constexpr u32 imm_s(u32 i) { return ((u32)((i32)i >> 25) << 5) | rd(i); }
constexpr u32 imm_u(u32 i) { return i & 0xfffff000u; }
constexpr u32 imm_b(u32 i) {
  return ((u32)((i32)i >> 31) << 12) | ((i << 4) & 0x800) | ((i >> 20) & 0x7e0) | ((i >> 7) & 0x1e);
}
constexpr u32 imm_j(u32 i) {
  return ((u32)((i32)i >> 31) << 20) | (i & 0xff000) | ((i >> 9) & 0x800) | ((i >> 20) & 0x7fe);
}

// Opcode classes. Every pipeline stage asks these questions every cycle, so they
// are one table lookup instead of a chain of comparisons.
enum OpClass : u8 { WRITES_RD = 1, READS_RS1 = 2, READS_RS2 = 4, IS_LOAD = 8, IS_STORE = 16, IS_SYSTEM = 32 };
struct OpClassTable { u8 of[128]; };
constexpr OpClassTable make_op_classes() {
  OpClassTable t{};
  t.of[OP_LOAD] = WRITES_RD | READS_RS1 | IS_LOAD;
  t.of[OP_STORE] = READS_RS1 | READS_RS2 | IS_STORE;
  t.of[OP_IMM] = WRITES_RD | READS_RS1;
  t.of[OP_REG] = WRITES_RD | READS_RS1 | READS_RS2;
  t.of[OP_LUI] = t.of[OP_AUIPC] = t.of[OP_JAL] = WRITES_RD;
  t.of[OP_JALR] = WRITES_RD | READS_RS1;
  t.of[OP_BRANCH] = READS_RS1 | READS_RS2;
  t.of[OP_SYSTEM] = IS_SYSTEM;
  return t;
}
inline constexpr OpClassTable OP_CLASS = make_op_classes();

// SYSTEM is refined by funct3: 0 is ecall/mret/wfi (no registers), 1-3 are CSR
// accesses from a register, 5-7 are CSR accesses with an immediate.
constexpr u32 op_class(u32 i) {
  const u32 c = OP_CLASS.of[i & 0x7f];
  if (!(c & IS_SYSTEM)) return c;
  const u32 f3 = funct3(i);
  return c | (f3 ? (u32)WRITES_RD : 0) | (f3 && f3 < 4 ? (u32)READS_RS1 : 0);
}
constexpr bool is_csr(u32 i) { return opcode(i) == OP_SYSTEM && funct3(i) != 0; }
constexpr bool is_load(u32 i) { return opcode(i) == OP_LOAD; }
constexpr bool is_store(u32 i) { return opcode(i) == OP_STORE; }
constexpr bool writes_rd(u32 i) { return (op_class(i) & WRITES_RD) && rd(i) != 0; }
constexpr bool reads_rs1(u32 i) { return op_class(i) & READS_RS1; }
constexpr bool reads_rs2(u32 i) { return op_class(i) & READS_RS2; }

// Full legality check, done once in the decode stage.
constexpr bool is_legal(u32 i) {
  const u32 f3 = funct3(i), f7 = funct7(i);
  switch (opcode(i)) {
    case OP_LUI: case OP_AUIPC: case OP_JAL: case OP_FENCE: return true;
    case OP_JALR: return f3 == 0;
    case OP_BRANCH: return f3 != 2 && f3 != 3;
    case OP_LOAD: return f3 <= 5 && f3 != 3;
    case OP_STORE: return f3 <= 2;
    case OP_IMM: return f3 == 1 ? f7 == 0 : f3 == 5 ? (f7 == 0 || f7 == 0x20) : true;
    case OP_REG: return f7 == 0 || f7 == 1 || (f7 == 0x20 && (f3 == 0 || f3 == 5));
    case OP_SYSTEM:
      if (f3 == 0) return i == INSTR_ECALL || i == INSTR_EBREAK || i == INSTR_MRET || i == INSTR_WFI;
      return f3 != 4;
    default: return false;
  }
}

}  // namespace bf
