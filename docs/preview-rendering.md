# Preview rendering and resolution

Native desktop video keeps the available Program, panorama or camera pixels.
`desktop_preview` in `configs/baseline.yaml` owns the dimension bounds,
interpolation and GPU storage budget. It is independent of archive and network
encoder geometry. The shipped bounds are 16384 per axis and 512 MiB per route.
The budget estimates aligned RGBA converter/output buffers plus two frame
sizes for the GL texture and mip levels. Producer/decoder surfaces are separate;
this is not a limit on the whole application's GPU memory.

With two output buffers, 7680×4320 fits unchanged. A 11052×1878 panorama also
fits unchanged. Larger pictures are reduced evenly, without upscaling, until
the dimensions and estimated storage fit. Native NVIDIA preview logs show both
source and texture dimensions as `HSTREAM_PREVIEW_RESOLUTION`. A small pane
still has fewer screen pixels, but maximizing no longer enlarges a 720p/900p
intermediate image.

The NVIDIA sink consumes NVMM RGBA, writes its GL texture through CUDA interop,
and draws with GPU mipmap filtering when the window is smaller than the texture.
The original texture level is used at 1:1 and when enlarging. Converter reduction
uses GPU Super sampling for strict reductions. Identity, enlargement and
rotated native conversion use bilinear, avoiding unsupported Super transforms. The AMD renderer imports VA DMABufs into GL,
converts to a preview-owned RGBA texture, and applies the same mipmap filtering.
Its bounded side branches use area averaging by default. Idle camera reduction
uses VA postprocessing before GL conversion, so a full-size RGBA intermediate
is not allocated when the configured preview is smaller. That reduction takes
its scale method from the configured interpolation where the VA element has the
property: GStreamer 1.24 gives it to every driver, 1.28 to Intel's iHD driver
alone, and an AMD GPU there reduces as its driver does by default. No
steady-state video
readback or CPU image conversion was added. Explicit diagnostic screenshots
still read back one bounded window image.

Main Program/Stitched/source tabs and Stitching Experiments use this path.
Idle original-camera previews retain native pixels too. Camera Experiments
uses the available panorama/archive height for its Program crop and the media's
own dimensions for Stitched. A previously scaled archive cannot restore missing
source detail. Highlights archive playback uses the native decoder dimensions;
authored Highlights reserves its six output buffers and four input conversion
buffers before choosing a preview size. AMD streaming previews account for the
configured VA output pool. These larger pools can require reduction sooner.

Saved stitching stills and editing thumbnails are separate, bounded image
workflows. Their existing size limits are unchanged. AMD Camera Experiments,
Highlights and browser hardware preview retain the qualification gaps described
in [amd-gpu.md](amd-gpu.md).

## Waiting for a picture

After half a second waiting for a picture, the preview shows a centered
spinner. A short gap leaves the picture alone. Pause, Stop and a completed
frame inspection clear the indicator. Qt's animation setting controls rotation.

`PreviewWait` in `NativePreviewSurface` uses the existing presentation time,
sample number or image callback where the player provides one. The external
GPU runners for the main window and Stitching Experiments announce the first
picture of a selection. The indicator there covers startup and pending
operations such as a route change. A silent stall after that first picture
has no per-frame signal. Processing speed and ETA cannot tell us when a
picture reached the window.

The indicator draws in its own widget and takes no mouse input. On a direct
X11 surface it sits above the renderer as a sibling. While visible it asks
X11 to preserve the covered pixels, so a new picture drawn underneath can
stay on screen after the indicator disappears. It never reads video pixels,
changes the render target or requests another frame.

## Low-memory Program previews

Program playback resolves the machine/session GPU memory profile before sizing desktop
preview routes. With the low profile, `desktop_preview.low_memory_max_gpu_bytes` caps
each route at 32 MiB, including its converter pool and renderer texture allowance.
A smaller explicit `max_gpu_bytes` still wins. Both NVIDIA and AMD use the shared
resolution calculation. Camera input dimensions, stitching, detection, calibration
and archive output dimensions remain unchanged; only the desktop display copy is
scaled on the GPU. The web transport has its own bounded output policy.

## Network outputs

Browser/WebRTC previews keep their own `web_preview` defaults: 1600×900,
30 fps and 8 Mbps. Native and browser admission cap them at 3840×2160, with
a separate 256 MiB allocation budget. Their GPU reduction now uses Super
sampling. Camera Experiments and Highlights fit the configured browser bounds
instead of imposing another 1280×720 intermediate. Desktop dimensions never
become encoder dimensions. RTSP, RTMP and archive outputs retain their existing
route settings and encoder capability checks. Overlay reference dimensions
remain independent of desktop texture density.

## Validation

On an RTX 5090, three paired 40-second recorded-video runs used the same private
copy of `caha-empire`, its 11052×1878 calibration and the Stitched channel in a
1600×900 window. Detection, tracking, telemetry and audio were disabled to isolate
decode, stitching and preview. The median final reported average was 164.81 fps
before and 164.14 fps after (0.4% lower). These are unpaced runs; they do not
establish identical performance for every inference model or concurrent job.

The synthetic GPU benchmark compares the former nearest-sampled 1600×900
intermediate with a native 7680×4320 texture at 1600×900 and 3840×2160 windows.
Three 1800-frame runs at the smaller window took a median 0.566 ms/frame before
and 0.752 ms/frame after (0.186 ms more). This saturated renderer comparison is
separate from the recorded-pipeline measurement above. Timing at the 4K window
varied more, so it is used as a pixel-quality check rather than a throughput claim.
A one-pixel checkerboard becomes uniform gray under reduction instead of aliasing;
the 1:1 check retains the original checkerboard. Repeated and cross-chapter seeks
of an 8K 10-bit HEVC camera also match software-decoded reference pixels.
Nsight Systems recorded one 132.71 MB fixture upload and no CUDA device-to-host
copies; preview texture writes stayed on the GPU. Diagnostic GL screenshot
readback is outside the steady-state measurements.

Reproduce the isolated check with
`//src/apps/apps-common:preview_quality_benchmark` and arguments
`native 7680 4320 1600 /tmp/native.ppm` or
`legacy 7680 4320 1600 /tmp/legacy.ppm`, on an X11 display with GPU interop.
The native policy, encoder bounds, browser route admission, CUDA renderer and
VA/GL import tests cover the independent limits and GPU paths. x86_64, native
Jetson Qt/CLI and ROCm Qt/CLI builds are checked separately. Jetson runtime and
AMD end-to-end throughput are not inferred from the NVIDIA measurements.

On `ripper`, VA NV12/P010 texture import/filtering and Program sink lifecycle
tests pass. The idle-camera container test cannot establish its preroll timeline
in the headless Xvfb/surfaceless setup; the unchanged baseline fails identically.
A real AMD desktop session remains necessary for that UI playback check.
