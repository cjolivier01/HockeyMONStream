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
| `mapping_000N.tif` | Its TIFF size, position and resolution tags place the camera in the panorama, and they are what calibration and the stitcher read. From `nona` its pixels are the camera's still through those maps, RGBA in the still's depth, which only `enblend` reads. From `PanoramaRender` they are one 8-bit sample a pixel, 255 where the camera has a source pixel and 0 elsewhere. |
| `seam_file.png` | Grey, the size of the canvas, the union of the two placements: 0 where camera 0 is used and 255 where camera 1 is. 8 bits a pixel from `enblend`, 1 bit from `PanoramaRender`; both decode to the same two values. |
| `panorama.tif` | The blended still on that canvas, RGBA. Nothing at run time reads it; it is the picture a person checks a calibration with. |

`stitching/PanoramaRender` renders all of them in one pass, and it is the renderer a calibration uses unless told
otherwise; `docs/calibration-wall-time.md` holds its timings. It takes the geometry from Hugin: `pano_trafo -r`
evaluates the project's panorama-to-image transform at a grid of panorama pixels, 16 apart on an 8K canvas and closer
on a small one, a cubic interpolates between the nodes in double precision, and the coordinate is rounded half up and
kept when it is a source pixel, which is nona's rule. Against `nona` on the two 8K projects in
`docs/calibration-wall-time.md`, 10 to 24 coordinates in 22 to 48 million differ in each map, all by one pixel, and the
covered pixels are the same set. Its files are classic TIFFs with a resolution of one pixel a unit, so a placement
reads back as the exact integer; `nona` writes the remap as BigTIFF with its position in inches at 150 pixels an inch,
38.9067 for pixel 5836.

The renderer writes its files in a compact form. The four coordinate maps and the two placement files are
Deflate-compressed strips (zlib level 6, no predictor: the stitcher's loader decodes those within 0.05 s of uncompressed
maps for the reference canvas, and takes twice as long with a predictor), and the seam is one bit a pixel. Nothing that reads a published set needs more:
the stitcher, calibration's validators, promotion, reframing, the dialogs and the exports read the maps, the seam labels
and the placement tags, which are the same values in either form. A camera's remapped pixels are not written at all:
the renderer makes its seam from the stills and the maps, and no reader here or in hm-cupano decodes them. HockeyMON's
Python blender is the one reader that would, when it rebuilds a seam with `enblend` from the `mapping_000N.tif` files.
It does that for a missing seam, a forced rebuild, or a seam older than a mapping file, which the order below rules
out; on a compact generation it must not be forced. `panorama.tif` keeps its uncompressed 16-bit form.
`HM_STITCH_ARTIFACT_FORMAT=classic` in the environment makes a process write the files as before, uncompressed, with each
camera's RGBA remap and an 8-bit seam. It is a diagnostic switch for comparing the two forms; any other value than
`compact` or `classic` is refused where a solve or a reframe begins, with the three switches described below.
`nona` and `enblend` output is not rewritten, and a generation already on disk keeps its files.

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

The first search tries to spend as few rows outside the overlap as it can. The overlap can extend past the point
where the camera outlines cross. Following it to its last row can leave a long stretch of the camera boundary along
one image edge. On that edge the other camera has no pixel to blend with, so a change of camera can leave a visible
step in both the preview and the live picture.

The renderer counts changes of camera between neighbouring covered pixels. A change is on an image edge if one
side has a single camera and that camera alone for twice the seam search's block size (16 pixels at 8K). A thinner
strip, which outlines crossing at a shallow angle can leave, is not counted. The limits are 16 edge pixels
(`kMaximumSeamEdgePixels`) and 2% of the boundary (`kMaximumSeamEdgePercent`). The percentage is the tighter limit
below 800 boundary pixels.

If the first seam exceeds either limit, the renderer searches once more with the same maps and stills. In each row
the seam must pass after the last pixel covered only by the left camera and at or before the first pixel covered
only by the right camera. Where the same camera surrounds the overlap this puts the entire tip on that camera's
side. Where a crop cuts through the overlap the endpoint can still follow the picture.

The search propagates those bounds from both ends, allowing one column of movement per row. It first finds the
lowest-cost path through the allowed blocks, then refines it in a narrow window at full resolution, with the same
bounds. The renderer counts the resulting label changes again. If no continuous path fits or the second seam
exceeds either limit, calibration uses `nona` and `enblend`. A seam that passed on the first try is unchanged.

The following measurements describe the original search, before this second attempt was added. See
[calibration wall time](calibration-wall-time.md#seam-endpoints) for the comparison on a leveled recording.

The pixel bound was chosen, and the share kept, from renders of the reference pair, each view framed as a calibration
frames it (`pano_modify --rotate=Y,P,R --fov=AUTO --canvas=AUTO`, or `--canvas=N%` for a smaller canvas) and rendered
with `panorama-render`. `pano_modify` reads `N%` as a whole percent and drops a fraction, so the three sizes that were
asked for as 12.5%, 6.25% and 3.125% are 12%, 6% and 3% of the automatic canvas and are called that here:

- The views that ship have 0 to 4 such pixels at full size: 4 in 7949 for the default project of a new game, 0 in 5457
  for the saved, cropped calibration, 0 to 2 for the baseline rink profiles and 1 for the reference leveling
  (0, -34, 4.3). Over 203 renders of them, the five uncropped views at 38 canvas sizes from 6% of full size up and the
  saved calibration at 13, 197 have 6 or fewer, and the two largest have 12 and 13: the first baseline rink profile,
  (0, -23.8, 4.3), at 20% and at 10%. All 203 render.
- Those sizes are samples, and between them a view that ships can have more. In the review of this bound the five
  uncropped views were scaled as `render_staged_project` scales a canvas under `stitching.max_output_width`, for every
  cap from 4096 to 16384 in steps of 64, and counted with the renderer's own functions. 960 of the 965 render. The five
  declined are the first baseline rink profile, at caps 4160, 5184, 6528, 7552 and 7872 with 17 to 27 such pixels; at
  9216 it has exactly 16 and renders. None of those five caps is a multiple of 256, the step of the Max stitched width
  control in the desktop and the browser, and no view is declined at a multiple of 256. The other four views have at
  most 15. A game on that profile can therefore take `nona` and `enblend` under a cap, which costs their time, not the
  picture. These were projects scaled with `pano_modify`, not calibrations run under a cap.
- The rolled views looked at have them in one run at a tip of the overlap. Seen at twice full size, runs of 107 and
  150 pixels, the default view rolled by 7 and by 7.5 degrees, cut a post off along a straight line; runs of 36, 56
  and 77 pixels across a beam show a small step; runs of 11 to 44 pixels where the picture is plain, and of 15 and 20
  across the beam, show at most a faint one. Whether a run shows depends on what it crosses, so the bound is on its
  length. The stretch a render has on an image edge is longer than its count by the part beside a thin strip, which is
  not counted: in the review's recount an accepted render has up to 46 uncounted changes of camera in one run next to
  its counted ones (45 next to 15 counted, along 57 pixels, in the (0, 10, 6) view at a quarter size; 46 in a
  variation of the project with the cameras rolled 12 degrees against each other).
- 86 rotated views, most of them rolled by 3 to 10 degrees at pitches from 0 to -34:

  | Canvas | Rendered with the share alone | Passed both limits | Edge pixels where it passed | Where it failed |
  | --- | ---: | ---: | --- | --- |
  | Full size | 58 | 33 | 0 to 16 | 20 to 264 |
  | 50% | 52 | 35 | 0 to 13 | 18 to 122 |
  | 25% | 49 | 32 | 0 to 15 | 21 to 52 |
  | 12% | 44 | 40 | 0 to 13 | 24 to 31 |
  | 6% | 54 | 54 | 0 to 14 | |
  | 3% | 42 | 42 | 0 to 7 | |

  At 3% the share alone declines 28 of them, with 6 to 16 such pixels in 230 to 405. At the five larger sizes every
  view the share declines has more than 16. Other sizes give other numbers: at canvases set to 12.5%, 6.25% and 3.125%
  of the automatic one with `--canvas=WxH`, the review's recount has 42, 47 and 48 of the 86 rendering, and at 6.25%
  the share alone declines two views, with 14 of 535 and 15 of 529.

The count is a property of where the path happens to end, so it is not the same at every canvas size and near-identical
views land on either side of the bounds. The default view rolled by 7.5 degrees has 153 such pixels at full size, 94 at
50%, 28 at 25% and 68 at 12%. One pixel of canvas height can move it: the (0, -34) leveling rolled by 7.1 degrees has
42 where the project's canvas is 2799x1915 and, in the review's recount, 3 where it is 2799x1914. At full size the
(0, -34) leveling has 3 rolled by 7.3 degrees, 50 by 7.4, 264 by 7.65 and 3 by 7.7. A small roll is not exempt: at full
size the default view has 1 rolled by 3 degrees, 25 by 4, 1 by 5 and 46 by 5.5, so the rolls by 4 and by 5.5 degrees
exceed the limits on the first attempt.

The bounds limit what an accepted render has at such a tip. They do not make it right. A pixel that one camera alone
covers keeps that camera and, within the blend's reach of the seam, takes that camera's correction. Where it lies on
the other camera's side of the seam, as it can only where the boundary follows an image edge, that correction is most
of the difference between the cameras, continued from the nearest lattice cell both cover. Of 202 accepted renders the
review examined for this, 24 have pixels of single coverage at a tip that are more than 8% of full scale off their
camera, at most 12.5%, and one has them black: the default view rotated by (0, 10, 6) at a quarter of its automatic
size, a canvas 4594 pixels wide with 15 of 2076 boundary pixels on an image edge. Its `panorama.tif` has 241 opaque
black pixels, a patch 21 wide and 16 high at the lower tip of the overlap, where the one camera that covers them has
10% to 22% of full scale in its brightest channel. They are that camera's pixels on the other camera's side of the
seam. The rotation is a stress view, not a rink leveling; the 25 renders of the views that ship among the 202 are at
most 10.5% off there. The live stitcher makes its own blend from the maps and the seam and does not use this
correction, so the patch is in `panorama.tif` alone; the stitcher's picture of that view was not made. That view passes on
the first attempt, so the retry leaves this preview limitation unchanged.

The seam goes down the overlap once, so the box around its label changes is narrow: 497 of 12050 columns on the cropped
reference project, where enblend's seam with its detours and stray labels gave 6604.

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

The validation before publication holds every staged generation to the same rules: each coordinate pair is mapped or
unmapped as a whole, a mapped pair addresses a pixel of its still, each camera maps enough of its rectangle, and the
seam names both cameras. For `nona` and `enblend` output, and for a generation that is promoted from an experiment, it
decodes the four coordinate maps and the seam from the staged files. For an in-process render it reads them from the
images the renderer encoded those files from, which it still holds, on up to sixteen threads. Of the files it reads
what places them: that the required ones exist, the project's canvas and projection, the stills' sizes, each placement
file's (`mapping_000N.tif`) size and placement tags with its first row and its last strip, and from the seam's PNG
chunks that it fills the canvas. Of the four coordinate maps (`mapping_000N_x.tif`, `mapping_000N_y.tif`) it reads the
header alone, their size and their one 16-bit sample a pixel: no strip of a map is decoded. The files are lossless
encodings of those images, which `panorama_render_test` holds for both forms. `HM_STITCH_VALIDATE_STAGED_FILES=1` in
the environment is the diagnostic cross-check: the staged maps and seam are decoded as well, by the same code that
validates the other path, and each has to equal its image, or publication fails with a data-loss status. Images that
do not describe the staged placement are dropped before anything is read from them, and such a generation is validated
from its files. A staged seam that does not fill the canvas is decoded from its file and the images are dropped then,
so that no load is handed them; the coordinate pairs have been checked on the images by that point, and the map files
are not decoded for it. A render's own seam always fills its canvas, so a render does not get there.

The stitcher's first load after such a render does not decode the published files either. Once the generation is
committed, `HuginProject::Configure` and `Reframe` keep the validated images under the logical id and fingerprint
written to the generation's sidecar: one offer a process, withdrawn by the next render through either. They keep them
only for a caller that asked. The stitcher holds a `HuginProject::RenderedImagesRequest` around its own configure and
reframe calls, because its next load takes the images. A publication for any other caller, a web job's saved-view edit
or `stitching-replay`, keeps nothing: no load in such a process would take the images, and they are as large as the
control masks.

Both backends' stitcher stages lock the artifacts with `lock_stitching_artifacts_for_stitcher` and fill hm-cupano's
`ControlMasks` with `stitching/ControlMaskImages`. Under the artifact lock that call runs the checks on the published
files that do not decode them (the dependency order, the byte bounds, the placement tags and map headers, the
provenance against the configuration, the seam's layout) and then reads the sidecar: when it names the offered id and
fingerprint and the bindings it recorded are the files' bindings now, nobody has published, rolled back or replaced a
file since the render, and the load takes the images. `FillControlMasks` hands them to hm-cupano as its own loader
would have left them: the four maps, the positions moved so that the smaller of each coordinate is zero, and the seam
as 1 where camera 0 is used; `control_mask_images_test` holds that equal to `ControlMasks::load` of the same render's
files in both forms. No snapshot is made, nothing is hashed before the masks exist, and the images are released when
the masks are filled, so they are held for the time between publication and the load. A stitcher load that does not
take them, because the sidecar or a binding has changed, releases them when it returns: they are as large as the
control masks, and the next render may be hours away.

This changes what the first load proves. A load from the files decodes the bytes whose hash is in the sidecar; this
one uses the images those bytes were encoded from and never decodes them. What still looks at the published files:
the checks above before the images are taken, and after the masks are filled the same `verify()` every load ends
with. Where metadata is trusted it compares the sidecar and every artifact's binding with what they were when the load
began, and reads no contents. Where it is not (NFS, SMB, FUSE) it hashes the published files and compares that hash
and the sidecar's id with the load's, and reads no binding. A file that was replaced or rewritten is therefore still
found, on untrusted metadata unless it has the same bytes; a published file that is intact and does not decode to
what was rendered is not, which is what the encoder tests and the two cross-checks are for.

That hash is the one reading such a load makes of the published bytes, and a load from the files does not believe one
reading: it makes its copy a second time before it concludes anything from a hash that does not match
(`docs/game-storage.md`). So both stages verify through `VerifyLoadedControlMasks`. When the hash does not match after
a hand-over, the masks are dropped, the artifact lock is released and the generation is locked and loaded once more
through `lock_stitching_artifacts_for_stitcher`. No images are left to hand over, so that load copies and reads the
files, with the second reading it has. When it finds the generation and the artifact revision the first lock
described, the first reading was wrong: the stage goes on with that load, and a line on stderr says so, without a
status code that the failure synthesis would take for a cause. Files that did change have another revision by then,
and the calibration fails with the status `verify()` gave, as it did before there was a second load. The second load
is a load from the files in every respect, so it has given such files a new generation identity by then, which the
next load would have done; the failure used to leave the sidecar as it was. Nothing is loaded a third time, and a
failure where metadata is trusted, which read no contents, is not loaded again at all. The stitcher's `load-verify`
record then reads `loaded again from the files` and covers the second load, whose own records are printed before it.

`LoadControlMasks` loads once more in the same way when the images cannot fill the masks: a copy of a map that could
not be allocated, which `FillControlMasks` reports instead of throwing from one of its threads, or images that are not
what a render leaves. The masks then come from the files, the stitcher's `load-masks` record reads `files, after the
rendered images could not fill the masks`, and a line on stderr says so. The stitcher element has no later retry on
this path: a first load that fails right after its own solve ends the calibration.

The hand-over goes to one load.
Every later load in the process (the rebuild for playback, a seek's reconstruction), every other process, every other
reader of the load API (`lock_stitching_artifacts_for_load`: the export, the overlap analysis) and every generation
`nona` and `enblend` rendered load from the files as before. `HM_STITCH_HANDOFF=0` in the environment keeps no
images, so that the first load reads the files too, and `HM_STITCH_VERIFY_HANDOFF=1` makes the load that takes the
images also decode the published files and fail with a data-loss status unless they give the same maps, seam and
positions. The stitcher's `load-masks` record then reads `rendered images and files`, as `canvas-validate` does under
`HM_STITCH_VALIDATE_STAGED_FILES=1`, so a log shows whether a run compared.

These three switches are `0` or `1`, and unset or empty is the default: `HM_STITCH_VALIDATE_STAGED_FILES` and
`HM_STITCH_VERIFY_HANDOFF` off, `HM_STITCH_HANDOFF` on. Any other value of one of them, or of
`HM_STITCH_ARTIFACT_FORMAT`, is refused with `INVALID_ARGUMENT` naming the variable: read as unset, a mistyped
comparison run would pass without having compared anything. `HuginProject::Configure` and `Reframe` refuse it where
they begin, before `pto_gen` or `pano_modify` is asked and before the operator's leveling and crop dialogs. A solve
whose stills are still being written returns the refusal once their writers are done, as it returns every pass that
ends early. Every NONA solve and every reframe that `stitching.canvas_renderer` gives to the in-process renderer is
refused. An Auto Crop solve is refused too, although `nona` and `enblend` render it: what a project renders with is
not settled where a solve begins. A solve or a reframe that `stitching.canvas_renderer: hugin` gives to `nona` and
`enblend`, and a solve with an OpenCV mapping backend, never read the four, and neither does a load from the files; a
load that is handed the images refuses an unknown `HM_STITCH_VERIFY_HANDOFF` itself.

A render that fails without declining takes the same path, after `Native stitch render failed (code: message); rendering
with nona and enblend`. The code is the status code's name in lower case, because this render ended nothing and the
readers of the log take a status code in upper case for what may have ended a calibration: the failure synthesis
(`stitching/CalibrationFailure`), the Stitching Experiments dialog's scan of a failed candidate's output
(`candidate_process_error`) and the browser's calibration progress dialog. All three match case. A test replays the
line through the first; the other two were read, not tested. The declined line and the failed line both name enblend
and stay among the diagnostics a later failure shows. The renderer is new and the two tools are the reference, so an
error inside it (an exception, memory, a file it could not write) does not stop a calibration they can finish. What is
wrong with the input stops it all the same: a still that cannot be read fails `nona`, and a staging directory that
cannot be written fails the checks that follow it, as both do with `stitching.canvas_renderer: hugin`. A cancelled
render is not retried; the calibration ends cancelled.

### Choosing the renderer

`stitching.canvas_renderer` chooses between the two: `native` for the in-process renderer, `hugin` for `nona` and
`enblend`. `configs/baseline.yaml` ships `native` and owns that default; there is no compiled-in one, so a baseline
without the key fails startup. Any other value, a null included, fails with
`stitching.canvas_renderer must be "native" or "hugin"`: in the configurator before a pipeline is built, where that
value is the one it selects (next paragraph), in the AMD application's launch configuration, which renders no maps but
checks the value all the same, in the desktop when it loads the game, which then refuses to save or play it, and in
the browser's native adapter before it marks a view pending. The browser's own form refuses the value when it is
saved.

The key resolves like any canonical value, baseline, then user configuration, then the game's `config.yaml`, then
`--options`, and a null does not inherit: layers merge leaf by leaf, so the configurator could not see under it. The
configurator maps the result to the stitcher's `canvas-renderer` property (`pipeline.hmstitcher.canvas-renderer`, which
outranks the canonical key of its own layer only), and the stitcher passes it to the solve or the reframe it runs. The
configurator checks the value it selects and reports one that names no renderer under the key that held it:
`pipeline.hmstitcher.canvas-renderer must be "native" or "hugin"` where the stitcher's key won. The key that lost is
replaced without being read, so a value there that names no renderer fails nothing. The desktop passes
`--options=stitching.canvas_renderer=...` on every run, which outranks a stitcher's key in a game's file; and a
stitcher's key outranks a canonical value of its own layer, which the desktop and the AMD launch, reading the canonical
key alone, still refuse. Those two keys are the setting's only spellings. The
stitcher's underscore spelling, `canvas_renderer`, and either spelling among its `private-properties` are dropped with
a warning: the bin builder serializes private properties after the resolved value, so one left there would outrank
every layer, the desktop's choice included. The legacy two-stage flow, whose configuration stage takes no other
`--options` but the GPU memory profile, takes these two keys there as well, because that stage makes the maps.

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
names none. In the desktop that is the renderer the main window shows: the dialog does not open while Save Preset has
changes it can save, the displayed settings are saved first for a recording that has none, and the dialog is
window-modal (`docs/stitching-experiments.md` names the one exception). In the browser a candidate takes it from the
configuration it is made from, like every setting a candidate does not override: the recording's selected
calibration's where the dialog works on that calibration (`docs/stitching-experiments.md` says when), with the renderer
that calibration's own launch recorded and not a newer preset, or, for a candidate on the current recordings, the form's
choice when its batch was frozen. Promotion republishes the candidate's existing maps without
rendering and copies only the solve's settings, so the game keeps its own renderer setting and gets the maps the
candidate's renderer made.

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
scoreboard on the uncropped still. It pads the outermost sides by a fraction of the full canvas width and
uses a fraction of the canvas height above the scoreboard. Both default to 10%. The bottom has no padding. A crop can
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
