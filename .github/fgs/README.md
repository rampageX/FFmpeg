# FGS FFmpeg Windows x64 static builds

This fork builds portable **static Windows x64** FFmpeg from official FFmpeg source, **Stable** is unpatched official FFmpeg with official SVT-AV1. **Master/Nightly** carries all FGS-specific patches and the SVT-AV1-Tritium fork so FGS can obtain both programs from our own Releases. No FFmpeg DLL package.

## Upstream static build foundation

- The build and dependency recipe is pinned to [FFmpeg-Builds/FFmpeg-Builds](https://github.com/FFmpeg-Builds/FFmpeg-Builds) commit `7f2a6b1050d302144de8366afa37a75e46f326aa`.
- **Stable:** original `FFmpeg-Builds/FFmpeg-Builds` static MinGW image and pinned builder, with official `AOMediaCodec/SVT-AV1`. This recipe is unchanged.
- **Master/Nightly:** pinned QuickFatHedgehog builder and dependency image, with a freshly rebuilt static library from [Uranite/svt-av1-tritium](https://github.com/Uranite/svt-av1-tritium) commit `df7cd89cfcf558b6be953a1df2b68dbed2b64fb3`. The existing HDR parameters plus Tritium-specific parameters and encoder banner are verified with actual 10-bit encodes. The optional GPL motion-compensated denoiser is disabled for the initial migration; standalone EncApp/FFMS2 are not built.
- `.github/fgs/prepare-builder.py` remains the Stable adaptation. `.github/fgs/prepare-master-hdr.py` requires the host-copy, overlay-timebase, RIFE/HDR filter and Vulkan/CUDA context patches in the Master builder; an absent or rejected patch fails the build. Dependency Docker images are reused; Master rebuilds only the SVT library in a derived image before compiling FFmpeg.
- Master uses official FFmpeg `master`; Stable uses official `release/9.1`.
- Stable retains upstream version identification and standard builder date suffix; no source patch or FGS version override. Master retains the upstream `N-...` identifier.
- Master alone applies `host-image-copy.patch` (opt-in `disable_host_image_copy=1`), `overlay-vulkan-timebase.patch`, `rife-gpu-bridge.patch` (`rife_gpu`, `fgs_hdr_static`), and `vulkan-cuda-context.patch`. These stay separate and can be removed independently when equivalent upstream functionality exists.

## Build and checks

Open **Actions > FGS FFmpeg Static Windows x64 > Run workflow** for a manual build. Build jobs run after recipe changes or daily at 03:17 UTC, pulling current official `master` and `release/9.1` source. When **both** scheduled or master recipe-push builds pass, a new `nightly-YYYYMMDD` GitHub prerelease is published with the two Windows x64 static ZIPs; failed builds never publish. Re-running the same day never overwrites an existing Nightly. Formal `fgs-YYYY.MM.DD`, `fgs-YYYY.MM.DD-hdr` or `fgs-YYYY.MM.DD-tritium` releases are separate from Nightly; the original release is not overwritten. No upstream force-sync is performed on the fork's `master`.

Build host is Linux because the established FFmpeg-Builds toolchain **cross-compiles Windows binaries**. Only Windows executable files are released. This is an FFmpeg build workflow, not an FGS application Release or BAT packager.

CI fails if the patch does not apply, if FFmpeg/FFprobe are absent, if the Windows binary imports third-party runtime DLLs, or if Wine enumeration cannot find required fruc_vulkan, libplacebo, CUDA/BWDIF, NVENC and libx264/x265 encoders. Master also must pass the actual SVT-AV1-Tritium 10-bit fork encode probes; Stable stays on official SVT-AV1.

Target RTX 4080 hardware validation is required before accepting the new special FFmpeg. The standard Stable build must not be used for FGS-only filters or device options unless upstream provides equivalent capabilities.

RIFE candidate validation does not publish. The accepted RTX 4080 special build uses fork commit `c04e024ef68acfef6d07b18f76cfff335e28beed`, upstream FFmpeg `38a0c7b67e85eddfc54a353e8f23dbcdaabd1803`, CI [48937095489](https://github.com/rampageX/FFmpeg/actions/runs/48937095489) and [artifact 16600289499](https://github.com/rampageX/FFmpeg/actions/runs/48937095489/artifacts/16600289499) (outer ZIP SHA256 `8f5851ad88387cc9143ccc83d78520838ce0d2035d79d33da14a2b4b7b0b50f9`). FGS v5.3.0 RTX 4080 acceptance uses this exact binary. Later moving-upstream Master/Nightly builds must pass CI but are not automatically hardware-qualified. T600/SM75 remains unqualified for RIFE.

## Accepted SVT-AV1-HDR Master baseline (2026-11-22)

- Build recipe commit: `0c3cf873039d29c95fc4445fa37aa0f1567349e4`.
- Windows x64 CI: [run 45021608480](https://github.com/rampageX/FFmpeg/actions/runs/45021608480), both Stable and Master passed.
- Master SVT-AV1-HDR actual two-frame 10-bit encoder check passed, and user confirmed FGS integration on their system.
- The immutable accepted-build release is `fgs-2026.11.22-hdr`; its two static ZIPs come from the validated CI run. Old `fgs-2026.11.22` remains available.
- This historical release is unchanged. Current Nightly builds are moving-upstream candidates and may differ from this accepted baseline.

## Accepted SVT-AV1-Tritium Master baseline (2026-12-20)

- Build recipe commit: `a99f13f67fbda174d1e38c528beb7493aa9a23a1`.
- CI: [run 50582702141](https://github.com/rampageX/FFmpeg/actions/runs/50582702141), both channels passed; user confirmed FGS acceptance.
- Formal release: `fgs-2026.12.20-tritium`, populated from these exact artifacts; previous releases remain unchanged.
