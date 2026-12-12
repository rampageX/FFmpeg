#!/usr/bin/env python3
"""Use upstream static Win64 recipe with official, unpatched FFmpeg and SVT."""
from pathlib import Path

root = Path("builder")
build = (root / "build.sh").read_text(encoding="utf-8")
assert "GIT_BRANCH_OVERRIDE" in build and "FFMPEG_REPO_OVERRIDE" in build
assert "git apply" not in build, "Unexpected patch injection in Stable builder"
assert not (root / "patches/ffmpeg").exists(), "Unexpected Stable FFmpeg patches"
vars_sh = root / "util/vars.sh"
v = vars_sh.read_text(encoding="utf-8")
old = 'REPO="${GITHUB_REPOSITORY:-ffmpeg-builds/ffmpeg-builds}"'
assert v.count(old) == 1, "FFmpeg-Builds image selector changed"
vars_sh.write_text(v.replace(old, 'REPO="ffmpeg-builds/ffmpeg-builds"', 1), encoding="utf-8")
svt = (root / "scripts.d/50-svtav1.sh").read_text(encoding="utf-8")
assert "https://github.com/AOMediaCodec/SVT-AV1.git" in svt, "Not official SVT-AV1"
assert "juliobbv-p" not in svt, "Unexpected SVT-AV1-HDR!"
print("Ready: unmodified official FFmpeg source, official SVT-AV1, static win64-gpl")
