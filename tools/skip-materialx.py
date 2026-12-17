#!/usr/bin/env python3
"""h4ck does not use MaterialX. Drop Kit's prompt to enable it."""

from pathlib import Path

NEEDLE = 'carb.log_warn("Enable omni.materialx.libs extension to use MaterialX")'
ROOT = Path(__file__).resolve().parents[1] / "_build/linux-x86_64/release/extscache"

for path in ROOT.glob("omni.usd.config-*/omni/usd_config/extension.py"):
    text = path.read_text()
    if NEEDLE not in text:
        continue
    path.write_text(text.replace(NEEDLE, "pass", 1))
