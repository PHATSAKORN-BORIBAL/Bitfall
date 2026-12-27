#!/usr/bin/env python3
"""Turn results/*.json into the tables and figures used by the README.

Tables are written between <!-- begin:NAME --> and <!-- end:NAME --> markers, so
no measured number in the documentation is typed by hand. Figures need
matplotlib; tables do not.
"""
import json
import math
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
LABEL = {"bare": "No protection", "watchdog": "Watchdog", "isolated": "Watchdog + isolated tasks", "ecc": "ECC memory",
         "shadow": "Shadow registers", "hardened": "ECC + shadow registers", "lockstep": "ECC + lockstep cores"}
LABEL_TH = {"bare": "ไม่มีการป้องกัน", "watchdog": "วอตช์ด็อก", "isolated": "วอตช์ด็อก + แยกงาน", "ecc": "หน่วยความจำ ECC",
            "shadow": "รีจิสเตอร์เงา", "hardened": "ECC + รีจิสเตอร์เงา", "lockstep": "ECC + ซีพียูคู่ตรวจกัน"}
MEMORY, PROCESSOR = ("ram", "ecc-bits"), ("regfile", "pipeline", "csr", "pc")


def load(name):
    return json.loads((ROOT / "results" / name).read_text(encoding="utf-8"))


def critical(report, targets, key):
    """Critical bits and 95% half-width over a set of targets."""
    z, bits, var = 1.959964, 0.0, 0.0
    for t in report["targets"]:
        if t["target"] not in targets:
            continue
        n, p, scale = t["n"], t[key] / t["n"], t["weight"] * t["bits"]
        half = z / (1 + z * z / n) * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n))
        bits += p * scale
        var += (half * scale) ** 2
    return bits, math.sqrt(var)


def cell(value):
    bits, err = value
    if bits == 0:
        return f"0 (< {math.ceil(2 * err):,})"          # nothing observed: upper bound only
    return f"{bits:,.{1 if bits < 10 else 0}f} ± {math.ceil(err):,}"


def table(head, rows):
    return "\n".join(["| " + " | ".join(head) + " |", "|" + "---|" * len(head), *("| " + " | ".join(r) + " |" for r in rows)])


def cost_table(label, head):
    everything = MEMORY + PROCESSOR + ("devices",)
    return table(head, [[label[r["name"]], cell(critical(r, everything, "lost")), cell(critical(r, MEMORY, "silent")),
                         cell(critical(r, PROCESSOR, "silent")), f"{100 * r['cpu_load']:.0f}%"] for r in load("campaign.json")])


def storm_table(label, head, source="storm.json"):
    rows = load(source)
    bare_bits, seconds = 133104, 24.8
    out = []
    for name in LABEL:
        mine = {r["flux"]: r for r in rows if r["name"] == name}
        if not mine:
            continue
        out.append([label[name]] + [f"{100 * mine[f]['landed'] / mine[f]['runs']:g}%" for f in sorted(mine)])
    flux = sorted({r["flux"] for r in rows})
    return table([head] + [f"{f * bare_bits / 1e6 * seconds:,.0f}" for f in flux], out)


def double_table():
    rows = []
    for r in load("campaign-double.json"):
        ram = next(t for t in r["targets"] if t["target"] == "ram")
        rows.append([LABEL[r["name"]], cell(critical(r, MEMORY + PROCESSOR + ("devices",), "lost")),
                     f"{100 * ram['weight'] * ram['recovered'] / ram['n']:.1f}%", f"{100 * ram['weight'] * ram['silent'] / ram['n']:.1f}%",
                     f"{100 * ram['weight'] * ram['lost'] / ram['n']:.2f}%"])
    return table(["Computer", "Loses vehicle (critical bits)", "SRAM pair: recovered", "SRAM pair: silent", "SRAM pair: lost"], rows)


def bench_table():
    b = load("bench.json")
    steps = [("naive", "Reset to touchdown, every time"), ("fork", "+ start from the snapshot before the fault"),
             ("converge", "+ stop when the state is identical again"), ("liveness", "+ ignore state that is provably dead"),
             ("prune", "+ skip memory faults with a known answer")]
    base = b["engine_naive_mcycles"]
    return table(["Engine", "Cycles simulated", "Time", "Less work"],
                 [[what, f"{b[f'engine_{k}_mcycles']:,.0f} M", f"{b[f'engine_{k}_s']:.1f} s", f"{base / b[f'engine_{k}_mcycles']:.1f}x"]
                  for k, what in steps])


def speed_table():
    b = load("bench.json")
    return table(["Profile", "Simulated cycles per second", "One 25 s mission"],
                 [[LABEL[k], f"{b[k + '_mcycles_per_s']:.0f} M", f"{b[k + '_mission_ms']:.0f} ms"] for k in ("bare", "hardened", "lockstep")])


def hot_table():
    before, after = ({d["symbol"]: d for d in load(f"history/hotspots-{x}.json")} for x in ("before", "after"))
    names = sorted((n for n in before if before[n]["lost"] > 0), key=lambda n: -before[n]["lost"])
    rows = [[f"`{n}`", f"{before[n]['lost']:.0f}", f"{after.get(n, {'lost': 0})['lost']:.0f}"] for n in names]
    rows.append(["**all SRAM**", f"**{sum(d['lost'] for d in before.values()):.0f}**", f"**{sum(d['lost'] for d in after.values()):.0f}**"])
    return table(["Variable", "Fatal bits before", "After"], rows)


def fill(path, blocks):
    text = path.read_text(encoding="utf-8")
    for name, body in blocks.items():
        pattern = re.compile(rf"(<!-- begin:{name} -->\n).*?(<!-- end:{name} -->)", re.S)
        text = pattern.sub(lambda m, b=body: m.group(1) + b + "\n" + m.group(2), text)
    path.write_text(text, encoding="utf-8")


def figures():
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    plt.rcParams.update({"font.size": 11, "axes.spines.top": False, "axes.spines.right": False, "axes.edgecolor": "#c3cbf0",
                         "text.color": "#0b1033", "axes.labelcolor": "#4d5476", "xtick.color": "#4d5476", "ytick.color": "#4d5476"})
    fig, ax = plt.subplots(figsize=(9, 4.4), dpi=160)
    now, before = load("storm.json"), load("history/storm-before.json")
    ends = []
    for rows, name, note, ink in ((now, "bare", "", "#ec4647"), (before, "watchdog", ", before the fix", "#257de0"),
                                  (now, "watchdog", "", "#d18b00"), (now, "hardened", "", "#6a4ce2"), (now, "lockstep", "", "#009077")):
        mine = sorted((r for r in rows if r["name"] == name), key=lambda r: r["flux"])
        x = [r["flux"] * 0.133104 * 24.8 for r in mine]
        y = [100 * r["landed"] / r["runs"] for r in mine]
        ax.fill_between(x, [100 * r["lo"] for r in mine], [100 * r["hi"] for r in mine], color=ink, alpha=0.12, lw=0)
        ax.plot(x, y, color=ink, lw=2, marker="o", ms=5.5, mec="white", mew=1.2)
        ends.append([y[-1], LABEL[name] + note, ink, x[-1]])
    ends.sort()
    at = -100
    for y, text, ink, x in ends:
        at = max(y, at + 6.5)
        ax.annotate(text, (x, y), xytext=(x * 1.35, at), va="center", annotation_clip=False,
                    arrowprops={"arrowstyle": "-", "color": ink, "lw": 1.2, "shrinkB": 5})
    ax.set_xscale("log")
    ax.set_ylim(-2, 103)
    ax.yaxis.set_major_formatter(lambda v, _: f"{v:.0f}%")
    ax.grid(axis="y", color="#e2e6f7")
    ax.set_xlabel("Average bit flips per flight in the unprotected computer (log scale)")
    ax.set_title("Missions that land safely, 200 flights per point, 95% bands", loc="left", fontsize=12, fontweight="bold")
    fig.subplots_adjust(left=0.07, right=0.76, bottom=0.14, top=0.9)
    out = ROOT / "docs" / "img"
    out.mkdir(exist_ok=True)
    fig.savefig(out / "storm.png")
    plt.close(fig)


def main():
    en, th = ROOT / "README.md", ROOT / "README.th.md"
    fill(en, {"cost": cost_table(LABEL, ["Computer", "Loses the vehicle", "Silent error from memory", "Silent error from processor", "Processor load"]),
              "hot": hot_table()})
    fill(th, {"cost": cost_table(LABEL_TH, ["คอมพิวเตอร์", "เสียยาน", "ผิดเงียบจากหน่วยความจำ", "ผิดเงียบจากซีพียู", "ภาระซีพียู"]),
              "hot": hot_table()})
    fill(ROOT / "docs/PERFORMANCE.md", {"engine": bench_table(), "speed": speed_table()})
    fill(ROOT / "docs/RESULTS.md", {"cost": cost_table(LABEL, ["Computer", "Loses the vehicle", "Silent error from memory", "Silent error from processor", "Processor load"]),
                                    "storm": storm_table(LABEL, "Bit flips per flight"), "double": double_table(), "hot": hot_table(),
                                    "stormold": storm_table(LABEL, "Bit flips per flight", "history/storm-before.json")})
    if "--no-figures" not in sys.argv:
        figures()
    print("documentation tables and figures updated")


if __name__ == "__main__":
    main()
