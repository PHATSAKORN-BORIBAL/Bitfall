// Cycle-level model of a five-stage in-order RV32IM core.
//
//   IF -> ID -> EX -> MEM -> WB
//
// * The raw instruction word travels down the pipe and every stage re-decodes
//   what it needs, so a bit flipped in any latch changes behaviour the way it
//   would in hardware instead of corrupting a simulator-only enum.
// * Operands are forwarded from EX/MEM and MEM/WB into EX. A load or CSR read
//   followed by a dependent instruction costs one bubble; a taken branch two.
// * Memory accesses, CSR updates, exceptions and interrupts all commit in MEM,
//   which makes traps precise: everything older is already past the stage and
//   everything younger is squashed.
//
// Stages are evaluated from WB back to IF so each one sees the previous cycle's
// latches without double buffering the whole core.
#pragma once
#include "machine.h"

namespace bf {

enum class Access : u32 { Read = 1, Write = 2, Execute = 4 };

// PMP check (priv spec 3.7). Lowest-numbered matching entry decides. M-mode is
// unrestricted because this kernel never sets lock bits.
inline bool pmp_allows(const Csrs& c, u32 addr, u32 bytes, Access want) {
  if (c.priv == PRIV_M) return true;
  u32 prev = 0;
  for (int i = 0; i < PMP_N; i++) {
    const u32 cfg = (c.pmpcfg[i >> 2] >> ((i & 3) * 8)) & 0xff;
    const u32 a = c.pmpaddr[i];
    const u32 lo_word = addr >> 2, hi_word = (addr + bytes - 1) >> 2;
    bool hit_lo = false, hit_hi = false;
    switch ((cfg >> 3) & 3) {
      case 1: hit_lo = lo_word >= prev && lo_word < a; hit_hi = hi_word >= prev && hi_word < a; break;
      case 2: hit_lo = lo_word == a; hit_hi = hi_word == a; break;
      case 3: {
        const u32 mask = a ^ (a + 1);
        hit_lo = ((lo_word ^ a) & ~mask) == 0;
        hit_hi = ((hi_word ^ a) & ~mask) == 0;
        break;
      }
      default: break;
    }
    prev = a;
    if (hit_lo || hit_hi) return hit_lo && hit_hi && (cfg & (u32)want);
  }
  return false;
}

struct BusReq { u32 kind, addr, size_log2, wdata, pc; };   // kind: 0 none, 1 read, 2 write
struct BusResp { u32 rdata; bool fault; };

inline u32 csr_mask(u32 addr) {      // writable bits; 0 for unimplemented or read-only
  switch (addr) {
    case CSR_MSTATUS: return MSTATUS_MIE | MSTATUS_MPIE | MSTATUS_MPP;
    case CSR_MIE: return MIE_MTIE;
    case CSR_MTVEC: case CSR_MEPC: return ~3u;
    case CSR_MSCRATCH: case CSR_MCAUSE: case CSR_MTVAL: return ~0u;
    case CSR_PMPCFG0: case CSR_PMPCFG1: return 0x1f1f1f1fu;
    default: return addr >= CSR_PMPADDR0 && addr < CSR_PMPADDR0 + PMP_N ? 0x3fffffffu : 0;
  }
}
inline u32* csr_slot(Csrs& c, u32 addr) {
  switch (addr) {
    case CSR_MSTATUS: return &c.mstatus;
    case CSR_MIE: return &c.mie;
    case CSR_MTVEC: return &c.mtvec;
    case CSR_MSCRATCH: return &c.mscratch;
    case CSR_MEPC: return &c.mepc;
    case CSR_MCAUSE: return &c.mcause;
    case CSR_MTVAL: return &c.mtval;
    case CSR_PMPCFG0: return &c.pmpcfg[0];
    case CSR_PMPCFG1: return &c.pmpcfg[1];
    default: return addr >= CSR_PMPADDR0 && addr < CSR_PMPADDR0 + PMP_N ? &c.pmpaddr[addr - CSR_PMPADDR0] : nullptr;
  }
}

inline void core_reset(Core& c) {
  // Architectural reset. Registers keep their (possibly corrupt) values, as in
  // most real cores; the boot code must not rely on them.
  c.pc = ROM_BASE;
  c.ifid = {}; c.idex = {}; c.exmem = {}; c.memwb = {};
  c.csr = {};
  c.csr.priv = PRIV_M;
  c.ex_wait = c.mem_wait = c.sleeping = 0;
}

inline u32 alu(u32 instr, u32 a, u32 b) {
  const u32 f3 = funct3(instr), f7 = funct7(instr);
  const bool reg = opcode(instr) == OP_REG;
  if (reg && f7 == 1) {
    switch (f3) {
      case 0: return a * b;
      case 1: return (u32)(((i64)(i32)a * (i64)(i32)b) >> 32);
      case 2: return (u32)(((i64)(i32)a * (i64)(u64)b) >> 32);
      case 3: return (u32)(((u64)a * b) >> 32);
      case 4: return b == 0 ? ~0u : (a == 0x80000000u && b == ~0u) ? a : (u32)((i32)a / (i32)b);
      case 5: return b == 0 ? ~0u : a / b;
      case 6: return b == 0 ? a : (a == 0x80000000u && b == ~0u) ? 0 : (u32)((i32)a % (i32)b);
      default: return b == 0 ? a : a % b;
    }
  }
  switch (f3) {
    case 0: return reg && f7 == 0x20 ? a - b : a + b;
    case 1: return a << (b & 31);
    case 2: return (i32)a < (i32)b;
    case 3: return a < b;
    case 4: return a ^ b;
    case 5: return f7 == 0x20 ? (u32)((i32)a >> (b & 31)) : a >> (b & 31);
    case 6: return a | b;
    default: return a & b;
  }
}

inline bool branch_taken(u32 f3, u32 a, u32 b) {
  switch (f3) {
    case 0: return a == b;
    case 1: return a != b;
    case 4: return (i32)a < (i32)b;
    case 5: return (i32)a >= (i32)b;
    case 6: return a < b;
    case 7: return a >= b;
    default: return false;
  }
}

inline u32 extend_load(u32 instr, u32 raw) {   // raw is already shifted to bit 0
  switch (funct3(instr)) {
    case 0: return (u32)(i32)(int8_t)raw;
    case 1: return (u32)(i32)(int16_t)raw;
    case 4: return raw & 0xff;
    case 5: return raw & 0xffff;
    default: return raw;
  }
}

// `Env` supplies the outside world:
//   u32  fetch(u32 pc, bool& fault)
//   BusResp bus(const BusReq&)
//   u32  load_latency(u32 addr)            extra MEM cycles for a load
//   bool timer_pending()
//   u64  cycle()
//   void on_retire(const MemWb&), on_trap(u32 cause, u32 epc, u32 tval), on_reg_read(u32 reg)
template <class Env>
inline void core_cycle(Core& c, Env& env) {
  // ---- WB ----
  const MemWb wb = c.memwb;
  const bool wb_writes = (wb.flags & F_VALID) && writes_rd(wb.instr);
  if (wb.flags & F_VALID) {
    if (wb_writes) c.regs[rd(wb.instr)] = wb.val;
    env.on_retire(wb);
  }

  const ExMem m = c.exmem;
  c.memwb.flags = 0;

  // ---- EX operand capture ----
  // Done before stall decisions so that a value leaving MEM/WB is not lost when
  // the consumer is frozen in EX.
  if (c.idex.flags & F_VALID) {
    const u32 i = c.idex.instr;
    const bool mem_fwd = (m.flags & F_VALID) && writes_rd(m.instr) && !is_load(m.instr) && !is_csr(m.instr);
    const u32 mrd = rd(m.instr), wrd = rd(wb.instr);
    if (reads_rs1(i)) {
      if (mem_fwd && mrd == rs1(i)) c.idex.a = m.res;
      else if (wb_writes && wrd == rs1(i)) c.idex.a = wb.val;
    }
    if (reads_rs2(i)) {
      if (mem_fwd && mrd == rs2(i)) c.idex.b = m.res;
      else if (wb_writes && wrd == rs2(i)) c.idex.b = wb.val;
    }
  }

  // ---- MEM ----
  auto squash_and_go = [&](u32 target) {
    c.exmem.flags = 0; c.idex.flags = 0; c.ifid.flags = 0;
    c.ex_wait = c.mem_wait = c.sleeping = 0;
    c.pc = target;
  };
  auto trap = [&](u32 cause, u32 epc, u32 tval) {
    Csrs& s = c.csr;
    s.mepc = epc & ~3u;
    s.mcause = cause;
    s.mtval = tval;
    const u32 mie = (s.mstatus & MSTATUS_MIE) ? MSTATUS_MPIE : 0;
    s.mstatus = (s.mstatus & ~(MSTATUS_MIE | MSTATUS_MPIE | MSTATUS_MPP)) | mie | (s.priv << 11);
    s.priv = PRIV_M;
    env.on_trap(cause, epc, tval);
    squash_and_go(s.mtvec);
  };

  if (m.flags & F_VALID) {
    const bool timer = env.timer_pending() && (c.csr.mie & MIE_MTIE);
    if (timer && m.instr != INSTR_WFI && (c.csr.priv != PRIV_M || (c.csr.mstatus & MSTATUS_MIE)))
      return trap(IRQ_TIMER, m.pc, 0);

    const u32 exc = exc_of(m.flags);
    if (exc) {
      const u32 cause = exc - 1;
      return trap(cause, m.pc, cause == EXC_ILLEGAL ? m.instr : cause == EXC_FETCH_ACCESS ? m.pc : m.res);
    }

    u32 val = m.res;
    if (is_load(m.instr) || is_store(m.instr)) {
      const bool load = is_load(m.instr);
      const u32 size = funct3(m.instr) & 3, bytes = 1u << size;
      if (m.res & (bytes - 1)) return trap(load ? EXC_LOAD_MISALIGNED : EXC_STORE_MISALIGNED, m.pc, m.res);
      if (!pmp_allows(c.csr, m.res, bytes, load ? Access::Read : Access::Write))
        return trap(load ? EXC_LOAD_ACCESS : EXC_STORE_ACCESS, m.pc, m.res);
      if (load && c.mem_wait < env.load_latency(m.res)) { c.mem_wait++; return; }
      c.mem_wait = 0;
      const BusResp r = env.bus({load ? 1u : 2u, m.res, size, load ? 0 : m.sdata, m.pc});
      if (r.fault) return trap(load ? EXC_LOAD_ACCESS : EXC_STORE_ACCESS, m.pc, m.res);
      if (load) val = extend_load(m.instr, r.rdata);
    } else if (opcode(m.instr) == OP_SYSTEM) {
      if (m.instr == INSTR_WFI) {
        if (!timer) { c.sleeping = 1; return; }   // upstream latches are frozen
        c.sleeping = 0;
      } else if (is_csr(m.instr)) {
        const u32 addr = m.instr >> 20, f3 = funct3(m.instr);
        if (c.csr.priv != PRIV_M) return trap(EXC_ILLEGAL, m.pc, m.instr);
        u32* slot = csr_slot(c.csr, addr);
        u32 old;
        if (slot) old = *slot;
        else if (addr == CSR_MIP) old = env.timer_pending() ? MIE_MTIE : 0;
        else if (addr == CSR_MCYCLE) old = (u32)env.cycle();
        else if (addr == CSR_MCYCLEH) old = (u32)(env.cycle() >> 32);
        else if (addr == CSR_MHARTID) old = 0;
        else return trap(EXC_ILLEGAL, m.pc, m.instr);
        const bool write = (f3 & 3) == 1 || rs1(m.instr) != 0;
        if (write) {
          if (!slot) return trap(EXC_ILLEGAL, m.pc, m.instr);
          const u32 src = m.res, mask = csr_mask(addr);
          const u32 next = (f3 & 3) == 1 ? src : (f3 & 3) == 2 ? old | src : old & ~src;
          u32 merged = (old & ~mask) | (next & mask);
          if (addr == CSR_MSTATUS && (merged & MSTATUS_MPP) != MSTATUS_MPP) merged &= ~MSTATUS_MPP;  // WARL: U or M
          *slot = merged;
        }
        c.memwb = {m.pc, m.instr, old, F_VALID};
        // Any CSR may change how younger instructions fetch or execute.
        if (write) return squash_and_go(m.pc + 4);
        val = old;
      } else if (m.instr == INSTR_MRET) {
        if (c.csr.priv != PRIV_M) return trap(EXC_ILLEGAL, m.pc, m.instr);
        Csrs& s = c.csr;
        s.priv = (s.mstatus >> 11) & 3 ? PRIV_M : PRIV_U;
        s.mstatus = (s.mstatus & ~(MSTATUS_MIE | MSTATUS_MPP)) | ((s.mstatus & MSTATUS_MPIE) ? MSTATUS_MIE : 0) | MSTATUS_MPIE;
        c.memwb = {m.pc, m.instr, 0, F_VALID};
        return squash_and_go(s.mepc);
      } else if (m.instr == INSTR_ECALL) {
        return trap(c.csr.priv == PRIV_M ? EXC_ECALL_M : EXC_ECALL_U, m.pc, 0);
      } else if (m.instr == INSTR_EBREAK) {
        return trap(EXC_BREAKPOINT, m.pc, m.pc);
      }
    }
    c.memwb = {m.pc, m.instr, val, F_VALID};
  }

  // ---- EX ----
  bool redirect = false;
  u32 target = 0;
  const IdEx e = c.idex;
  c.exmem.flags = 0;
  if (e.flags & F_VALID) {
    const u32 op = opcode(e.instr);
    u32 flags = e.flags, res = 0;
    if (!exc_of(flags)) {
      if (op == OP_REG && funct7(e.instr) == 1) {
        const u32 need = funct3(e.instr) & 4 ? DIV_STALL : MUL_STALL;
        if (c.ex_wait < need) { c.ex_wait++; return; }   // ID and IF hold, MEM gets a bubble
      }
      switch (op) {
        case OP_LUI: res = imm_u(e.instr); break;
        case OP_AUIPC: res = e.pc + imm_u(e.instr); break;
        case OP_JAL: res = e.pc + 4; redirect = true; target = e.pc + imm_j(e.instr); break;
        case OP_JALR: res = e.pc + 4; redirect = true; target = (e.a + imm_i(e.instr)) & ~1u; break;
        case OP_BRANCH:
          redirect = branch_taken(funct3(e.instr), e.a, e.b);
          target = e.pc + imm_b(e.instr);
          break;
        case OP_LOAD: res = e.a + imm_i(e.instr); break;
        case OP_STORE: res = e.a + imm_s(e.instr); break;
        case OP_IMM: res = alu(e.instr, e.a, imm_i(e.instr)); break;
        case OP_REG: res = alu(e.instr, e.a, e.b); break;
        case OP_SYSTEM: res = funct3(e.instr) & 4 ? rs1(e.instr) : e.a; break;
        default: break;
      }
      if (redirect && (target & 3)) {
        flags |= exc_flag(EXC_FETCH_MISALIGNED);
        res = target;
        redirect = false;
      }
    }
    c.ex_wait = 0;
    c.exmem = {e.pc, e.instr, res, e.b, flags};
    c.idex.flags = 0;
    if (redirect) {
      c.ifid.flags = 0;
      c.pc = target;
      return;
    }
  }

  // ---- ID ----
  if (c.ifid.flags & F_VALID) {
    const u32 i = c.ifid.instr;
    const ExMem& x = c.exmem;
    const bool late = (x.flags & F_VALID) && (is_load(x.instr) || is_csr(x.instr)) && writes_rd(x.instr);
    if (late && ((reads_rs1(i) && rs1(i) == rd(x.instr)) || (reads_rs2(i) && rs2(i) == rd(x.instr)))) return;
    u32 flags = c.ifid.flags;
    if (!exc_of(flags) && !is_legal(i)) flags |= exc_flag(EXC_ILLEGAL);
    // Operand isolation: a register is read only if the instruction uses it.
    u32 a = 0, b = 0;
    if (reads_rs1(i) && rs1(i)) { a = c.regs[rs1(i)]; env.on_reg_read(rs1(i)); }
    if (reads_rs2(i) && rs2(i)) { b = c.regs[rs2(i)]; env.on_reg_read(rs2(i)); }
    c.idex = {c.ifid.pc, i, a, b, flags};
    c.ifid.flags = 0;
  }

  // ---- IF ----
  bool fault = !pmp_allows(c.csr, c.pc, 4, Access::Execute);
  const u32 word = env.fetch(c.pc, fault);
  c.ifid = {c.pc, word, fault ? (F_VALID | exc_flag(EXC_FETCH_ACCESS)) : F_VALID};
  c.pc += 4;
}

}  // namespace bf
