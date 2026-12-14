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

The tool splits the first row: Clean Stitching 2.0 s, 0.5 s between Clean and
Play that it counts as the operator's, then Play, 0.2 s before its helper and
1.1 s for the helper and the launch.

That row is gone since. The desktop invalidates in its own process,
through the library the helper called. The same flow on private copies of the
game, two runs with the helpers and ten without, with other jobs on the host:

| Interval | With the helpers | In process |
| --- | ---: | ---: |
| Clean click to `stitching calibration clean complete` | 2.08 and 2.12 s | 0.15 to 0.60 s |
| Play to the pipeline command | 1.29 and 1.25 s | 0.30 to 0.55 s |
| of which the cleanup itself, Clean and Play | inside the helpers | 0.13 to 0.57 s; 0.03 to 0.05 s |

Clean removes 14 files on NFS; Play then finds nothing left to remove. The
rest of Play's time is the saved rink map's validation and the calibration
plan. The saved configuration afterwards is the same but for the owner's
identifier, and so are the published project, stills and coordinate maps;
`nona`'s remapped pixels and `enblend`'s seam and panorama differ from run to
run with either desktop.

Clean's figure is the NFS server's time, which the helper paid as well: the
cleanup takes the game's locks, deletes those 14 files and writes the
configuration and the inventory there. It is not a bound. An eleventh run of
the flow, at a load average of 23 falling to 7, met a busy server: its
stitcher load took 68 s where it takes 6 to 8, Clean's cleanup 3.4 s and
Play's 0.10 s.

Each helper lasted a whole number of seconds because the process guard noticed
its exit only at its next one-second poll: `/bin/true` under the guard took
1.01 s. The guard now wakes when a child exits, and the same command takes
0.01 s. That matters for Stop and for the commands that are still processes.

The records of "Timing records" below split the two rows that follow it in the
table above. From the first of the runs in process, in seconds after the
Clean click:

| At | Took | Record |
| ---: | ---: | --- |
| 1.16 | 0.48 | `startup/process` |
| 1.64 | 1.01 | `startup/runtime-init` |
| 2.65 | 0.13 | `startup/assets`: the 281 MB rink model's hash |
| 2.78 | 0.10 | `startup/configuration` |
| 2.88 | 3.32 | `startup/stitching`: `roles` inferred 2.83 (`roles-model` 1.15, `roles-decode` 0.51 and 0.53, `roles-infer` 0.41 and 0.10), `sync` audio 0.33, `source-format` 0.04 |
| 6.21 | 0.08 | `startup/pipeline` |
| 6.29 | 3.42 | `startup/video`, of which `calibration/retained-frames` 3.21 |
| 9.71 | 0.30 | `startup/first-batch` |
| 95.34 | 0.29 | `calibration/completion` |
| 95.63 | 3.19 | `calibration/restart` rebuild: `restart-pause` 0.01, `restart-destroy` 1.04, `restart-create` 2.00, `restart-preroll` 0.14 |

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
| Cleanup of the stale calibration | 1 per Play that calibrates, 1 more per Clean | In the desktop's own process: 0.03 to 0.05 s where nothing is left to delete and 0.13 to 0.57 s for 14 files on NFS, in ten runs; 0.10 s and 3.4 s on a busy server. It was an `hstream-cli --clean` process, 1 to 3 s each. The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles, 1 in the crop dialog (CPU), 1 for the mask | Never kept |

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
name; a new reader that filters on text has to do the same. A reader that
compares two runs has to leave `ms=` out: `scripts/configurator_guard.py`
keeps each record's scope, step and detail, in order, and no detail holds a
time. Timed today: each
calibration still written (`frame-write`), EXIF tagging (`frame-exif`), each
pair's reload and match (`feature-load`, `feature-match`), every Hugin tool
(`tool`), staged-map validation (`canvas-validate`), publication
(`publish-prepare`, `publish-commit`) and the four parts of a stitcher load
(`stitcher/load-validate`, `load-masks`, `load-verify`, `load-gpu`).

The time around the solve has records too. The NVIDIA hstream-cli prints them
whether or not the desktop launched it, so a desktop log, a capture of the CLI
and a browser session hold the same rows. Its five query modes
(`--benchmark-backend`, `--program-batch-capabilities`,
`--tensorrt-runtime-info`, `--resolve-engine-path`, `--int8-sample-verify`)
print what their callers parse and no record, and neither does a launch it
refuses before the application starts (exit 78). The decode benchmark,
`--benchmark-decode` (`docs/decode-benchmark.md`), returns before the first
stage opens as well: it prints its own lines and no record. A launch that ends
before its first stage has ended prints none either: `--help`, `--version`, an
option the parser does not know, and the combinations the application refuses
right after parsing. The ROCm build's hstream-cli is another application and
prints none of them (`docs/amd-gpu.md`):

| Record | What it times |
| --- | --- |
| `startup/process` | From the kernel's start of the process to the start of `runtime-init`: exec, dynamic linking, the re-exec. The kernel counts the start in 10 ms ticks. The application holds the record until its options have parsed and prints it just ahead of `runtime-init`'s, so this one line is later than the end of what it times; the tool ends the row where `runtime-init` begins. |
| `startup/runtime-init`, `assets`, `configuration`, `stitching`, `models`, `pipeline`, `video`, `decoding` | Each startup stage, printed when the next begins. All but `runtime-init`, which the application's own start opens, are the stages `HSTREAM_STARTUP` names for the desktop. `video` holds the PAUSED preroll, so the stitcher's start is inside it. `decoding` ends at the request to play and reads near zero: the wait it announces is `first-batch`. |
| `startup/first-batch` | From the request to play to the first batch that leaves the sources. |
| `startup/optics`, `artifacts`, `roles`, `sync`, `source-format`, `bit-depth` | Inside `stitching`. `roles` says where Left and Right came from: `inferred` by the rink model, `named` by recordings that name their side, or `explicit` for lists the configuration already holds, the operator's and the ones an earlier start saved alike; a start that settles neither side leaves the initial `reused`. `sync` says `reused`, or the configured `stitching.sync_method` when the cameras are synchronized again: `audio`, `imu` or `auto`. `auto` tries the gyroscopes and falls back to audio, and the record does not say which of the two ran. |
| `startup/roles-model`, `roles-decode`, `roles-infer` | When the rink model decides the roles: the session, then each camera's frame and its inference. |
| `startup/teardown` | From the end of one pass's main loop to the next pass's configuration, where a run builds more than one pipeline: the graceful stop, the destruction of the graph and the reload of the configuration. The last pass of a run prints none. |
| `calibration/invalidate` | The cleanup of a stale calibration, detail `all` or `control-points`. The desktop writes the same record into its own log for a cleanup it runs itself, with `manual` for Clean Stitching and the number of files removed, also by a cleanup that then failed. |
| `calibration/retained-frames` | The check of retained stills when the stitcher starts. |
| `calibration/completion` | The check of the stitcher's completion message against the published generation. |
| `calibration/restart` | From that message to playback restarted, detail `kept` where the graph continues and `rebuild` where it is replaced. A rebuild also prints `restart-pause`, `restart-destroy`, `restart-create` and `restart-preroll`; `restart-create` holds the second stitcher load. |

A Program run of a new game builds three pipelines and prints `startup/teardown`
twice. One such run of the CLI, with other jobs on the host (load average 15
to 30), in seconds:

| Between | `teardown` | `stitching` | `pipeline` | `video` | `first-batch` |
| --- | ---: | ---: | ---: | ---: | ---: |
| Alignment and the mask pass | 1.25 | 2.70 | 0.17 | 7.44 | 0.11 |
| The mask pass and playback | 1.17 | 4.22 | 0.52 | 9.78 | 0.05 |

Each teardown is the fixed second in the destruction of the graph and little
else: the graceful stop took 0.05 s. `stitching` is the configuration again:
1.3 s for the bit depth of the fourteen chapters (`bit-depth`) and 1.0 and
2.7 s for the check of the saved artifacts (`artifacts`). `video` holds the
stitcher's load.

The capture of the frame a mask is made from and the dialogs' own work still
have phase boundaries only.

`scripts/calibration_timeline.py LOG` prints the phases of a run and the sum
of each step; `--steps` lists every record in time order and `--run N` reads
the Nth run of a log that holds several. It reads a desktop run log, the
desktop's diagnostics `events.log`, or a capture of the CLI's stdout whose
lines begin with epoch seconds and a fraction. hstream-cli's own diagnostics
`events.log` is not enough: it holds only what passes GLib's print handler,
which leaves out most stage records, the dialog records and every
`HSTREAM_TIMING` record. Its lines are filed under `stdout` and `stderr`; the
tool knows it by that and says so. A finished calibration without a feature
or canvas record is no sign of one: a Program run that only makes its rink
mask prints just that. Operator time in the leveling, crop and scoreboard
dialogs is shown and kept out of the machine total, together with whatever
the dialog computes in that interval.

A log is read as one run. The desktop opens a run with an `archive job log:`
line, the line that opens a cleanup or a `pipeline command` line, and the
clock starts at the first of them. A cleanup opens with
`stitching calibration invalidation`, or with
`stitching calibration clean command` in the log of an older desktop, which
ran `hstream-cli --clean` for it; both read the same way. A run log begins
with its `archive job log:` line, written at Play; whatever a session logged
before its run is the operator's. Clean and the Play that follows are one
run. The next such line after the run's pipeline command opens another run.
The desktop's `events.log` covers a whole session and can hold several: the
tool shows the first, lists the line and the time at which each one opens,
and reads another with `--run N`. A log without these lines, such as a
capture of the CLI, is one run from its first line.

Before the pipeline command the phases are the desktop's. `Clean Stitching`
runs to the `stitching calibration clean complete` line. From there to the
first line of Play is `between Clean and Play`: the operator's, and left out
of the machine total. The first line of Play is one that opens a run, or
`pipeline start waiting` or `stitching calibration required:`, which a Play
logs before it cleans. Clean reloads the controls after its last line, about
0.2 s that this counts as the operator's. Play is `Play before its cleanup`
up to the line that opens its cleanup and `Play's cleanup and launch` from
there, or `Play up to the pipeline launch` when it cleans nothing.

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
cleanup only leaves a line in the log, a disabled button ignores the click, and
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
| `hstream-cli --clean` helper process | removed; Play's cleanup in process takes 0.03 to 0.05 s | 0, removed |
| Process start to the captured frames | 5.2 to 13.0 s | 2.0 s |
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

The budgets of the other six rows are provisional. The start of the process
and the restart after the solve have their own records now; the two dialogs
and the mask pass have phase boundaries only, and need records before they
can be held to a number.

Today's column is not one run. The solve's rows are timeline 3's and the
dialog rows timeline 2's. The ranges span the timelines: the process reached
its frames in 5.2 s in timeline 3 and in 13.0 s in timeline 1, and the rebuild
took 3.3 s in timeline 2 and 14.9 s for the playback graph in timeline 1. The
mask pass is the range given under "What the time is spent on".

The helper's row holds what replaced it. The helper at Play took 1.0 s in
timeline 2 and 3.2 s in timeline 1. Play's own cleanup in the desktop's
process took 0.03 to 0.05 s in ten runs of timeline 2's flow, where the Clean
before it had left nothing to delete. The Clean click's cleanup, 0.13 to
0.57 s in those runs, comes before Play and is outside the interval.
