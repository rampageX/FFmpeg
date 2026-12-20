# FGS FFmpeg Windows x64 · Stable 9.1 + Master SVT-AV1-Tritium

This release publishes the user-accepted Tritium Master build and its matching official Stable build, independently of the daily Nightly prereleases. Previous releases are preserved.

- **Stable:** unpatched official FFmpeg `release/9.1` and stock SVT-AV1. No FGS patches or Tritium changes.
- **Master:** official FFmpeg `master` with [SVT-AV1-Tritium](https://github.com/Uranite/svt-av1-tritium), pinned at `df7cd89cfcf558b6be953a1df2b68dbed2b64fb3` and rebuilt as a static library using the existing QuickFatHedgehog toolchain.
- **Master-only FGS patches:** Vulkan/CUDA host-image-copy workaround (`disable_host_image_copy=1`), overlay Vulkan timebase, RIFE GPU bridge and static HDR filter (`rife_gpu`, `fgs_hdr_static`), Vulkan/CUDA context fixes.
- **Included:** Windows x64 static `ffmpeg.exe` and `ffprobe.exe`, FRUC Vulkan, libplacebo, CUDA/Vulkan, NVENC, libx264/libx265.
- **Tritium:** supports the existing HDR and film-grain tuning path; additional options include Daala, automatic grain analysis, grain seed/multiplier, scene detection, auto-tiling and low-memory mode. The optional GPL motion-compensated denoiser (`mc-denoise`) is not compiled in. Standalone EncApp and FFMS2 are not included.
- **Validation:** both channels passed CI, including PE/static DLL-import checks, Wine capability enumeration and actual Master 10-bit encoding probes using the existing HDR parameters and Tritium-specific PQ parameters. The user confirmed the Master build works in FGS. CI capability enumeration does not itself constitute GPU hardware testing.
- **Exact accepted artifacts:** [CI run 50582702141](https://github.com/rampageX/FFmpeg/actions/runs/50582702141), recipe commit `a99f13f67fbda174d1e38c528beb7493aa9a23a1`. Both ZIPs are downloaded from that run and verified by SHA-256 and archive integrity before publication.
- **FGS:** use the Master binary for Tritium and FGS-specific features. Stable remains the official fallback and does not contain the FGS-only filters or Tritium-specific options.

Daily Nightly prereleases continue to track official FFmpeg source and do not replace this fixed release.
