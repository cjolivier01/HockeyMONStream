# Stitching calibration wall time

Where the time goes between pressing Play on an uncalibrated game and seeing
stitched video, measured on 2026-12-12 at master `2d24e2302` (calibration code
unchanged at `44b3d76c1`). Operator time inside the dialogs is excluded; the
machine work a dialog does before it can be used is not.

Host: `mini`, Ryzen 7 9800X3D (8 cores, 16 threads), RTX 5090, Hugin 2025.0.1,
enblend 4.2. Games are two GoPro cameras, 7680x4320 HEVC 10-bit at 59.94 fps,
seven chapters each, on an NFS 4.2 home over a 20 Gbit link (1.0 GB/s
sequential write).

## Three timelines

### 1. A new game, played in Program mode

These are two of the user's own runs, read from the UI run logs in
`~/hstream_output/<game>/runs/<run>/telemetry.hstream-run-ui-*.log`. Both use
four calibration pairs, AKAZE, general panini, a leveling and a manual crop.

| Step | caha-sdia-oilers, 11257x2950 | tv-14-2-p1, 15204x4992 |
| --- | ---: | ---: |
| UI runs `hstream-cli --clean` and waits | 3.2 s | 3.1 s |
| CLI start to four captured pairs | 9.7 s | 13.0 s |
| Write eight 16-bit PNGs, tag them with ExifTool | 46.9 s | 46.7 s |
| Reload the PNGs, AKAZE, select matches | 7.4 s | 5.9 s |
| `pto_gen`, `autooptimiser`, `pano_modify` | 1.4 s | 1.1 s |
| Leveling dialog (operator, plus its own work) | (50.2 s) | (28.9 s) |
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
dialog. Each dialog is answered as soon as it allows it. The game has a saved
frame selection, so Clean keeps its eight retained PNGs and nothing is captured
or tagged.

| At | Took | Step |
| ---: | ---: | --- |
| 0.0 s | 2.0 s | Clean button: `hstream-cli --clean`, UI blocked |
| 2.7 s | 1.0 s | Play: a second `hstream-cli --clean` |
| 3.8 s | 7.4 s | CLI start: configure, rink model for camera roles (1.5 s), audio sync, graph, seek to 00:04:30 |
| 11.5 s | 11.4 s | Read eight PNGs from NFS, AKAZE, inspection images |
| 22.8 s | 1.1 s | `pto_gen`, `autooptimiser`, `pano_modify` |
| 24.0 s | 6.8 s | Leveling dialog: hash, copy and decode the stills (3.7 s), preview `nona` (2.4 s) |
| 31.0 s | 1.8 s | Crop dialog |
| 33.0 s | 16.5 s | `nona` |
| 49.7 s | 14.7 s | `enblend` |
| 64.3 s | 1.0 s | Seam and map checks |
| 65.3 s | 10.2 s | Validate, hash, publish, load the stitcher |
| 75.6 s | 3.3 s | Tear down and rebuild the pipeline at 00:04:30 |
| 79.3 s | | First stitched frame |

### 3. Inside one solve

A new game with `hstream-cli --stitching-calibration-only --enable-sinks=FAKE`,
default framing (uncropped 16673x5418 canvas, no dialogs), game on NFS. These
are the `HSTREAM_TIMING` records described below.

| At | Took | Step |
| ---: | ---: | --- |
| 5.2 s | 9.7 s | Eight GPU downloads and PNG encodes, one after another (1.2 s each) |
| 14.9 s | 30.1 s | ExifTool: two `-ee` reads of the 11 GB chapters in parallel (8 to 10 s), then eight PNG rewrites two at a time (5 to 6 s each) |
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
  AKAZE itself is 0.33 s a pair.
- **`nona`, 16 to 32 s.** About 11 s of every run is one thread writing the
  coordinate maps. The remapped RGBA pixels, two thirds of the bytes, are read
  by `enblend` only: the stitcher reads the placement tags, the maps and the
  seam.
- **`enblend`, 15 to 25 s**, of which 3 to 6 s is LZW-compressing a
  `panorama.tif` that does not compress.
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
- **Dialogs.** Each one hashes, copies and decodes both 16-bit stills on the
  UI thread, then runs `nona` on the full-size stills for a 1600 pixel
  preview. The crop dialog also keeps Accept disabled until a CPU run of two
  models finishes, even for a manual crop.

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
| Rink model session | 1 for camera roles, 1 in the crop dialog (CPU), 1 for the mask | Never kept |

## Timing records

Calibration prints one record per timed step:

```
HSTREAM_TIMING scope=calibration step=tool ms=32160.4 detail=nona
```

`common/StepTiming` writes them (`ReportStepTiming`, `ScopedStepTimer`). They
are framed like every other `HSTREAM_` line, and the name does not contain
`HSTREAM_CALIBRATION`, so progress and failure readers do not match them. Timed
today: each calibration still written (`frame-write`), EXIF tagging
(`frame-exif`), each pair's reload and match (`feature-load`,
`feature-match`), every Hugin tool (`tool`), staged-map validation
(`canvas-validate`), publication (`publish-prepare`, `publish-commit`) and the
four parts of a stitcher load (`stitcher/load-validate`, `load-masks`,
`load-verify`, `load-gpu`).

`scripts/calibration_timeline.py LOG` prints the phases of a run and the sum
of each step, from a desktop run log, a diagnostics `events.log` or any capture
whose lines begin with epoch seconds; `--steps` lists every record in time
order. Operator time in the leveling, crop and scoreboard dialogs is shown and
kept out of the machine total.

## Reproducing

Never time the user's game directly: an aborted run leaves it claimed. Link the
chapters into a private root and point `HM_GAME_DIR` at it. For the UI flow the
copy is bound over the game's own path in a private mount namespace, so the
absolute paths saved in its configuration resolve to the copy.

`hstream_ui_test` takes three more variables in its clean-calibration case:
`HSTREAM_UI_E2E_CLEAN_FRAME_COUNT`, `HSTREAM_UI_E2E_CLEAN_REFERENCE_MS` and
`HSTREAM_UI_E2E_CLEAN_LEVELING_ANGLES=yaw,pitch,roll`, which types the angles
into the leveling dialog and accepts its preview instead of skipping.
`HSTREAM_UI_E2E_TIMEOUT_MS` now applies to that case too. The case also waits
for the operations a game load starts before it clicks Clean: a click during
one opens the ownership dialog and the test never ends.
