# Dynamic One-Pass Stitching Plan

## Status

Implemented and verified with the cleaned `chicago-4` one-pass FAKE-sink repro. The one-pass path now defers `hmstitcher` output pool allocation until the generated canvas size is known.

## Problem

Before this change, one-pass stitching started the pipeline before stitching control masks existed. Because `videoprep` negotiated fixed output caps and allocated its output pool before the first batch reached `hmstitcher`, the configurator guessed an initial stitched output surface size from the input videos. That guess could be too small, causing `FAILED_PRECONDITION: Output surface is smaller than expected stitched canvas`, or too large, causing unnecessary CUDA memory pressure.

## Goal

Remove the guessed one-pass `hmstitcher` dimensions. Let the first input batch drive stitching analysis, discover the real canvas size, then publish fixed output caps and allocate output buffers with the actual canvas dimensions before emitting stitched frames downstream.

## Implementation Steps

1. Add an algorithm hook in the `videoprep` custom algorithm base that runs before acquiring an output buffer. The hook can inspect the input batch and request a runtime output size.
2. Implement the hook for `hmstitcher` one-pass mode. On the first unconfigured batch, run orientation and stitching configuration from the input surfaces, reload control masks, and return the actual canvas width and height.
3. Add lazy output-pool creation/reconfiguration in `CustomAlgorithmBase`. If the negotiated size changes before output is pushed, build fixed output caps for the new size, push a CAPS event downstream, and create/recreate the NvBufSurface buffer pool with those caps.
4. Change `videoprep` caps negotiation so one-pass `hmstitcher` can start without fixed output dimensions from YAML. The initial caps query can advertise a range, but the first real CAPS event pushed with buffers must be fixed to the generated canvas size.
5. Audit downstream components (`ds-fieldmask`, `ds-playtracker`, `hmplaycropper`, sinks) for cached dimensions or scratch allocations that assume the initial caps are final. Move any such allocations to `set_caps` or make them reallocate on caps changes.
6. Remove the configurator one-pass fallback dimensions and update `AGENTS.md` once the dynamic path is verified.

## Projection-aware calibration

Fresh calibration defaults to NONA (`stitching.mapping_backend: nona`) and General Panini
(`stitching.projection: general-panini`), with `stitching.run_autooptimizer: true` for NONA's required alignment pass.
It selects the backend and projection before mapping TIFF generation. With
`nona`, Hugin optimizes the camera alignment and converts the unpublished PTO directly to the selected output
projection. One mapping phase then writes both camera remap sets, the seam and the panorama still:
`stitching/PanoramaRender` in the calibration process, or `nona` and one `enblend` run where that renderer does not
apply ([Map artifacts and their two renderers](#map-artifacts-and-their-two-renderers)). The existing bounds-safety
logic may rerender that same selected projection at a smaller scale when TIFF placement rounding exceeds the canvas; it
does not create or consume an intermediate stitched video frame. The normal downstream rink inference therefore sees
the final projected stitch; calibration no longer creates an ordinary panorama for a separate first rink detection or
performs a second projection/remap/stitch stage.

On the `nona` and `enblend` path, enblend's TIFF seam is normalized to the runtime mapping canvas before publication.
TIFF position rationals can read back just below an integer pixel, so the runtime's truncated canvas can be one pixel
smaller than enblend's rounded canvas. Normalization clips at most one excess right/bottom mask pixel and preserves
every retained pixel; larger excesses and invalid offsets still fail. This is separate from an enblend execution
failure and does not need a multiblend or hard-seam fallback. The same normalization serves NVIDIA, AMD, desktop and
native web calibration. `PanoramaRender` writes integer placements and a seam the size of the canvas, so the same check
finds nothing to clip there.

### Map artifacts and their two renderers

A NONA-backend generation publishes, for camera `N` of 0 and 1:

| File | Content |
| --- | --- |
| `mapping_000N_x.tif`, `mapping_000N_y.tif` | One 16-bit sample a pixel: the source column and row that pixel copies, 65535 where the camera does not cover it. |
| `mapping_000N.tif` | The camera's still through those maps, RGBA in the still's depth. Its TIFF position and resolution tags place the camera in the panorama, and they are what calibration and the stitcher read; only `enblend` reads its pixels. |
| `seam_file.png` | 8-bit, the size of the canvas, the union of the two placements: 0 where camera 0 is used and 255 where camera 1 is. |
| `panorama.tif` | The blended still on that canvas, RGBA. Nothing at run time reads it; it is the picture a person checks a calibration with. |

`stitching/PanoramaRender` renders all of them in one pass, and it is the renderer a calibration uses unless told
otherwise; `docs/calibration-wall-time.md` holds its timings. It takes the geometry from Hugin: `pano_trafo -r`
evaluates the project's panorama-to-image transform at a grid of panorama pixels, 16 apart on an 8K canvas and closer
on a small one, a cubic interpolates between the nodes in double precision, and the coordinate is rounded half up and
kept when it is a source pixel, which is nona's rule. Against `nona` on the two 8K projects in
`docs/calibration-wall-time.md`, 10 to 24 coordinates in 22 to 48 million differ in each map, all by one pixel, and the
covered pixels are the same set. Its files are uncompressed classic TIFFs with a resolution of one pixel a unit, so a
placement reads back as the exact integer; `nona` writes the remap as BigTIFF with its position in inches at 150 pixels
an inch, 38.9067 for pixel 5836.

The eight files are written at once, on threads of their own, except the seam: `seam_file.png` is written when the six
mapping files are complete and synced. HockeyMON's Python blender takes a `mapping_000N.tif` newer than the seam for a
stale seam and builds its own, and written side by side the seam could come out a few milliseconds older. `nona` and
`enblend` give the same order because `enblend` runs last.

Two things differ from `nona` by design:

- A camera's placement is the bounding box of the pixels it maps. `nona` places a camera by its own estimate of the
  image's outline, which can include columns no pixel maps, so the same project can give a different canvas:
  16526x5418 at +598 where `nona` gave 16673x5418 at +592, with identical maps where both have pixels. A crop that
  both cameras fill gives the same canvas. `nona`'s estimate can also leave out pixels the transform puts inside the
  source image, which the renderer maps: 5 pixels of one camera in one of four reduced, rotated projects of the
  reference pair, and none on the two 8K projects. A pixel the renderer maps outside `nona`'s rectangle is therefore
  no defect; one that differs inside it would be.
- The panorama holds the cameras' pixels as recorded. `nona` multiplies each camera by its EXIF exposure difference
  (0.978 and 1.021 on the reference pair) before `enblend` sees it; the live stitcher applies no per-camera exposure,
  and neither does the renderer. Within about 500 pixels of the seam it blends the cameras' low-frequency difference,
  and detail finer than that cross-fades over 4 pixels each side; everywhere else the panorama is a copy of the camera
  pixels, as the live picture is beyond the 2048 pixels hm-cupano's blend reaches. On the cropped reference project
  83.9% of the panorama's pixels equal the live stitcher's picture of the same maps and seam; enblend's panorama had
  2.0%.

The seam runs once from the top of the canvas to the bottom, through the columns both placements share, along the
smallest difference between the two stills after a per-channel gain is taken out for the comparison only. A pixel one
camera alone covers keeps that camera whichever side of the seam it is on.

That path spends as few rows outside the overlap as it can, so it enters the overlap at its first row and leaves at its
last. Nothing draws it to the point of that row where the two cameras' outlines cross. Where the canvas cuts the
overlap there is no such point to reach, and where the outlines cross steeply the row is that point to within a few
pixels. Where one camera's edge runs nearly level into the crossing the row is long and the path ends somewhere along
it. Where the overlap ends inside the canvas somewhere else, as in a view rolled far against the cameras or with one
camera above the other, it ends far from the crossing. From the end of the path the camera boundary runs along one
camera's image edge to the crossing, and on an image edge the other camera has no pixel to blend with, in
`panorama.tif` or in the live stitcher: what the two cameras show differently stays a step along a straight line.

The renderer counts that on the finished seam: of all changes of camera between two neighbouring covered pixels, those
where one of the two has a single camera, and that camera alone for 16 pixels from there (twice the seam search's
block; a thinner strip, which outlines crossing at a shallow angle leave, is not counted). A project with more than 16
of them (`kMaximumSeamEdgePixels`), or with more than 2% of its boundary (`kMaximumSeamEdgePercent`), is declined. The
share is the smaller of the two where the boundary has fewer than 800 pixels.

The pixel bound was chosen, and the share kept, from renders of the reference pair, each view framed as a calibration
frames it (`pano_modify --rotate=Y,P,R --fov=AUTO --canvas=AUTO`, or `--canvas=N%` for a smaller canvas) and rendered
with `panorama-render`:

- The views that ship have 0 to 4 such pixels at full size: 4 in 7949 for the default project of a new game, 0 in 5457
  for the saved, cropped calibration, 0 to 2 for the baseline rink profiles and 1 for the reference leveling
  (0, -34, 4.3). Over 208 renders of them at canvas sizes from 6.25% of full size up, 202 have 6 or fewer, and the two
  largest have 12 and 13: the first baseline rink profile at 20% and at 10%. All 208 render.
- The rolled views looked at have them in one run at a tip of the overlap. Seen at twice full size, runs of 107 and
  150 pixels, the default view rolled by 7 and by 7.5 degrees, cut a post off along a straight line; runs of 36, 56
  and 77 pixels across a beam show a small step; runs of 11 to 44 pixels where the picture is plain, and of 15 and 20
  across the beam, show at most a faint one. Whether a run shows depends on what it crosses, so the bound is on its
  length.
- 86 rotated views, most of them rolled by 3 to 10 degrees at pitches from 0 to -34:

  | Canvas | Rendered with the share alone | Rendered now | On an image edge where it renders | Where it no longer does |
  | --- | ---: | ---: | --- | --- |
  | Full size | 58 | 33 | 0 to 16 | 20 to 264 |
  | 50% | 52 | 35 | 0 to 13 | 18 to 122 |
  | 25% | 49 | 32 | 0 to 15 | 21 to 52 |
  | 12.5% | 44 | 40 | 0 to 13 | 24 to 31 |
  | 6.25% | 54 | 54 | 0 to 14 | |
  | 3.125% | 42 | 42 | 0 to 7 | |

  At 3.125% the share alone declines 28 of them, with 6 to 16 such pixels in 230 to 405. From 6.25% up every view the
  share declines has more than 16.

The count is a property of where the path happens to end, so it is not the same at every canvas size and near-identical
views land on either side of the bounds. The default view rolled by 7.5 degrees has 153 such pixels at full size, 94 at
50%, 28 at 25% and 68 at 12.5%. At full size the (0, -34) leveling has 3 rolled by 7.3 degrees, 50 by 7.4, 264 by 7.65
and 3 by 7.7. A small roll is not exempt: at full size the default view has 1 rolled by 3 degrees, 25 by 4, 1 by 5 and
46 by 5.5, so the rolls by 4 and by 5.5 degrees are declined. A declined view costs the time of `nona` and `enblend`,
not the picture. Drawing the path to the crossing of the two outlines would let these views render in process. That is a
change to the seam search, and it is not made here.

The seam goes down the overlap once, so the box around its label changes is narrow: 497 of 12050 columns on the cropped
reference project, where enblend's seam with its detours and stray labels gave 6604. hm-cupano's
`stitching.minimize_blend`, off in the baseline, blends only inside that box plus 128 pixels. It applies only to a
canvas the cameras cover completely outside the box; on the reference canvases, which have uncovered pixels, the
stitcher's picture is byte-identical with the option on and off. `docs/calibration-wall-time.md` has the measurements
for a canvas where it applies.

The renderer declines a project instead of approximating it: one with masks, source crops or a disabled image, two
cameras whose placements do not overlap or are not side by side, a seam that would follow an image edge as above, a
project whose canvas is wider or taller than 2^30 or whose crop needs more than 2,097,152 grid nodes a camera, a camera
whose image covers more than 268,435,456 panorama pixels, a placement or canvas the validators below would refuse (more
than 65,536 pixels a side or 268,435,456 pixels, or 2 GiB less 1 MiB uncompressed), and any transform whose
interpolation is more than 0.02 source pixels off where the renderer measures it. All but two of these are found before
a file exists. A still that does not decode and the seam's image edges are found once the first mapping files are being
written, and what was written is removed: a declined render leaves none of the eight files. The renderer measures the
interpolation on the grid itself and at 4096 sampled pixels, the coverage boundary and the cells next to a region Hugin
cannot transform, each evaluated exactly. The 0.02 is the limit of those measurements, not what the reference projects
reach, and not a bound on every pixel: where the slope of the transform jumps between two grid nodes the interpolation
can be 1.5 times the nodes' residual off, 0.03 pixels in a project that passes, unless a sampled pixel lies there. A
project accepted near the limit could differ from `nona` in a few percent of its coordinates, each still by one pixel.
On the reference rig the interpolation check excludes rectilinear, orthographic, Thoby, Albers conic, biplane and
triplane; the sixteen other projections the UI offers render in process at a 3840-pixel output width.

The size of a project's crop is not a reason to decline. The crop is the whole canvas when a project has none, and an
automatic canvas is larger than what the cameras cover. The maps are sized by each camera's coverage; only the grid
grows with the crop, up to the node bound, which is the 16-pixel grid of about 536 million pixels. The reference rig
leveled at (0, -34, 4.3) with an automatic field of view and canvas, a leveled view without a crop, asks for
22421x15219 and publishes 21471x11612; stereographic at full size asks for 17756x17753 and its cameras cover
15867x7863. Both render in process, and `docs/calibration-wall-time.md` compares them with `nona`.

For a declined project calibration prints `Native stitch render declined (reason); rendering with nona and enblend` and
runs the two tools: `nona` as one process a camera, which halves its time, and `enblend` with `OMP_WAIT_POLICY=passive`
unless the process was started with a policy of its own, because its OpenMP threads otherwise spin while they wait. The
reason is one line; what a failing `pano_trafo` printed is cut to its first. Auto Crop always takes that path, with
`nona` as a single process, because its canvas carries margins no camera covers and can leave one camera out. So does a
render with `stitching.canvas_renderer: hugin`, which does not try the in-process renderer at all. Both paths go through
the same validation, provenance and publication.

A render that fails without declining takes the same path, after `Native stitch render failed (code: message); rendering
with nona and enblend`. The code is the status code's name in lower case: the failure synthesis
(`stitching/CalibrationFailure`) takes a line with a status code in upper case for what may have ended a calibration,
and this render ended nothing. Both lines name enblend and stay among the diagnostics a later failure shows. The
renderer is new and the two tools are the reference, so an error inside it (an exception, memory, a file it could not
write) does not stop a calibration they can finish. What is wrong with the input stops it all the same: a still that
cannot be read fails `nona`, and a staging directory that cannot be written fails the checks that follow it, as both do
with `stitching.canvas_renderer: hugin`. A cancelled render is not retried; the calibration ends cancelled.

### Choosing the renderer

`stitching.canvas_renderer` chooses between the two: `native` for the in-process renderer, `hugin` for `nona` and
`enblend`. `configs/baseline.yaml` ships `native` and owns that default; there is no compiled-in one, so a baseline
without the key fails startup. Any other value, a null included, fails with
`stitching.canvas_renderer must be "native" or "hugin"`: in the configurator before a pipeline is built, in the AMD
application's launch configuration, which renders no maps but checks the value all the same, in the desktop when it
loads the game, which then refuses to save or play it, and in the browser's native adapter before it marks a view
pending. The browser's own form refuses the value when it is saved.

The key resolves like any canonical value, baseline, then user configuration, then the game's `config.yaml`, then
`--options`, and a null does not inherit: layers merge leaf by leaf, so the configurator could not see under it. The
configurator maps the result to the stitcher's `canvas-renderer` property (`pipeline.hmstitcher.canvas-renderer`, which
outranks the canonical key of its own layer only), and the stitcher passes it to the solve or the reframe it runs.
Those two keys are the setting's only spellings. The stitcher's underscore spelling, `canvas_renderer`, and either
spelling among its `private-properties` are dropped with a warning: the bin builder serializes private properties
after the resolved value, so one left there would outrank every layer, the desktop's choice included. The legacy
two-stage flow, whose configuration stage takes no other `--options` but the GPU memory profile, takes these two keys
there as well, because that stage makes the maps.

The browser's saved leveling and crop editors render in the `hstream-web-job` process, at once. The service names the
renderer with each save, as `canvas_renderer` in the `calibration-view-save` request: the form's choice when the
operator pressed Use, saved or not, or the current preset for a page that sends none. The adapter refuses a value that
names none before it marks the view pending. A caller that names no renderer, which is that adapter for a request
without one and `stitching-replay`, gets `read_canvas_renderer`: the game's own configuration, then the baseline.

It is a render-time choice. Both renderers publish a valid generation from the same solve, so the setting is part of
no backend choice, generation claim, canvas provenance or reframe identity, and changing it invalidates nothing: a
calibrated game stays calibrated, with the maps it has. The new value makes the next render, which is a new
calibration or a change of view (projection, field of view, leveling, crop or canvas width). To render a saved
calibration again with the other renderer, change its view, or calibrate again: Clean Stitching, or Restart Stage in
Stitching Calibration. The desktop passes the visible choice to each run as `--options=stitching.canvas_renderer=...`,
saved or not, and Save Preset writes the key, as any save of the preset does (Play makes one when a leveling or crop
selection is waiting); the browser sends its form's value with Play and with a saved leveling or crop edit, and saves
it with Save Preset.

In both it is **Map renderer** on the Stitched Alignment tab, under the mapping backend, with the choices **Built-in**
and **Hugin (nona + enblend)**. It is enabled when the mapping backend is enabled and names NONA; an OpenCV mapping
backend never reaches either renderer. Whatever fences the mapping backend fences it too: a run that owns the pipeline
in both, and in the desktop also the other states `updateRunControls` treats as busy, such as a Play waiting to start,
archive finalization or a game another operation owns.

Stitching Experiments neither shows nor freezes it. A candidate's private game is a copy of the game's saved
configuration, so a candidate solve uses the game's saved renderer, or the user's and the baseline's when the game
names none; a choice in the main window that is not saved does not reach it. In the browser a candidate takes it from
the configuration it is made from, like every setting a candidate does not override: the selected source
calibration's, with the renderer that calibration's own launch recorded and not a newer preset, or, for a candidate on
the current recordings, the form's choice when its batch was frozen. Promotion republishes the candidate's existing
maps without rendering and copies only the solve's settings, so the game keeps its own renderer setting and gets the
maps the candidate's renderer made.

The two crop and leveling dialogs' previews are not this render: they keep using `nona` whatever the setting says.

Stitching image validation permits up to 65,536 pixels per dimension and 268,435,456 total pixels. These bounds are
shared by calibration, artifact reload, and the patched `hm-cupano` control-mask loaders. Explicit output-width
settings still apply, and Jetson retains its separate 8,192-pixel live-canvas default.

`nona` supports every Hugin projection exposed by the UI. The native `opencv-magsac` and
`opencv-affine-ransac` mapping backends currently support rectilinear output only. Incompatible YAML pairs fail
validation, while the UI disables non-rectilinear choices whenever an OpenCV backend is selected. Older OpenCV
overrides that did not store a projection migrate to rectilinear.

Parameterized Hugin projections store their values by canonical projection name under
`stitching.projection_parameters`, so switching the UI projection does not discard another projection's tuning.
General Panini (`f19`) exposes `Cmpr`, `Tops`, and `Bots`, defaulting to `[100, 0, 0]`. Albers equal-area conic,
Biplane, and Triplane expose the parameter sets reported by libpano; the other Panini variants do not advertise
adjustable parameters. The UI shows only the controls supported by the selected projection and supplies the libpano
range, default, and behavior description on hover. Adjustable numeric values use 0.01 increments so the configured
tuple round-trips through Hugin's PTO serialization; Biplane's `corners` switch accepts exactly `0` or `1`.

Projection framing is configurable. Auto FOV asks Hugin to derive the field of view from camera coverage; otherwise
it uses the selected fixed horizontal FOV. Auto canvas asks Hugin to recalculate projection-aware canvas dimensions;
otherwise it retains the optimized PTO canvas. [Auto Crop](projection-crop-selection.md) detects the ice and
scoreboard on the uncropped still and uses the union with about 100 pixels of padding. A successful crop can
retain black margins and can fall inside a single camera. The per-camera map files still describe the same two
inputs, with an unmapped grid for any camera outside that crop. Projection-aware canvases are preserved unless
a configured live canvas limit requires downscaling. The baseline intentionally uses fixed 180-degree FOV, automatic canvas, and crop off, so its full
projection canvas can retain the rounded/black dual-camera boundary. Steady-state video remains on the existing GPU
remap and stitch path for every framing combination.

## Validation

- Build `//src/apps/hstream-cli:hstream-cli` and relevant `gst-videoprep` tests.
- Run the cleaned one-pass repro:
  `cd ~/Videos/chicago-4 && ../clean.sh && cd - && ./run.sh --one-pass-only --game-id=chicago-4 --enable-sinks=FAKE -t 2`
- Confirm the run no longer logs guessed `hmstitcher` fallback dimensions and does not emit `Output surface is smaller than expected stitched canvas`.
- Re-run a normal already-configured game to verify the existing fixed-canvas path still negotiates normally.
