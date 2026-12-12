#!/usr/bin/env python3
"""Use the existing Stable dependency recipe; no nightly/release mutations."""
from pathlib import Path
import runpy

runpy.run_path(".github/fgs/prepare-builder.py")
p = Path("builder/build.sh")
s = p.read_text(encoding="utf-8")
anchor = "    cd ffmpeg\n"
assert s.count(anchor) == 1
s = s.replace(anchor, anchor + "    git fetch --depth=1 origin 0cad0744d7b8346c4100412f72cf338f814862d9\n"
              "    git checkout --detach 0cad0744d7b8346c4100412f72cf338f814862d9\n", 1)
p.write_text(s, encoding="utf-8")
patch = Path("builder/patches/ffmpeg/9.1.patch")
patch.write_bytes(patch.read_bytes() + Path(".github/fgs/rife-gpu-bridge.patch").read_bytes())
