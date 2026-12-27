#!/usr/bin/env python3
"""Do the tests notice bugs? Plant one bug at a time and expect a failure.

Each mutant is a plausible mistake in the simulator, the ECC code, the hardening
pass or the campaign engine. A surviving mutant is a hole in the test suite.
"""
import concurrent.futures
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
WORK = ROOT / "build" / "mutants"

# (file, original, replacement, tests expected to catch it)
MUTANTS = [
    ("core/cpu.h", "if (mem_fwd && mrd == rs1(i)) c.idex.a = m.res;", "if (false) c.idex.a = m.res;", "cosim"),
    ("core/cpu.h", "else if (wb_writes && wrd == rs2(i)) c.idex.b = wb.val;", "", "cosim"),
    ("core/cpu.h", "if (late && ((reads_rs1(i)", "if (late && c.pc == 1 && ((reads_rs1(i)", "cosim"),
    ("core/cpu.h", "a == 0x80000000u && b == ~0u) ? 0", "a == 0x80000000u && b == ~0u) ? 1", "cosim"),
    ("core/cpu.h", "case 3: return (u32)(((u64)a * b) >> 32);", "case 3: return (u32)(((i64)(i32)a * (i64)(i32)b) >> 32);", "cosim"),
    ("core/cpu.h", "s.mepc = epc & ~3u;", "s.mepc = (epc + 4) & ~3u;", "cosim"),
    ("core/cpu.h", "return hit_lo && hit_hi && (cfg & (u32)want);", "return hit_lo && hit_hi && (cfg || (u32)want);", "unit"),
    ("core/cpu.h", "if (m.res & (bytes - 1)) return trap(", "if (m.res & (bytes - 1) & 1) return trap(", "cosim"),
    ("core/isa.h", "((i << 4) & 0x800) | ((i >> 20) & 0x7e0)", "((i << 4) & 0x800) | ((i >> 20) & 0x3e0)", "cosim"),
    ("core/ecc.h", "if (!odd) return EccStatus::Uncorrectable;", "if (!odd && syn > 38) return EccStatus::Uncorrectable;", "unit"),
    ("core/soc.h", "if (next > until) next = until;", "if (next > until) next = until + 1;", "unit"),
    ("core/soc.h", "b.mismatch || b.used != (a.t.req.kind != 0) || b.fetch_pc", "b.mismatch || b.fetch_pc", "unit"),
    ("core/soc.h", "|| b.fetch_pc != a.t.fetch_pc", "", "unit"),
    ("core/soc.h", "cpu_reset(m, RESET_WATCHDOG);", "m.wdt_deadline = ~0ull;", "unit"),
    ("core/inject.h", "if (b < 30) return {&s.mepc, b + 2};", "if (b < 30) return {&s.mtvec, b + 2};", "unit"),
    ("host/campaign.cpp", "dead_regs = (dead_regs | f.reg_seen) & ~f.reg_read;", "dead_regs = dead_regs | f.reg_seen;", "campaign"),
    ("host/campaign.cpp", "if (it->write) return {Outcome::Masked", "if (true) return {Outcome::Masked", "campaign"),
    ("host/campaign.cpp", "if (!a.write) live_.push_back", "if (a.write) live_.push_back", "campaign"),
    ("tools/harden.py", "self.check(a[0], MEM.match(a[1]).group(2))", "self.check(a[0])", "tools"),
    ("tools/harden.py", "self.dup(f\"mv\\t{twin(a[0])}, {a[0]}\")\n        elif op in STORES", "pass\n        elif op in STORES", "unit"),
    ("firmware/kernel.c", "if (t != IDLE) tcb[t].state = WAITING;", "", "unit"),
    ("firmware/kernel.c", "defs[t].mmio_perm | PMP_NAPOT", "PMP_R | PMP_W | PMP_NAPOT", "isolation"),
]


def run_one(item):
    n, (file, old, new, suite) = item
    tree = WORK / f"m{n:02d}"
    shutil.rmtree(tree, ignore_errors=True)
    tree.mkdir(parents=True)
    for part in ("core", "firmware", "host", "tests", "tools", "Makefile"):
        src = ROOT / part
        (shutil.copytree if src.is_dir() else shutil.copy)(src, tree / part)
    target = tree / file
    text = target.read_text()
    if text.count(old) < 1:
        return n, file, suite, "STALE", old
    target.write_text(text.replace(old, new, 1))
    if suite == "tools":
        cmd = "make build/bitfall && python3 tests/test_tools.py"
    elif suite == "isolation":
        cmd = "make build/tests/unit && build/tests/unit isolated"
    else:
        cmd = f"make build/tests/{suite} && build/tests/{suite}"
    build = subprocess.run(cmd.split(" && ")[0], shell=True, cwd=tree, capture_output=True, text=True)
    if build.returncode:
        verdict = "BUILD FAILED"
    else:
        test = subprocess.run(cmd.split(" && ")[1], shell=True, cwd=tree, capture_output=True, text=True)
        verdict = "caught" if test.returncode else "SURVIVED"
    shutil.rmtree(tree, ignore_errors=True)
    return n, file, suite, verdict, new or f"(removed) {old}"


def main():
    global MUTANTS
    if len(sys.argv) > 1:                       # only mutants whose text contains the argument
        MUTANTS = [m for m in MUTANTS if sys.argv[1] in m[2] or sys.argv[1] in m[0]]
    with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
        results = []
        for job in concurrent.futures.as_completed([pool.submit(run_one, m) for m in enumerate(MUTANTS)]):
            results.append(job.result())
            n, file, suite, verdict, what = results[-1]
            print(f"{verdict:12s} {suite:9s} {file:18s} {what.splitlines()[0][:90]}", flush=True)
    caught = sum(r[3] == "caught" for r in results)
    print(f"{caught} of {len(results)} planted bugs caught")
    return 0 if caught == len(results) else 1


if __name__ == "__main__":
    sys.exit(main())
