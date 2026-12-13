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

The CLI start row is that run's. Since then a start whose sources are
unchanged keeps the saved camera roles and offsets, so a Play that follows a
Clean no longer loads the rink model or synchronizes: from its start to the
retained frames the CLI took 2.0 s in a later run of this flow, and 6.0 and
7.1 s in two runs of master beside it ("The start of the process").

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
  seam.
- **`enblend`, 15 to 25 s.** Nearly all of it is OpenMP threads spinning
  while they wait. With `OMP_WAIT_POLICY=passive` in its environment the same
  cropped render takes 4.3 s instead of 15.6 s (7.8 CPU-seconds instead of
  177) and writes the same seam mask for the same inputs. `nona` does not
  change with it.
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
| Full `nona` and `enblend` | 1 per solve, 1 more per saved leveling or crop edit | The dialogs inside a solve come before the render. An edit saved afterwards is a reframe: maps, seam and panorama are built again and the rink mask and scoreboard are invalidated. Leveling and crop saved separately are two reframes. |
| PNG encode, ExifTool rewrite, PNG decode | 8 each | Four pairs, six of the eight discarded |
| Decode of `left.png` and `right.png` | 2 in the matcher, 2 per `nona` run, 2 per dialog | Every tool starts from the files |
| SHA-256 of the 624 MB generation | 6 per solve, 17 with the mask and playback passes, 8 per reframe | NFS only |
| Stitcher load with snapshot | 2 in calibration mode, 3 in Program mode | One per pipeline |
| Pipeline build and configuration | 2 in calibration mode, 3 in Program mode | Alignment, mask, playback |
| `hstream-cli --clean` | 1 per Play that calibrates, 1 more per Clean | The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles unless the game's source record still vouches for them, 1 in the crop dialog (CPU), 1 for the mask | Never kept |

## The start of the process

Before its first frame a start reads GStreamer's plugin registry, decides
which camera is Left, synchronizes the two and reads every chapter's format
and bit depth. Each of these was done again by starts that had nothing new to
find, and three changes stop that. The figures are from 2026-12-12 and 13 on
`mini`, on private copies of caha-golden-bears, fourteen chapters. "Before" is
master `e443e2b70`, built from `fdb78dbda`, which has the same code. "After"
is the same tree with the changes. Other jobs shared the host throughout. The
load beside a run is the one-minute average when it began, and several runs
in a row are listed in order.

**The plugin registry of a managed run.** A desktop run that writes an archive
or telemetry stages its runtime inside the run. Its registry was created
there, empty, so the first process of every such run scanned all 312 plugin
files. The desktop now names the registry directory of its other launches to
that process ([user-storage.md](user-storage.md#plugin-registries)). "First
record" runs from the CLI's first line, `HStream diagnostics`, to its first
startup record. The scanner's columns are how long the plugin scanner lived
and the CPU time it used.

| Launch | Load | First record | Scanner | Scanner CPU |
| --- | --- | ---: | ---: | ---: |
| Managed desktop run, before | 12.7, 11.7, 11.5 | 2.27, 2.02, 1.67 s | 2.2, 2.0, 1.6 s | 2.6, 2.5, 2.3 s |
| Managed desktop run, after | 18.0, 26.6, 21.3 | 1.75, 0.47, 0.24 s | 1.6, 0.4, 0.1 s | 1.0, 0.4, 0.4 s |
| The same in turns, before | 10.4, 12.0, 20.7 | 2.72, 1.93, 2.21 s | 2.7, 1.9, 2.2 s | 2.4, 2.3, 2.3 s |
| The same in turns, after | 9.9, 16.5, 22.9 | 0.70, 0.15, 1.12 s | 0.6, 0.1, 1.0 s | 1.2, 0.1, 0.6 s |
| CLI alone with a new runtime cache, before | 6.2, 8.1, 7.7 | 1.70, 1.81, 3.32 s | 1.7, 1.8, 3.3 s | 2.3, 2.2, 2.4 s |
| The same with the directory named, after | 8.9, 7.7, 11.3 | 0.19, 0.18, 0.41 s | 0.1, 0.1, 0.2 s | 0.3, 0.1, 0.3 s |

The kernel starts the process before that first line: exec, dynamic linking
and the re-exec, which are the same before and after. Counted from there, the
six runs that took turns reached their first record after 2.94, 2.17 and
2.53 s before and 1.00, 0.41 and 1.60 s after.

A whole scan is 2.2 to 2.6 CPU-seconds, so its wall time follows the load.
What a source build has left to scan is the five plugins it stages again for
each launch, 0.1 to 0.4 CPU-seconds. The first managed run of each "after" row
used more, 1.0 and 1.2 CPU-seconds. The `vaapi` plugin names `DISPLAY` among
the things it depends on, and GStreamer scans such a plugin again when the
variable differs from the last writer's; a probe on a copy of the registry
showed that. It fits both runs, each the first under its Xvfb display after
launches under another or none, but what they scanned was not logged. A
desktop session launches all its runs with one `DISPLAY`, and the runs in
turns were each given one X display number for that reason. The last of them
still scanned for 0.6 CPU-seconds, at a load of 23, and what it scanned was
not looked into: other checkouts on this host launch the same build
configuration and share the registry file. With GStreamer's plugin loading
log on, the CLI of a managed run loaded the same sixteen plugin files before
and after; its scanner loaded 312 files before and the five staged ones
after.

**Camera roles and offsets.** Clean, then Play, as in timeline 2. A Play that
followed a Clean loaded the rink model, decoded a frame from each camera and
synchronized again, whatever the game had saved. With
`game.stitching.source_identity`
([camera-source-starts.md](camera-source-starts.md#what-saved-roles-were-inferred-from))
a start whose sources are unchanged keeps the saved roles and offsets. The
stage is the time between the CLI's `stitching` and `models` breadcrumbs:

| Start | Load | Roles | Synchronization | Stage |
| --- | --- | ---: | ---: | ---: |
| Before | 4.4, 8.6, 3.5, 5.1 | inferred | audio | 3.62, 3.47, 3.52, 4.75 s |
| After, no record yet | 5.8, 10.2, 23.6, 11.4 | 3.04, 2.69, 4.39, 3.34 s | 0.15, 0.51, 1.10, 0.16 s | 3.38, 3.44, 5.74, 3.67 s |
| After, the next Clean and Play | 11.5, 6.8, 26.9, 6.5, 6.7 | 18, 20, 66, 35, 26 ms | none | 0.19, 0.30, 0.40, 0.25, 0.18 s |

The last two runs of the first row and the last of each other row are one
batch: two Clean and Play in a row on master, then two with the change, each
pair on its own copy. Master inferred and synchronized in both of its runs.
With the change the first run did and wrote the record, and the second kept
the roles and the offsets `1.062687` and `0` and left the record as it was.
`scripts/calibration_timeline.py` puts "start to captured or retained frames"
at 6.0 and 7.1 s for master's two runs, and at 6.3 and 2.0 s with the change.
The `roles` figures of the first two runs in the second and third rows leave
out the search for the game's recordings, which the record counts since.

A new game does the work of the second row once: 2.50, 2.95, 3.83 and 2.76 s
for the roles and 0.47, 0.14, 0.52 and 0.48 s to synchronize, at loads of 7.4,
5.9, 6.7 and 6.0. A second start of the third of those games kept them in
18 ms. Its resolved pipeline configuration is the first start's.

The test's Clean keeps the game's frame selection, so the record stays. A
Clean with no selection to keep removes it with the offsets, and the next
start does the work of the second row. The runs that kept their results for
comparison, three before and eight after, have one hash each for the Hugin
project, the coordinate maps, both stills and the canvas provenance. The
remapped images, the seam and the panorama differ between any two runs, two
of one build included.

**Source bit depth.** With the stitcher's precision on `auto`, every
configuration pass asked GStreamer's discoverer for each chapter's bit depth,
and the discoverer builds a decoder to answer. The depth is in the track
header that `ReadCameraTrackFormat` already reads for the frame size and
rate, and a chapter's header is now read once per process. Master prints no
record of this step, so "before" here is the changed tree made to ask the
discoverer about every chapter, as master does:

| Run | Load | `source-format` | `bit-depth` | Decoders built to decide |
| --- | --- | ---: | ---: | ---: |
| New game, one pass, before | 16.5, 10.1, 13.8 | 54, 134, 129 ms | 1331, 1303, 1362 ms | 14 |
| New game, one pass, after | 10.0, 6.9, 13.2, 5.9, 7.4, 6.7 | 122, 46, 103, 43, 42, 121 ms | 0.1 ms | 0 |
| One game in turns, before | 14.7, 14.7, 15.5 | 68, 58, 61 ms | 1404, 1407, 1374 ms | 14 |
| One game in turns, after | 15.8, 14.7, 15.5 | 159, 61, 55 ms | 0.2, 0.1, 0.1 ms | 0 |
| Program mode, three passes, before | 8.7 | 122 + 360 + 101 ms | 1337 + 2549 + 1357 ms | 42 |
| Program mode, three passes, after | 4.4 | 139 + 0.1 + 0.1 ms | 0.1 + 0.1 + 0.1 ms | 0 |

The decision line and the resolved pipeline configuration are the same before
and after. A new game calibrated from the command line reached its frames in
5.9 s on master, with fourteen decoders opened before the precision was
decided, and in 4.9 s with the change, with none. A game whose precision is
saved as on or off never asked: caha-golden-bears as its owner left it is one,
so the desktop runs above print `detail=forced`. Only the configurator
changed. Camera Experiments decides the precision of its original-camera
graph by itself and still asks the discoverer about every chapter.

The header's depth is taken for H.264 and HEVC only, which is what the
cameras record, and only where FFmpeg has a decoder of its own for the codec.
Any other recording is put to the discoverer as before. The Jetson's FFmpeg
has no HEVC or H.264 decoder of its own and its header names a hardware
wrapper's 8-bit output for a 10-bit chapter, so there the discoverer answers
every time and nothing is saved.

`configurator_rink_mask_precision_test --compare-source-bit-depth FILE...`
prints both answers for each file and fails if any differ. It was run over
every video file under `~/Videos`, 1,463 after links to one file are counted
once, at loads of 5 to 12. The two agree on 1,401: 1,148 HEVC files, 405 of
them 10-bit, and 253 H.264 files. All 185 chapters in `camN` directories are
among them. For 34 files of other codecs the header states no depth and the
discoverer says 8 bits. Neither reads 27. The one difference is an 8-bit HEVC
clip, not a camera chapter, for which the discoverer has no answer: it gives
up at its three-second limit, three times of three when asked again by
itself.

A source the discoverer gives up on counts as unknown, and one unknown source
turns the automatic choice off. For a recording the discoverer never reads
the two now differ: an 8-bit one leaves the choice off either way, as that
clip does, and a 10-bit one would turn it on where it used to stay off. None
of the 405 10-bit files is one. The tool's discoverer uses software decoders.
In an earlier pass over part of the files, 1,061 paths three directories
deep, at loads of 19 to 59, it gave up on 13 more that it reads on a quieter
host, five of them 10-bit GoPro chapters, while the header's answers stayed
the same. The application's discoverer plugs the hardware decoder and was not
put under that load.

The four steps have records under `scope=startup`. `roles` says where Left
and Right came from: `inferred`, `reused` for saved roles the start keeps,
`explicit` for the operator's, or `named` for recordings that name their side.
It runs from the saved selection to the settled roles, so it holds the search
for the game's recordings as well as the record's check or the inference.
`sync` has the method that ran, or `reused`. `source-format` has no detail.
`bit-depth` has `header`, `probed N` for the chapters the discoverer was asked
about, or `forced`.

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
(`tool`), staged-map validation (`canvas-validate`), publication
(`publish-prepare`, `publish-commit`) and the four parts of a stitcher load
(`stitcher/load-validate`, `load-masks`, `load-verify`, `load-gpu`), and four
steps of the start (`startup/roles`, `sync`, `source-format`, `bit-depth`; see
"The start of the process"). The rest of process start to the first frame,
pipeline teardown and rebuild, the mask pass and the dialogs' own work have
phase boundaries only.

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

"The start of the process" uses the same runs. Run the desktop script twice
on one copy without restoring its state: the first start writes the game's
source record, and the second prints `HSTREAM_TIMING scope=startup step=roles`
with `detail=reused`. The CLI's own `breadcrumbs.log`, in its directory under
`$out/diagnostics`, stamps `process started` and each `startup` stage in epoch
milliseconds: the first of them after `process started` is the first startup
record, and `stitching` to `models` is the stage the roles and offsets are
settled in. A managed run is the same script without the completion and
clean variables, with `HSTREAM_UI_E2E_OUTPUTS=archive-stitched`,
`HSTREAM_UI_E2E_RECORD_MS=1500` and `HSTREAM_UI_E2E_VISUAL_VERIFIER` naming
the built `hstream_ui_visual_verifier`. The header and the discoverer are
compared by
`bazel-bin/src/apps/hstream-cli/configurator_rink_mask_precision_test --compare-source-bit-depth FILE...`,
which only reads.

## Target

A full stitching calibration as close to 5 s as possible. The interval is the
one this document opens with: from pressing Play on an uncalibrated game to
the first stitched frame, without the time the operator spends answering
dialogs. What each step has to become:

| Step | Today | Budget |
| --- | ---: | ---: |
| `hstream-cli --clean` helper process | 1.0 to 3.2 s | 0, removed |
| Process start to the captured frames | 2.0 to 13.0 s | 2.0 s |
| Stills: download, encode what is kept, tag | 39.8 s | 1.5 s |
| Match features | 6.2 s | 1.0 s |
| Hugin project, optimizer, projection | 1.1 s | 0.5 s |
| Leveling dialog's own work | 7.1 s | 0.5 s |
| Crop dialog's own work | 15.2 s | 0.5 s |
| Maps, seam, panorama | 55.0 s | 1.5 s |
| Validate, hash, publish | 1.5 s | 0.3 s |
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
dialog rows timeline 2's. The ranges span the timelines: the helper at Play
took 1.0 s in timeline 2 and 3.2 s in timeline 1 (the Clean click's own helper
comes before Play), and the rebuild took 3.3 s in timeline 2 and 14.9 s for
the playback graph in timeline 1. The process reached its frames in 13.0 s in
timeline 1, and in 2.0 s in the later Clean and Play under timeline 2's table,
whose roles and offsets were kept and whose stills were retained. A new game
took 4.9 s with the source bit depth read from the track header, 5.9 s on
master beside it and 5.2 s in timeline 3. The mask pass is the range given
under "What the time is spent on".
