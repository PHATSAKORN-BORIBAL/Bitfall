#!/usr/bin/env python3
"""Assemble dist/index.html: one file, no network needed except optional fonts."""
import base64
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def load(path):
    return json.loads((ROOT / path).read_text(encoding="utf-8"))


def main():
    out = Path(sys.argv[1])
    web = ROOT / "web"
    page = (web / "index.html").read_text(encoding="utf-8")
    data = {
        "campaign": load("results/campaign.json"),
        "storm": load("results/storm.json"),
        "stormBefore": load("results/history/storm-before.json"),
        "hotBefore": load("results/history/hotspots-before.json"),
        "hotAfter": load("results/history/hotspots-after.json"),
    }
    wasm = base64.b64encode((ROOT / "build/bitfall.wasm").read_bytes()).decode()
    parts = {
        "data": '"use strict";\nconst DATA = ' + json.dumps(data, separators=(",", ":")) + f';\nconst WASM_BASE64 = "{wasm}";',
        **{name: (web / name).read_text(encoding="utf-8") for name in ("style.css", "text.js", "sim.js", "app.js")},
    }
    for name, content in parts.items():
        marker = "/*{{" + name + "}}*/"
        if page.count(marker) != 1:
            sys.exit(f"build_web.py: marker {marker} must appear exactly once in web/index.html")
        if "</script" in content or "</style" in content:
            sys.exit(f"build_web.py: {name} contains a closing tag and cannot be inlined")
        page = page.replace(marker, content)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(page, encoding="utf-8")
    print(f"{out}: {len(page) / 1024:.0f} KiB")


if __name__ == "__main__":
    main()
