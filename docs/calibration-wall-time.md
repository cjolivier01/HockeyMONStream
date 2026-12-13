# Stitching calibration wall time

Where the time goes between pressing Play on an uncalibrated game and the
first stitched frame. The goal this document serves is that interval as close
to 5 s as possible: a full stitching calibration, everything up to the point
where a stitched run can be played, without the time the operator spends
answering dialogs. What a dialog computes before it can be answered counts.
The last section holds the budget.

Timelines 2 and 3 were measured on 2026-12-12 with the timing records
described below built on master `44b3d76c1`, whose calibration code is that
of `2d24e2302`. The host is `mini`: Ryzen 7 9800X3D (8 cores, 16 threads),
RTX 5090, Hugin 2025.0.1, enblend 4.2. Timeline 1 is read from two earlier
desktop runs of an installed package. Games are two GoPro cameras, 7680x4320
HEVC 10-bit at 59.94 fps, seven chapters each, on an NFS 4.2 home over a
20 Gbit link (1.0 GB/s sequential write). Each timeline is one run, taken
while other jobs used some of the CPU.

The three timelines were taken before the maps, the seam and the panorama
were rendered in process. Their `nona` and `enblend` rows are what
[Maps, seam and panorama in process](#maps-seam-and-panorama-in-process)
replaces, and that section holds the runs made since.

## Three timelines

### 1. A new game, played in Program mode

Two desktop runs, of 2026-12-05 and 2026-12-11, read from the UI run logs in
`~/hstream_output/<game>/runs/<run>/telemetry.hstream-run-ui-*.log`. Both ran
the installed `/opt/hstream/bin/hstream-cli` on an RTX 5090 with four
calibration pairs, AKAZE, general panini, a leveling and a manual crop. The
phase rows are `scripts/calibration_timeline.py`'s; the mask pass is split
further at the logs' own `Rink-mask input capture ... elapsed-ms=` and
stitcher-load lines. The two dialog rows are left out of the total whole: these
logs cannot separate the operator from the work a dialog does before it can be
answered, which timeline 2 measures.

| Step | caha-sdia-oilers, 11257x2950 | tv-14-2-p1, 15204x4992 |
| --- | ---: | ---: |
| UI runs `hstream-cli --clean` and waits | 3.2 s | 3.1 s |
| CLI start to four captured pairs | 9.7 s | 13.0 s |
| Write eight 16-bit PNGs, tag them with ExifTool | 46.9 s | 46.7 s |
| Reload the PNGs, AKAZE, select matches | 7.4 s | 5.9 s |
| `pto_gen`, `autooptimiser`, `pano_modify` | 1.4 s | 1.1 s |
| Leveling dialog (operator, plus its own work) | (50.2 s) | (28.8 s) |
| Crop dialog (operator, plus its own work) | (32.5 s) | (32.1 s) |
| `nona`, `enblend` | 21.9 s | 52.5 s |
| Validate, hash, publish, load the stitcher | 7.1 s | 10.8 s |
| Tear down, configure again, build the mask graph | 9.7 s | 10.7 s |
| Capture the frame the mask is made from | 7.6 s | 6.2 s |
| Rink model and mask publication | 4.7 s | 7.2 s |
| Tear down, configure again, build the playback graph | 11.1 s | 14.9 s |
| Scoreboard proposal, up to its dialog | 3.5 s | 4.5 s |
| **Machine time outside the two dialogs** | **134 s** | **177 s** |

Three whole pipelines are built in one process: alignment, the mask pass at
`-00:00:01`, and playback.

### 2. Clean, then Play, in Stitching Calibration mode on caha-golden-bears

The real desktop UI, driven by `hstream_ui_test`, on a private copy of the game
with its settings unchanged: four pairs at 00:04:30, leveling `0, -33.968,
4.298` typed into the leveling dialog, the saved crop typed into the crop
dialog. The game has a saved frame selection, so Clean keeps its eight retained
PNGs and nothing is captured or tagged. Each dialog is answered as soon as it
allows it, so its row is the dialog's own work. Phases and steps are the
tool's output for this run; the split inside each dialog comes from the
processes it started. The clock starts at the Clean click, as the tool's
does. Play is pressed about 2.3 s in, once Clean has returned, so the interval
the target counts is the last 93 s.

| At | Took | Step |
| ---: | ---: | --- |
| 0.0 s | 3.8 s | Two `hstream-cli --clean` helpers, the UI blocked in each: Clean (2.0 s), then Play (1.0 s) |
| 3.8 s | 7.4 s | CLI start: configure, rink model for camera roles (1.5 s), audio sync, graph, check of the retained stills (3.2 s), seek to 00:04:30 |
| 11.5 s | 9.9 s | Read the eight retained PNGs from NFS (1.75 s a pair), AKAZE (0.28 s a pair), inspection images |
| 21.4 s | 1.1 s | `pto_gen`, `autooptimiser`, `pano_modify` |
| 22.5 s | 7.1 s | Leveling dialog: hash, copy and decode the stills (3.7 s), preview `nona` (2.4 s) |
| 29.6 s | 0.5 s | `pano_modify` for the leveling |
| 30.1 s | 15.2 s | Crop dialog: hash, copy, decode, `pano_modify` (3.3 s), preview `nona` (3.0 s), ice and scoreboard models on the CPU (8.8 s) |
| 45.2 s | 0.4 s | `pano_modify` for the crop |
| 45.6 s | 21.6 s | `nona` |
| 67.2 s | 14.7 s | `enblend` |
| 81.9 s | 0.8 s | Seam and map checks, hash, publish |
| 82.7 s | 8.9 s | Load the stitcher: validation with snapshot 7.8 s, masks 0.2 s, verification 0.8 s |
| 91.7 s | 3.3 s | Tear down and rebuild the pipeline at 00:04:30; the second load takes 1.7 s |
| 95.0 s | 0.4 s | Playback has restarted; the first frame reaches the preview |
| 95.4 s | | First stitched frame |

An earlier run of the same flow on a quieter host took `nona` 16.5 s and
`enblend` 14.7 s.

### 3. Inside one solve

A new game with `hstream-cli --stitching-calibration-only --enable-sinks=FAKE`,
default framing (uncropped 16673x5418 canvas, no dialogs), game on NFS. These
are the `HSTREAM_TIMING` records described below.

| At | Took | Step |
| ---: | ---: | --- |
| 5.2 s | 9.7 s | Eight GPU downloads and PNG encodes, one after another (1.2 s each) |
| 14.9 s | 30.1 s | ExifTool: two `-ee` reads of the 11 GB chapters in parallel (7.7 s each), then eight PNG rewrites two at a time (5 to 6 s each) |
| 45.0 s | 5.0 s | Decode the eight PNGs again (1.25 s a pair) |
| | 1.2 s | AKAZE and matching (0.29 s a pair) |
| 51.4 s | 0.9 s | `pto_gen` 0.31 s, `autooptimiser` 0.37 s, `pano_modify` 0.21 s |
| 52.3 s | 32.2 s | `nona` |
| 84.4 s | 22.8 s | `enblend` |
| 107.8 s | 1.5 s | Validate the staged maps, hash, publish |
| 109.4 s | 8.4 s | Load the stitcher: validation with snapshot 5.9 s, masks 0.4 s, verification 1.9 s, GPU 0.1 s |

The same run on local disk loads the stitcher in 0.9 s; everything else is
within a few seconds of the NFS figures.

## What the time is spent on

- **ExifTool, about 30 s.** Each PNG rewrite takes 5 to 6 s because ExifTool
  checks every chunk's CRC in Perl; `-fast` gives the same bytes in 0.3 s. The
  `-ee` read parses a whole chapter's telemetry to tag one frame.
- **Six stills nobody keeps.** The four pairs are consecutive frames, 50 ms of
  video: nothing sets `calibration-sample-span-ns`. All eight are encoded,
  tagged, read back and decoded for a matcher that shrinks them to 1920 pixels
  of 8-bit gray. Only the best pair goes on to Hugin; the rest are deleted.
  AKAZE itself is 0.29 s a pair.
- **`nona`, 16 to 32 s.** About 11 s of every run is one thread writing the
  coordinate maps. The remapped RGBA pixels, two thirds of the bytes, are read
  by `enblend` only: the stitcher reads the placement tags, the maps and the
  seam. A calibration now runs `nona` and `enblend` only where the in-process
  renderer does not apply.
- **`enblend`, 15 to 25 s.** Nearly all of it is OpenMP threads spinning
  while they wait, and how long that takes depends on what else wants the
  cores. Calibration now starts it with `OMP_WAIT_POLICY=passive`, unless the
  process was started with a policy of its own. The cropped blend took 4.4 to
  4.8 s and 7.7 to 7.9 CPU-seconds in five runs with it, against 5.4 to 15.3 s
  and 20 to 153 CPU-seconds in five runs without, taken in turns on the same
  busy machine, and wrote the same seam mask in all ten. `panorama.tif`
  differs between any two `enblend` runs either way. `nona` does not change
  with it.
- **NFS, 7 to 11 s per stitcher load.** A game on NFS never takes the
  bindings fast path, so each identity check hashes 624 MB again, and a load
  clones the artifacts into a snapshot and reads the clone back over the wire.
  The work needed is about 0.5 s. A calibration loads two or three times, and
  every later Play loads once.
- **The mask pass, 22 to 28 s.** A second pipeline for one frame. The frame
  is copied to the host a row at a time into a one-row-per-strip Deflate TIFF
  with an `fstat` per row (6 to 24 s in the logs); `s.png` is encoded twice
  and decoded twice; the 281 MB rink model is loaded again.
- **Graph and configuration passes.** Each pass configures again (2 to 17 s
  in the logs) and waits out a fixed second at teardown.
- **Dialogs, 22 s.** Each one hashes, copies and decodes both 16-bit stills
  on the UI thread, then runs `nona` on the full-size stills for a 1600 pixel
  preview. The crop dialog also keeps Accept disabled until a CPU run of two
  models finishes (8.8 s), even for a manual crop.

## What runs more than once

| Work | Times | Why |
| --- | ---: | --- |
| Full render of maps, seam and panorama | 1 per solve, 1 more per saved leveling or crop edit | The dialogs inside a solve come before the render. An edit saved afterwards is a reframe: maps, seam and panorama are built again and the rink mask and scoreboard are invalidated. Leveling and crop saved separately are two reframes. In the timelines the render is `nona` and `enblend`. |
| PNG encode, ExifTool rewrite, PNG decode | 8 each | Four pairs, six of the eight discarded |
| Decode of `left.png` and `right.png` | 2 in the matcher, 2 per render, 2 per dialog | Every tool starts from the files, and so does the in-process render |
| SHA-256 of the 624 MB generation | 6 per solve, 17 with the mask and playback passes, 8 per reframe | NFS only |
| Stitcher load with snapshot | 2 in calibration mode, 3 in Program mode | One per pipeline |
| Pipeline build and configuration | 2 in calibration mode, 3 in Program mode | Alignment, mask, playback |
| `hstream-cli --clean` | 1 per Play that calibrates, 1 more per Clean | The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles, 1 in the crop dialog (CPU), 1 for the mask | Never kept |

## Maps, seam and panorama in process

`stitching/PanoramaRender` makes the coordinate maps, their RGBA remaps, the
seam and `panorama.tif` inside the calibration process, and a calibration uses
it by default. In the timelines above that work is `nona` and `enblend`: 55 s
of timeline 3, 36 s of timeline 2, 22 and 52 s of timeline 1. Both tools stay.
`HM_STITCH_RENDERER=hugin` in the environment selects them for a process, and
a project the renderer declines, or fails on, falls back to them by itself.
The environment variable is the interim switch: a renderer setting backed by
a `configs/baseline.yaml` key, with a control in the desktop and the browser,
follows as a change of its own.
`docs/dynamic-one-pass-stitching.md` describes the artifacts, how the renderer
gets nona's maps from `pano_trafo`, and what it declines.

### The same solve as timeline 3

A new game, default framing, `hstream-cli --stitching-calibration-only
--enable-sinks=FAKE`, one run each on `mini` while other jobs used the machine.
The phase is `calibration_timeline.py`'s "maps, seam, panorama, publication",
from the projection to the published generation.

| Run | Canvas | Render | Validate, hash, publish | Phase |
| --- | --- | ---: | ---: | ---: |
| Timeline 3: `nona`, `enblend`, game on NFS | 16673x5418 | 55.5 s | 1.5 s | 57.0 s |
| `HM_STITCH_RENDERER=hugin`, game on NFS | 16673x5418 | 30.9 s | 1.3 s | 32.2 s |
| In process, game on NFS | 16526x5418 | 2.6 s | 1.4 s | 4.0 s |
| In process, local disk | 16526x5418 | 1.5 s | 1.1 s | 2.7 s |

The three runs below timeline 3 each went on to "Playback restarted". Two
earlier in-process runs with the game on NFS gave 4.6 and 4.0 s for the phase,
and one on local disk 2.8 s. Two later ones on local disk, with the seam's
edge count and the bounds on what is published in place, gave 2.4 and 4.8 s
for the phase and 1.22 and 2.85 s for the render. The eight files the second
of them published are byte-identical to the ones the two in-process runs in
the table published. A third, started with the machine's load near 50, spent
9.6 s in the write of `panorama.tif` alone.

The stitcher load that follows the phase is not part of this change, and it
does not care which renderer made the files: 12.3 s after the in-process run
on NFS, 12.5 s after the reference run on NFS, 1.0 s on local disk.

### Inside the render

From the local-disk run's records:

| Took | Step |
| ---: | --- |
| 0.47 and 0.48 s | `render-transform`: one `pano_trafo -r` a camera, 380,646 grid points each, both at once |
| 0.67 s each | `render-decode`: `left.png` and `right.png`, while the transforms run |
| 0.04 s each | `render-maps`: interpolate and round one camera's maps |
| 0.03 s | `render-guard`: 7,745 and 7,753 exact evaluations against the interpolation |
| 0.04 s | `render-seam` |
| 0.01 s | `render-blend` |
| 0.11 s | `render-encode`: the seam as PNG |
| 0.15 s each | `render-write`: the four coordinate maps |
| 0.62 and 0.66 s | `render-write`: the two RGBA remaps |
| 0.01 s | `render-write`: `seam_file.png`, once those six are complete |
| 0.75 s | `render-write`: `panorama.tif` |
| 1.50 s | `render-native`: the whole render |

These are `HSTREAM_TIMING` records of scope `calibration` like the others.
`render-native` carries the canvas and the grid step; a render that declines
or fails prints none. `render-seam` carries the length of the camera boundary
and how much of it lies on a camera's image edge, the two numbers a layout is
declined by: `boundary 7949 px, 4 on an image edge` for the uncropped project
below and `boundary 5457 px, 0 on an image edge` for the cropped one. The
table's run is from before that count; with it `render-seam` took 0.05 s in
the faster of the two later runs.

The render waits first on the two stills, which the same process wrote as PNG
seconds earlier (0.67 s to decode), and on the transform with its maps and
check (0.58 s). The two RGBA remaps and the panorama are then written at once,
each on four threads, and the render ends with the panorama. The seam is
encoded meanwhile and written between them: after the mapping files, because
HockeyMON's blender takes a mapping file newer than the seam for a stale seam,
and before the panorama is done, so the order costs nothing. In the run on NFS
the published seam is 0.6 s newer than the newest mapping file. The eight
files are 2.0 GB, of which the two RGBA remaps are 867 MB that nothing reads:
the renderer makes the seam from the stills and the maps. The publication
that follows is unchanged code: `canvas-validate` 0.41 s, `publish-prepare`
0.57 s and `publish-commit` 0.16 s.

`panorama-render DIRECTORY` runs the render alone on a staged directory
(`autooptimiser_out.pto`, `left.png`, `right.png`). Eight runs each on local
disk, at load averages of 6 to 19 on the machine's 16 threads: 1.4 to
2.8 s for the cropped project below, peak resident memory 0.8 GB, and 1.4 to
2.8 s for the uncropped one, 1.1 GB. Three earlier runs each took 1.30 to
1.44 s and 1.30 to 1.32 s. The spread is the stills' PNG decode, one thread a
still, which took 0.7 to 1.3 s. Repeated renders are byte-identical, and so
were the artifacts the local-disk and NFS runs published.

`hstream-cli` peaked at 5.2 to 5.6 GB resident on the reference path, beside
enblend's own process of 4.1 GB and two `nona` processes of 0.6 GB. With the
render in process it peaked at 5.4 to 5.9 GB on local disk and at 5.8 to 6.7
GB with the game on NFS, over five runs. Sampled five times a second in one of
the NFS runs, the process stood at 4.7 GB when the render began, reached 5.7
GB during it and was back at 4.8 GB once the generation was published: the
render adds about 1 GB for three seconds.

### The reference path

`nona` and `enblend` are faster than in timeline 3 as well, for two reasons.

`nona` runs as one process a camera: 18.8 s for the pair in the run above,
where the single process of timeline 3 took 32.2 s. Back to back on the same
project and local disk, with the machine as loaded as in these runs, the pair
took 16.9 and 17.4 s against 31.0 and 32.1 s for the single process; on a
quieter machine 8.9 s against 15.8 to 16.5 s. The coordinate maps are
byte-identical. The remapped pixels are not, between any two `nona` runs of
either kind: it dithers them, and a tenth of the samples come out one 16-bit
level apart. Auto Crop keeps the single process, because a process asked for a
camera that lies outside the crop fails.

`enblend` is started with `OMP_WAIT_POLICY=passive`: 11.6 s and 18
CPU-seconds for the uncropped blend in the run above, where it took 26.6 s
and 200 CPU-seconds in a run before the policy and 22.8 s in timeline 3. The
five runs each way on the cropped project are under
[What the time is spent on](#what-the-time-is-spent-on). enblend 4.2 accepts
`--compression=NONE` and still writes LZW, so that flag was not added.

### Against nona and enblend

Two projects of caha-golden-bears, each with its own pair of 7680x4320 stills:
its saved calibration, which has the leveling and manual crop of timeline 2,
and the default uncropped framing a new game gets.

| | Cropped | Uncropped |
| --- | ---: | ---: |
| Canvas | 12050x3259+5836+7203 | 16526x5418+598+0 |
| nona's canvas | the same | 16673x5418+592+0 |
| Mapped coordinates, camera 0 and 1 | 22,664,969 and 25,658,211 | 48,344,327 and 48,083,528 |
| Coordinates that differ from nona's | 11 and 10 | 24 and 18 |
| Largest difference | 1 | 1 |
| Pixels mapped by one renderer only | 0 | 0 |
| Seam cost, in process | 0.0499 over 3055 px | 0.0625 over 4390 px |
| Seam cost, enblend | 0.1214 over 5940 px | 0.0749 over 9540 px |
| Seam pixels given to a camera without the pixel | 0, enblend 1 | 0, enblend 4 |

Seam cost is the mean difference between the two remapped stills along the
seam, after a gain per channel, as a fraction of full scale summed over the
channels. enblend's seam is twice as long because it wanders; the renderer's
goes down the overlap once. Looked at full size, neither panorama shows a seam
on the ice; near objects that the two cameras see from different places (the
railing and cables in front of the lens) break across both seams, enblend's
along its detours.

"Pixels mapped by one renderer only" is zero on these two projects, not by
construction. `nona` places a camera by its own estimate of the image's
outline, and in one of four reduced, rotated projects of the same pair that
estimate left out 5 pixels the renderer maps. None went the other way.

Sixteen of the UI's 22 projections render in process on this rig. Solved
through `HuginProject::Configure` at a 3840 pixel width and compared with
`nona` on the published project, each has 0 to 7 differing coordinates a
camera and the same covered pixels. Rectilinear, orthographic, Thoby, Albers
conic, biplane and triplane are declined by the interpolation check and
rendered by the two tools; the first three miss the 0.02 pixel bound by less
than a factor of two, and a finer grid would admit them.

An automatic canvas can be larger than the 268,435,456 pixels an image may
have while the cameras cover less, and the renderer bounds what it computes
and publishes, not the project's crop. Two such projects at full size:

- A leveled view without a crop: the reference leveling (0, -34, 4.3) with an
  automatic field of view and canvas, solved through `HuginProject::Configure`
  on local disk without a width cap. The project asks for 22421x15219 and the
  cameras cover 21471x11612. One run each way: in process `render-native`
  3.7 s, `canvas-validate` 1.5 s, publication 1.7 s and 7.4 s for the whole
  solve; with `HM_STITCH_RENDERER=hugin` 53.0 s of `nona`, 38.6 s of
  `enblend` and 97.9 s for the solve, which published 21549x11607. Against
  `nona`'s published maps 33 and 33 of 81.5 and 92.5 million coordinates
  differ, each by one pixel, and inside nona's rectangles the covered pixels
  are the same. Those rectangles leave out 20 and 611 pixels at one corner of
  each camera's image; `pano_trafo` puts all of them inside the image, on the
  source pixel the renderer's map holds. `panorama.tif` is 1.99 GB, under the
  2 GiB a TIFF artifact may have. The solving process peaked at 2.1 GB
  resident with the render in process, and enblend's own process at 11.3 GB
  on the reference path. From scratch through `hstream-cli` on local disk the
  same view reached "Playback restarted" in one run: `render-native` 3.8 s,
  8.4 s for "maps, seam, panorama, publication", and 2.4 s for the stitcher
  to load the 21471x11612 canvas. `hstream-cli` peaked at 7.0 GB resident,
  where a default-framing run beside it peaked at 5.9 GB. The stitcher of
  that run took the half-precision path: `hmstitcher` logged `using RGB10A2
  input with fp16 stitch compute`. A canvas of this size is not shown to
  stitch in FP32. hm-cupano's still tool, `test_cuda_blend --levels 11
  --minimize 0`, ends with "an illegal memory access was encountered" on it,
  with the renderer's 21471x11612 artifacts and with `nona`'s and
  `enblend`'s 21549x11607 ones alike, on a card with 32 GB. That is
  hm-cupano's to look at, and this change does not touch it.
- Stereographic with an automatic canvas asks for 17756x17753 and the cameras
  cover 15867x7863. `panorama-render` took 3.3 s for it in one run and peaked
  at 1.4 GB; 21 and 17 of 50.8 and 50.4 million coordinates differ from
  `nona`'s, each by one pixel, with the same covered pixels.

The same view rolled further, (0, -34, 12), asks for 25032x17168 and its
cameras cover 21929x13252, more than an image may have, so it is declined by
size. At a quarter of that size it is declined by its seam, with 770 of 4200
boundary pixels on an image edge.

A leveling can be declined for its seam well before that. The seam search
does not draw its path to the crossing of the two cameras' outlines, and a
render with more than 16 boundary pixels on an image edge is declined: of 86
rotated views of this pair at full size, most of them rolled by 3 to 10
degrees, 33 render in process and the others take `nona` and `enblend`. The
default framing, the baseline rink profiles, the reference leveling and the
saved calibration render at every canvas size sampled, 203 renders at 38
sizes from 6% of full size up. The smallest was asked for as 6.25%;
`pano_modify --canvas=N%` reads a whole percent. The samples are not every
size. Scaled as a stitched-width cap scales a canvas, the first baseline rink
profile, (0, -23.8, 4.3), is declined at 5 of the 193 caps from 4096 to 16384
in steps of 64, in a sweep made in review, and takes `nona` and `enblend`
there. None of the five is a multiple of 256, the step of the Max stitched
width control. `docs/dynamic-one-pass-stitching.md` has the counts.

### Against the live stitcher

`panorama.tif` exists so that a person can see what the calibration will look
like, and what it will look like is the live stitcher's picture. `nona` scales
each camera by its EXIF exposure difference, 0.978 and 1.021 on the cropped
project's pair, so enblend blended equalised cameras. The live stitcher applies
no per-camera exposure: hm-cupano remaps and blends the pixels as recorded, and
`hmstitcher` parses `stitch-auto-adjust-exposure` and never uses it. The
renderer copies the pixels as recorded too.

hm-cupano's own still tool, `test_cuda_blend --levels 11` with the plugin's
level count, stitches the two stills through a set of published maps and seam
as the live stitcher would. The tool minimizes the blend unless told otherwise
and the baseline ships `stitching.minimize_blend: false`, which makes no
difference on these two canvases: `--minimize 0` gives the same bytes, for the
reason given at the end of this section. Each panorama of the cropped project
against that picture of its own maps and seam, as 8-bit pixels:

| | In process | enblend |
| --- | ---: | ---: |
| Pixels identical to the live picture | 83.9% | 2.0% |
| Within one level of 255 | 89.1% | 9.2% |
| Mean difference | 0.46 | 3.87 |
| Beyond 2048 px from the seam | identical | left camera 3 darker, right 3 brighter |
| Within 512 px of the seam, mean difference | 3.5 to 4.0 | 5.2 to 6.3 |

On the uncropped project the renderer's panorama has 87.9% of its pixels
identical to the live picture, 95.4% within one level and a mean difference of
0.21. The live stitcher took both sets of the renderer's artifacts as they
are and built the same canvas from them, 12050x3259 and 16526x5418.

hm-cupano blends within 2048 pixels of the seam at 11 levels and copies camera
pixels beyond; the renderer has the same shape, with its own blend inside.
There the two differ by a few levels because they weigh the cameras
differently where the cameras disagree, around near objects most of all. Two
wider versions of the renderer's blend were tried against the live picture and
both were further from it, so its reach stays as it is.

Where the camera boundary follows an image edge, `panorama.tif` can be wrong
in a way of its own. A pixel one camera alone covers on the other camera's
side of the seam takes the renderer's correction for that side, which the
live stitcher does not use. In one accepted render found in review, the
default view rotated by (0, 10, 6) at a quarter of its automatic size, 241
such pixels of `panorama.tif` are black at a tip of the overlap where their
camera is not. That rotation is a stress view, and the stitcher's picture of
it was not made. The seam bounds keep such a stretch short;
`docs/dynamic-one-pass-stitching.md` describes the case and what is left to
change.

With `stitching.minimize_blend` on, hm-cupano blends only inside the box around
the seam's label changes plus 128 pixels, and copies camera pixels everywhere
else. It drops that mode when a pixel outside the box carries the label of a
camera that does not cover it, and an uncovered pixel does: its label names a
camera all the same. The cropped project has 182,781 uncovered pixels and the
uncropped one 5.2 million, so there the still tool's picture is byte-identical
with the option on and off: for the renderer's seam on both projects and for
enblend's on the cropped one. On a canvas the cameras cover completely the mode
engages; a 13300x4300 crop of the default view is one. The renderer's seam goes
down the overlap once, so its box is 763 columns wide there and the blended
band 1019. enblend's seam has stray labels out to the canvas edge and a band of
7767 columns. Inside the band both pictures equal the full blend. Outside it
the minimized picture has lost the slow part of the blend: with the renderer's
seam it is up to 6 of 255 from the full blend, on average 2.0 in the 16 columns
left of the band and 0.4 right of it; with enblend's seam up to 3, on average
1.65 left of the band, which ends at the canvas edge on the right. That is what
the option trades, with either seam; the baseline ships it off.

### In the desktop

Timeline 2's flow with the render in process: the real desktop driven by
`hstream_ui_test` on a private copy of caha-golden-bears on NFS, Clean and
then Play in Stitching Calibration mode, four pairs at 00:04:30, the leveling
typed into its dialog and the saved crop into the crop dialog. The case
passed. From the Clean click to the first stitched frame it took 55.7 s, where
timeline 2 took 95.4 s. "Maps, seam, panorama, publication" is 2.3 s of that
(`render-native` 1.68 s for the 12050x3258 canvas, `canvas-validate` 0.21 s,
publication 0.33 s), where timeline 2 has 21.6 s of `nona`, 14.7 s of
`enblend` and 0.8 s of checks. The two dialogs took 7.0 and 10.8 s to become
answerable, which is still `nona` on a reduced project and the crop dialog's
two models. The stitcher load after the solve (10.5 s) and reading the
retained stills back (10.0 s) are now the two largest machine costs of the
flow.

A saved leveling edit on the calibration that run left is a reframe, and the
desktop's saved-leveling case drove one: the Level rink dialog was given four
corners of a rectangle on the ice, its estimate (0, -34.03, 4.475, against
the 0, -33.968, 4.298 the game had) was accepted and saved with Save Preset,
and Play regenerated the view. The case passed. The saved alignment was kept:
two `pano_modify` runs and one in-process render (`render-native` 1.66 s,
canvas 12051x3258), no `nona`, no `enblend` and no new solve. The stitched
preview was running 19.5 s after Play. The render and publication are 4.3 s of
that; process start and the projection are 6.0 s before them, and the stitcher
loads and the rebuild 9.2 s after. The four corners were constructed from the
two blue lines and the far boards for this run. They are not a reviewed
leveling of the game.

## Timing records

Calibration prints one record per timed step:

```
HSTREAM_TIMING scope=calibration step=tool ms=32160.4 detail=nona
```

`common/StepTiming` writes them (`ReportStepTiming`, `ScopedStepTimer`). They
are framed like every other `HSTREAM_` line. The Qt and browser progress
readers anchor `HSTREAM_CALIBRATION stage=` and do not match them. The failure
synthesis keeps any line that names enblend or autooptimiser, which a tool's
timing does, so `stitching/CalibrationFailure` drops `HSTREAM_TIMING` lines by
name; a new reader that filters on text has to do the same. Timed today: each
calibration still written (`frame-write`), EXIF tagging (`frame-exif`), each
pair's reload and match (`feature-load`, `feature-match`), every Hugin tool
(`tool`), the in-process render (`render-native`) and its parts
(`render-transform`, `render-decode`, `render-maps`, `render-guard`,
`render-seam`, `render-blend`, `render-encode`, `render-write`), staged-map
validation (`canvas-validate`), publication (`publish-prepare`,
`publish-commit`) and the four parts of a stitcher load
(`stitcher/load-validate`, `load-masks`, `load-verify`, `load-gpu`). The parts
of a render overlap, so their sum is more than `render-native`. On the
reference path the two `nona` processes, one a camera, are one `tool` record
for the pair. Process start to the first frame, pipeline teardown and rebuild,
the mask pass and the dialogs' own work have phase boundaries only.

`scripts/calibration_timeline.py LOG` prints the phases of a run and the sum
of each step; `--steps` lists every record in time order. It reads a desktop
run log, the desktop's diagnostics `events.log`, or a capture of the CLI's
stdout whose lines begin with epoch seconds and a fraction. hstream-cli's own
diagnostics `events.log` is not enough: it holds only what passes GLib's print
handler, which leaves out most stage records, the dialog records and every
`HSTREAM_TIMING` record. Its lines are filed under `stdout` and `stderr`; the
tool knows it by that and says so. A finished calibration without a feature
or canvas record is no sign of one: a Program run that only makes its rink
mask prints just that. Operator time in the leveling, crop and scoreboard
dialogs is shown and kept out of the machine total, together with whatever
the dialog computes in that interval.

A log is read as one run. The desktop opens a run with an `archive job log:`,
`stitching calibration clean command` or `pipeline command` line, and the
clock starts at the first of them. A run log begins with its
`archive job log:` line, written at Play; whatever a session logged before
its run is the operator's. Clean and the Play that follows are one run, so a
pause between them is counted. The next such line after the run's pipeline
command opens another run. The desktop's `events.log` covers a whole session
and can hold several: the tool shows the first and says how many there are. A
log without these lines, such as a capture of the CLI, is one run from its
first line.

## Reproducing

Never time a real game directly: an aborted run leaves it claimed. Work on
private copies: the chapters linked, and for the game as it is, its state
copied with the timestamps calibration compares, while nothing runs on it.

```
game=caha-golden-bears
new=$HOME/calperf/new/$game      # a new game: the chapters alone
copy=$HOME/calperf/games/$game   # the game as it is: chapters and saved state
mkdir -p $new $copy/_hockeymon
ln ~/Videos/$game/*.MP4 $new/    # same filesystem; ln -s from another
ln ~/Videos/$game/*.MP4 $copy/
(cd ~/Videos/$game/_hockeymon && cp -rp $(ls -A |
  grep -vx -e stitching-experiments -e workflows -e cluster-checks -e game-operation.yaml |
  grep -v -e '^hstream-job-' -e 'game-operation-') $copy/_hockeymon/)
```

That leaves out the experiment and workflow history, tens of gigabytes for
this game, and its job and ownership records. The copied state is about 5 GB.

Both runs start in the checkout after a release build (`./perf`). Timeline 3
is the CLI on the new game. `HM_GAME_DIR` is the directory that holds the
copy. Each line of stdout gets epoch seconds in front, which is the tool's
third input format. The run leaves the game calibrated: remove
`$new/_hockeymon` before repeating it, or the next run has nothing to solve.

```
out=/var/tmp/calperf/cli-1
mkdir -p $out/output $out/diagnostics
HM_GAME_DIR=$HOME/calperf/new HM_OUTPUT_WORK_DIR=$out/output \
HSTREAM_DIAGNOSTICS_DIR=$out/diagnostics \
  ./run.sh --game-id=$game --stitching-calibration-only --enable-sinks=FAKE -t=1 |
  python3 -c 'import sys, time; [sys.stdout.write(f"{time.time():.3f} {line}") for line in sys.stdin]' \
  > $out/cli.log
scripts/calibration_timeline.py $out/cli.log --steps
```

That run renders its maps, seam and panorama in process. With
`HM_STITCH_RENDERER=hugin` in its environment the same command renders them
with `nona` and `enblend`, as timeline 3 did. The render alone, without a
pipeline, is `bazel-bin/src/libs/stitching/panorama-render DIRECTORY` on a
directory that holds `autooptimiser_out.pto`, `left.png` and `right.png`: copy
those three out of a game's `_hockeymon` first, because the tool writes into
the directory it is given and refuses one that holds a published calibration.

Timeline 2 is the desktop on the copy with the saved state. A saved
configuration holds absolute paths, so the copy is bound over the game's own
path in a private mount namespace, and an empty directory over the game's
output directory: the run finds the copy where the game was and cannot reach
the real one. `sudo` drops the environment, so a script sets it. The values
are the game's own: four pairs at 00:04:30 and its saved leveling.

```
out=/var/tmp/calperf/ui-1
mkdir -p $out/empty $out/output $out/diagnostics $out/xdg-config
cat > $out/run.sh <<EOF
#!/usr/bin/env bash
export HOME="$HOME" PATH="$PATH" XDG_RUNTIME_DIR=/run/user/$(id -u)
export HM_GAME_DIR=$HOME/Videos HM_OUTPUT_WORK_DIR=$out/output
export HSTREAM_DIAGNOSTICS_DIR=$out/diagnostics XDG_CONFIG_HOME=$out/xdg-config
export QT_QPA_PLATFORM=xcb HSTREAM_UI_E2E_GAME_ID=$game
export HSTREAM_UI_E2E_CALIBRATION_COMPLETION_ONLY=1 HSTREAM_UI_E2E_CLEAN_CALIBRATION=1
export HSTREAM_UI_E2E_RUN_MODE=stitch-calibration HSTREAM_UI_E2E_TIMEOUT_MS=1200000
export HSTREAM_UI_E2E_CLEAN_FRAME_COUNT=4 HSTREAM_UI_E2E_CLEAN_REFERENCE_MS=270000
export HSTREAM_UI_E2E_CLEAN_LEVELING_ANGLES=0,-33.968,4.298
cd $PWD
exec xvfb-run -a bazel-bin/src/apps/hstream-ui/hstream_ui_test > $out/ui.log
EOF
chmod +x $out/run.sh
sudo unshare -m --propagation private bash -c "
  set -e
  mount --bind $copy $HOME/Videos/$game
  [ ! -d $HOME/hstream_output/$game ] || mount --bind $out/empty $HOME/hstream_output/$game
  exec setpriv --reuid=$(id -u) --regid=$(id -g) --init-groups -- $out/run.sh"
scripts/calibration_timeline.py $out/ui.log --steps
```

`ui.log` is the desktop's own log, which the test prints. A run that passed
holds `clean-leveling-applied=1` and
`Real cached calibration UI completion (stitch-calibration): PASS`. The split
inside each dialog in timeline 2 is not in that log: it came from sampling the
run's process tree in `/proc` every 50 ms.

`hstream_ui_test` takes three more variables in its clean-calibration case:
`HSTREAM_UI_E2E_CLEAN_FRAME_COUNT`, `HSTREAM_UI_E2E_CLEAN_REFERENCE_MS` and
`HSTREAM_UI_E2E_CLEAN_LEVELING_ANGLES=yaw,pitch,roll`, which types the angles
into the leveling dialog and accepts its preview instead of skipping. With the
angles set the case also answers the crop dialog only once its preview and
estimate have finished, and requires the saved framing to hold the angles. A
variable that is set but unusable fails the case. `HSTREAM_UI_E2E_TIMEOUT_MS`
can raise the case's 300 s limit. The case waits for the operations a game
load starts before it clicks Clean, and fails at once unless the log then
reports `stitching calibration clean complete`: a busy admission or a failed
helper only leaves a line in the log, a disabled button ignores the click, and
Play would then run on a game that was never cleaned. If Play opens the
ownership dialog, the case closes it and fails instead of blocking in the
click.

## Target

A full stitching calibration as close to 5 s as possible. The interval is the
one this document opens with: from pressing Play on an uncalibrated game to
the first stitched frame, without the time the operator spends answering
dialogs. What each step has to become:

| Step | Today | Budget |
| --- | ---: | ---: |
| `hstream-cli --clean` helper process | 1.0 to 3.2 s | 0, removed |
| Process start to the captured frames | 5.2 to 13.0 s | 2.0 s |
| Stills: download, encode what is kept, tag | 39.8 s | 1.5 s |
| Match features | 6.2 s | 1.0 s |
| Hugin project, optimizer, projection | 1.1 s | 0.5 s |
| Leveling dialog's own work | 7.1 s | 0.5 s |
| Crop dialog's own work | 15.2 s | 0.5 s |
| Maps, seam, panorama | 2.6 s | 1.5 s |
| Validate, hash, publish | 1.4 s | 0.3 s |
| Load the stitcher | 8.4 s | 0.5 s |
| Tear down and rebuild after the solve | 3.3 to 14.9 s | 0, no rebuild |
| Program mode: the timed mask pass | 22 to 28 s | 3.0 s |

The budgets add up to 8.3 s in Stitching Calibration mode and 11.3 s in
Program mode, not to 5 s. The table says where each step has to go. It does
not claim that 5 s is reached. The six rows of the solve (stills, features,
Hugin, maps, publication, stitcher load) are 5.3 s of it.

The budgets of the other six rows are provisional. Those steps have phase
boundaries only, and each needs its own records before it can be held to a
number.

Today's column is not one run. The solve's rows are timeline 3's and the
dialog rows timeline 2's, except the two rows the in-process render changed.
"Maps, seam, panorama" and "Validate, hash, publish" are the in-process run
with the game on NFS under
[The same solve as timeline 3](#the-same-solve-as-timeline-3); timeline 3
itself has 55.0 s and 1.5 s there, with `nona` and `enblend`. On local disk
the render is 1.5 s, which is its budget; the extra second on NFS is 2.0 GB
going over the wire. The ranges span the timelines: the helper at Play
took 1.0 s in timeline 2 and 3.2 s in timeline 1 (the Clean click's own helper
comes before Play), the process reached its frames in 5.2 s in
timeline 3 and in 13.0 s in timeline 1, and the rebuild took 3.3 s in timeline
2 and 14.9 s for the playback graph in timeline 1. The mask pass is the range
given under "What the time is spent on".
