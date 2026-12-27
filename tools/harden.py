#!/usr/bin/env python3
"""Shadow-register hardening pass for RV32E assembly.

The firmware is compiled for the *embedded* ABI (RV32E), in which the compiler
may only touch x0-x15. The CPU underneath is a full RV32I, so the upper bank
x16-x31 is guaranteed free and every register xN gets a twin at x(N+16).

The pass reads compiler output and, instruction by instruction:

  * repeats every computation in the shadow bank,
  * before a value leaves the register file - as a load/store address, store
    data, branch operand, jump target or CSR value - compares it with its twin,
  * copies loaded values into the shadow bank.

A mismatch jumps to an EBREAK, which the kernel treats as a detected fault.
This is the sphere-of-replication idea of SWIFT (Reis et al., CGO 2005) without
its control-flow signatures: a corrupted PC is not covered.

Unknown instructions are a hard error: silently leaving one unprotected would
invalidate every number the project reports.
"""
import re
import sys

ABI = {n: i for i, n in enumerate(
    "zero ra sp gp tp t0 t1 t2 s0 s1 a0 a1 a2 a3 a4 a5".split())}
ABI["fp"] = 8
ABI.update({f"x{i}": i for i in range(16)})

ALU_RRR = set("add sub sll slt sltu xor srl sra or and "
              "mul mulh mulhsu mulhu div divu rem remu".split())
ALU_RRI = set("addi slti sltiu xori ori andi slli srli srai".split())
ALU_RR = set("mv not neg seqz snez sltz sgtz zext.b".split())
ALU_RI = set("li lui".split())
LOADS = set("lb lh lw lbu lhu".split())
STORES = set("sb sh sw".split())
BRANCH2 = set("beq bne blt bge bltu bgeu bgt ble bgtu bleu".split())
BRANCH1 = set("beqz bnez blez bgez bltz bgtz".split())
PASS_THROUGH = set("j call wfi nop fence".split())

MEM = re.compile(r"^(.*)\((\w+)\)$")


class HardenError(Exception):
    pass


def reg(name):
    if name not in ABI:
        raise HardenError(f"register {name!r} is outside the RV32E bank")
    return ABI[name]


def twin(name):
    n = reg(name)
    return "zero" if n == 0 else f"x{n + 16}"


def split_operands(text):
    """Split on commas that are not inside parentheses."""
    out, depth, cur = [], 0, ""
    for ch in text:
        depth += (ch == "(") - (ch == ")")
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


class Hardener:
    def __init__(self):
        self.out = []
        self.func = None
        self.stats = {"original": 0, "duplicated": 0, "checks": 0}

    def emit(self, text):
        self.out.append("\t" + text)

    def check(self, *regs):
        for r in dict.fromkeys(regs):
            if reg(r) == 0:
                continue
            self.emit(f"bne\t{r}, {twin(r)}, .Lshadow_fail_{self.func}")
            self.stats["checks"] += 1

    def dup(self, text):
        self.emit(text)
        self.stats["duplicated"] += 1

    def instruction(self, op, args, line):
        self.stats["original"] += 1
        a = split_operands(args)
        if op in ALU_RRR:
            self.emit(line)
            self.dup(f"{op}\t{twin(a[0])}, {twin(a[1])}, {twin(a[2])}")
        elif op in ALU_RRI:
            self.emit(line)
            self.dup(f"{op}\t{twin(a[0])}, {twin(a[1])}, {a[2]}")
        elif op in ALU_RR:
            self.emit(line)
            self.dup(f"{op}\t{twin(a[0])}, {twin(a[1])}")
        elif op in ALU_RI:
            self.emit(line)
            self.dup(f"{op}\t{twin(a[0])}, {a[1]}")
        elif op in LOADS:
            # One architectural load: a second one could observe a different
            # sensor sample or a value written by a preempting task.
            base = MEM.match(a[1]).group(2)
            self.check(base)
            self.emit(line)
            self.dup(f"mv\t{twin(a[0])}, {a[0]}")
        elif op in STORES:
            self.check(a[0], MEM.match(a[1]).group(2))
            self.emit(line)
        elif op in BRANCH2:
            self.check(a[0], a[1])
            self.emit(line)
        elif op in BRANCH1:
            self.check(a[0])
            self.emit(line)
        elif op == "ret":
            self.check("ra")
            self.emit(line)
        elif op == "jr" or (op == "jalr" and len(a) == 1):
            self.check(a[0])
            self.emit(line)
        elif op == "tail":
            # Expands to auipc t1 / jr t1, outside the duplicated stream.
            self.check("ra")
            self.emit(line)
        elif op == "csrr":
            self.emit(line)
            self.dup(f"mv\t{twin(a[0])}, {a[0]}")
        elif op == "csrw":
            self.check(a[1])
            self.emit(line)
        elif op == "ecall":
            self.check("t0", "sp")
            self.emit(line)
        elif op in PASS_THROUGH:
            self.emit(line)
        else:
            raise HardenError(f"no rule for instruction {line!r}")

    def run(self, text):
        for raw in text.splitlines():
            line = raw.split("#", 1)[0].rstrip()
            body = line.strip()
            if not body or body.startswith(".attribute"):
                continue
            if body.startswith(".type") and body.endswith("@function"):
                self.func = body.split()[1].split(",")[0]
                self.out.append(line)
            elif body.endswith(":"):
                label = body[:-1]
                if label.startswith(".Lfunc_end"):
                    self.out.append(f".Lshadow_fail_{self.func}:")
                    self.emit("ebreak")
                self.out.append(line)
                if label == self.func:
                    self.emit("mv\tx17, ra")     # the call wrote only ra
            elif body.startswith("."):
                self.out.append(line)
            else:
                parts = body.split(None, 1)
                self.instruction(parts[0], parts[1] if len(parts) > 1 else "", body)
        return "\n".join(self.out) + "\n"


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: harden.py input.s output.s")
    h = Hardener()
    with open(sys.argv[1], encoding="utf-8") as f:
        text = f.read()
    try:
        result = h.run(text)
    except HardenError as e:
        sys.exit(f"harden.py: {sys.argv[1]}: {e}")
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        f.write(result)
    s = h.stats
    print(f"harden: {sys.argv[1]}: {s['original']} instructions, "
          f"+{s['duplicated']} duplicates, +{s['checks']} checks")


if __name__ == "__main__":
    main()
