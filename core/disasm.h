// Tiny RV32IM disassembler for traces and the web UI. No libc, fits in WebAssembly.
#pragma once
#include "isa.h"

namespace bf {

struct TextOut {
  char* p;
  char* end;
  void ch(char c) { if (p < end) *p++ = c; }
  void str(const char* s) { while (*s) ch(*s++); }
  void hex(u32 v) { str("0x"); bool on = false; for (int i = 28; i >= 0; i -= 4) { const u32 d = v >> i & 15; if (d || on || !i) { on = true; ch("0123456789abcdef"[d]); } } }
  void dec(i32 v) {
    u32 u = (u32)v;
    if (v < 0) { ch('-'); u = 0u - u; }
    char b[10]; int n = 0;
    do b[n++] = (char)('0' + u % 10); while (u /= 10);
    while (n) ch(b[--n]);
  }
  void reg(u32 r) {
    static const char* const names[] = {"zero", "ra", "sp", "gp", "tp", "t0", "t1", "t2", "s0", "s1", "a0", "a1", "a2", "a3", "a4", "a5",
      "x16", "ra'", "sp'", "gp'", "tp'", "t0'", "t1'", "t2'", "s0'", "s1'", "a0'", "a1'", "a2'", "a3'", "a4'", "a5'"};
    str(names[r & 31]);     // x17-x31 are shown as the shadow twins they are
  }
};

inline void disassemble(u32 i, u32 pc, char (&out)[64]) {
  TextOut o{out, out + 63};
  const u32 f3 = funct3(i);
  const auto mnemonic = [&](const char* s) { o.str(s); o.ch(' '); };
  const auto comma = [&] { o.str(", "); };
  static const char* const loads[] = {"lb", "lh", "lw", "?", "lbu", "lhu"};
  static const char* const stores[] = {"sb", "sh", "sw"};
  static const char* const branches[] = {"beq", "bne", "?", "?", "blt", "bge", "bltu", "bgeu"};
  static const char* const alu_names[] = {"add", "sll", "slt", "sltu", "xor", "srl", "or", "and"};
  static const char* const mul_names[] = {"mul", "mulh", "mulhsu", "mulhu", "div", "divu", "rem", "remu"};
  static const char* const csr_ops[] = {"?", "csrrw", "csrrs", "csrrc", "?", "csrrwi", "csrrsi", "csrrci"};
  if (!is_legal(i)) { o.str("illegal"); *o.p = 0; return; }
  switch (opcode(i)) {
    case OP_LUI: mnemonic("lui"); o.reg(rd(i)); comma(); o.hex(i >> 12); break;
    case OP_AUIPC: mnemonic("auipc"); o.reg(rd(i)); comma(); o.hex(i >> 12); break;
    case OP_JAL: mnemonic(rd(i) ? "jal" : "j"); o.hex(pc + imm_j(i)); break;
    case OP_JALR:
      if (rd(i) == 0 && rs1(i) == 1 && imm_i(i) == 0) { o.str("ret"); break; }
      mnemonic("jalr"); o.reg(rd(i)); comma(); o.dec((i32)imm_i(i)); o.ch('('); o.reg(rs1(i)); o.ch(')'); break;
    case OP_BRANCH: mnemonic(branches[f3]); o.reg(rs1(i)); comma(); o.reg(rs2(i)); comma(); o.hex(pc + imm_b(i)); break;
    case OP_LOAD: mnemonic(loads[f3]); o.reg(rd(i)); comma(); o.dec((i32)imm_i(i)); o.ch('('); o.reg(rs1(i)); o.ch(')'); break;
    case OP_STORE: mnemonic(stores[f3]); o.reg(rs2(i)); comma(); o.dec((i32)imm_s(i)); o.ch('('); o.reg(rs1(i)); o.ch(')'); break;
    case OP_IMM:
      if (i == INSTR_NOP) { o.str("nop"); break; }
      if (f3 == 0 && rs1(i) == 0) { mnemonic("li"); o.reg(rd(i)); comma(); o.dec((i32)imm_i(i)); break; }
      if (f3 == 0 && imm_i(i) == 0) { mnemonic("mv"); o.reg(rd(i)); comma(); o.reg(rs1(i)); break; }
      if (f3 == 5 && funct7(i)) o.str("srai "); else { o.str(alu_names[f3]); mnemonic("i"); }
      o.reg(rd(i)); comma(); o.reg(rs1(i)); comma(); o.dec(f3 == 1 || f3 == 5 ? (i32)rs2(i) : (i32)imm_i(i)); break;
    case OP_REG:
      mnemonic(funct7(i) == 1 ? mul_names[f3] : funct7(i) == 0x20 ? (f3 ? "sra" : "sub") : alu_names[f3]);
      o.reg(rd(i)); comma(); o.reg(rs1(i)); comma(); o.reg(rs2(i)); break;
    case OP_FENCE: o.str("fence"); break;
    default:
      if (f3 == 0) { o.str(i == INSTR_ECALL ? "ecall" : i == INSTR_EBREAK ? "ebreak" : i == INSTR_MRET ? "mret" : "wfi"); break; }
      mnemonic(csr_ops[f3]); o.reg(rd(i)); comma(); o.hex(i >> 20); comma();
      if (f3 & 4) o.dec((i32)rs1(i)); else o.reg(rs1(i));
  }
  *o.p = 0;
}

}  // namespace bf
