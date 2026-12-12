# RIFE GPU filter candidate (not Stable)

FFmpeg fork test branch. P04-D's historical Stable 9.1 compile baseline was
0cad0744d7b8346c4100412f72cf338f814862d9. E/F moves all custom code to Master:
fixed candidate upstream 38a0c7b67e85eddfc54a353e8f23dbcdaabd1803, pinned SVT-AV1-HDR dependency,
host-image-copy.patch, overlay-vulkan-timebase.patch and rife-gpu-bridge.patch.
Stable is unpatched with official SVT. The Windows compile contract gates
the unified Master full-static candidate; no release or publish on this branch.

rife_gpu=fps=60000/1001 accepts CUDA or Vulkan hardware frames backed by
NV12/P010; output uses the same hardware context. Vulkan derives CUDA from
the source device UUID and uses the existing FFmpeg hardware transfers.
A task-specific FGS_RIFE_GPU_BRIDGE absolute DLL path loads the FGS-side
bridge. The bridge creates same-adapter private CUDA-registered D3D11
planes and keyed-mutex shared planes, uses GPU completion and ordered
lease release, and launches the supervised RIFE worker. Named pipes
carry control metadata and resource handles only.

Vulkan uses exportable separate-plane images (disable_multiplane=1);
the actual device, format and transfer caps must pass. Dynamic HDR
metadata is rejected, static frame side data is retained. CFR output is
scheduled on actual monotonic source PTS with a drained final interval.
No software pixel fallback. The Windows build contract is not a physical
GPU transfer/quality test. FGS repository: test/rife-integration.

## P04-F Vulkan/CUDA context ownership
The real F01 graph uploads decoded CUDA frames to Vulkan, then the RIFE filter
derives a different CUDA context from the same adapter. Reusing the first
context's imported CUDA semaphore/memory in the second context is invalid.
Master-only vulkan-cuda-context.patch keys external imports by CUDA context,
checks adapter UUID, retains the owning device, and destroys imported resources
in their owner context after the Vulkan timeline has completed. The existing
timeline fence values and Vulkan/ CUDA GPU transfers remain intact. Stable
does not apply this patch. Physical mixed-context round-trip is verified by
the F01/F02/F03 hardware acceptance, not by a compile-only CI.
