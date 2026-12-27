"""Tests for the hardening pass, the shared memory map and the command line."""
import re
import subprocess
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import harden  # noqa: E402

BITFALL = ROOT / "build" / "bitfall"


def harden_body(body):
    text = "\t.type\tf,@function\nf:\n" + "".join(f"\t{line}\n" for line in body) + ".Lfunc_end0:\n"
    lines = [x.strip().replace("\t", " ") for x in harden.Hardener().run(text).splitlines()]
    return lines[3:lines.index(".Lshadow_fail_f:")]


class HardenRules(unittest.TestCase):
    def test_computation_is_duplicated(self):
        self.assertEqual(harden_body(["add\ta0, a1, a2"]), ["add a0, a1, a2", "add x26, x27, x28"])
        self.assertEqual(harden_body(["lui\ta0, %hi(sym)"]), ["lui a0, %hi(sym)", "lui x26, %hi(sym)"])

    def test_zero_register_has_no_twin(self):
        self.assertEqual(harden_body(["sub\ta0, zero, a1"])[1], "sub x26, zero, x27")

    def test_store_checks_value_and_address(self):
        self.assertEqual(harden_body(["sw\ta0, %lo(v)(a1)"]),
                         ["bne a0, x26, .Lshadow_fail_f", "bne a1, x27, .Lshadow_fail_f", "sw a0, %lo(v)(a1)"])

    def test_load_checks_address_and_copies_value_once(self):
        self.assertEqual(harden_body(["lw\ta0, 4(sp)"]), ["bne sp, x18, .Lshadow_fail_f", "lw a0, 4(sp)", "mv x26, a0"])

    def test_branch_and_return_are_checked(self):
        self.assertEqual(harden_body(["bnez\ts1, .L1"])[0], "bne s1, x25, .Lshadow_fail_f")
        self.assertEqual(harden_body(["ret"])[0], "bne ra, x17, .Lshadow_fail_f")

    def test_unknown_instruction_is_an_error(self):
        for bad in ("amoadd.w\ta0, a1, (a2)", "fadd.s\tfa0, fa1, fa2"):
            with self.assertRaises(harden.HardenError):
                harden_body([bad])

    def test_register_outside_rv32e_is_an_error(self):
        with self.assertRaises(harden.HardenError):
            harden_body(["add\ta0, a6, a1"])


class HardenedImage(unittest.TestCase):
    """Checks the real compiler output independently of the pass that produced it."""

    def test_every_value_is_checked_before_it_leaves_the_registers(self):
        guarded = re.compile(r"^(l[bhw]u?|s[bhw]|b\w+|csrw|ret)\b")
        seen = 0
        for path in sorted((ROOT / "build/fw/shadow").glob("*.s")):
            checked = set()
            for raw in path.read_text().splitlines():
                line = raw.strip()
                if line.endswith(":"):
                    checked = set()
                    continue
                m = re.match(r"bne\t(\w+), x(\d+), \.Lshadow_fail_", line)
                if m:
                    self.assertEqual(harden.ABI[m.group(1)] + 16, int(m.group(2)))
                    checked.add(m.group(1))
                    continue
                if guarded.match(line):
                    seen += 1
                    ops = harden.split_operands(line.split(None, 1)[1]) if "\t" in line else ["ra"]
                    if line.startswith("l"):
                        need = [harden.MEM.match(ops[1]).group(2)]
                    elif line.startswith("s"):
                        need = [ops[0], harden.MEM.match(ops[1]).group(2)]
                    elif line.startswith("csrw"):
                        need = [ops[1]]
                    else:
                        need = [o for o in ops if o in harden.ABI]
                    for r in need:
                        if r not in ("zero", "x0"):
                            self.assertIn(r, checked, f"{path.name}: {line}")
                if line and not line.startswith("."):
                    checked = set()
        self.assertGreater(seen, 200)


class MemoryMap(unittest.TestCase):
    def test_firmware_and_simulator_agree(self):
        fw = (ROOT / "firmware/soc.h").read_text()
        core = (ROOT / "core/machine.h").read_text()

        def sim(name):
            return int(re.search(rf"\b{name} = (0x[0-9a-fA-F]+)", core).group(1), 16)

        def dev(name):
            return int(re.search(rf"#define {name} \D*?(?:REG32\()?(0x[0-9a-fA-F]+)", fw).group(1), 16)

        for a, b in [("ROM_BASE", "ROM_BASE"), ("ROM_SIZE", "ROM_SIZE"), ("RAM_BASE", "RAM_BASE"), ("RAM_SIZE", "RAM_SIZE"),
                     ("MTIME", "MTIME"), ("MTIMECMP", "MTIMECMP"), ("MTIMECMPH", "MTIMECMPH"), ("SENSORS_BASE", "SENS_Y"),
                     ("ACT_THROTTLE", "ACT_THROTTLE"), ("ACT_TORQUE", "ACT_TORQUE"), ("TLM_TX", "TLM_TX"),
                     ("WDT_KICK", "WDT_KICK"), ("WDT_MAGIC", "WDT_MAGIC"), ("SYS_CONFIG", "SYS_CONFIG"), ("SYS_NOTE", "SYS_NOTE")]:
            self.assertEqual(dev(a), sim(b), a)
        flag = int(re.search(r"#define CFG_ISOLATE (\d+)", fw).group(1))
        self.assertEqual(flag, int(re.search(r"CFG_ISOLATE = (\d+)", core).group(1)))


class CommandLine(unittest.TestCase):
    def run_cli(self, *args):
        return subprocess.run([BITFALL, *args], capture_output=True, text=True, timeout=120)

    def test_fly_succeeds_and_is_reproducible(self):
        a, b = self.run_cli("fly", "--seed", "4"), self.run_cli("fly", "--seed", "4")
        self.assertEqual(a.returncode, 0, a.stderr)
        self.assertIn("LANDED", a.stdout)
        self.assertEqual(a.stdout, b.stdout)

    def test_lost_vehicle_has_its_own_exit_code(self):
        r = self.run_cli("inject", "--config", "bare", "--target", "devices", "--bit", "60", "--at", "15")
        self.assertEqual(r.returncode, 3)
        self.assertIn("CRASHED", r.stdout)

    def test_bad_input_is_rejected_with_a_message(self):
        for args in (["warp"], ["fly", "--config", "magic"], ["fly", "--seed", "-1"], ["fly", "--seed", "abc"], ["fly", "--seed"],
                     ["fly", "--bogus"], ["inject", "--bit", "99999999"], ["inject", "--target", "engine"], ["inject", "--at", "nan"],
                     ["inject", "--config", "bare", "--target", "ecc-bits"], ["inject", "--at", "80"], ["campaign", "--n", "0"],
                     ["storm", "--flux", "1,,2"], ["storm", "--mbu", "1.5"], ["hotspots", "--config", "ecc"],
                     ["campaign", "--n", "1", "--json", "/nonexistent/x.json"]):
            r = self.run_cli(*args)
            self.assertEqual(r.returncode, 2, args)
            self.assertTrue(r.stderr.startswith("bitfall: "), args)
            self.assertNotIn("internal error", r.stderr)


if __name__ == "__main__":
    unittest.main()
