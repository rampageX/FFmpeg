#!/usr/bin/env python3
"""Use the production Master/HDR recipe with a frozen upstream source for acceptance."""
from pathlib import Path
import runpy

runpy.run_path(".github/fgs/prepare-master-hdr.py")
p = Path("builder/build.sh")
s = p.read_text(encoding="utf-8")
anchor = "    cd ffmpeg\n"
assert s.count(anchor) == 1
s = s.replace(anchor, anchor + "    git fetch --depth=1 origin 38a0c7b67e85eddfc54a353e8f23dbcdaabd1803\n"
              "    git checkout --detach 38a0c7b67e85eddfc54a353e8f23dbcdaabd1803\n"
              "    test \"\\$(git rev-parse HEAD)\" = 38a0c7b67e85eddfc54a353e8f23dbcdaabd1803\n", 1)
p.write_text(s, encoding="utf-8")
