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
while other jobs used some of the CPU. The stitcher load was changed after
those runs and timed again the same day on master `e443e2b70`: the last row
of timeline 3, "The stitcher load on NFS" and the load row of the target are
from those runs.

The three timelines were taken before the maps, the seam and the panorama
were rendered in process. Their `nona` and `enblend` rows are what
[Maps, seam and panorama in process](#maps-seam-and-panorama-in-process)
replaces, and that section holds the runs made since.

## Three timelines

Timelines 1 and 2 were taken before the stills path changed (timeline 3). Their
rows for writing, tagging and reloading the stills are what that change removed
from a solve that captures its frames. A solve from retained PNGs, as in
timeline 2, now decodes them four pairs at a time. That flow has not been run
again in the desktop. A CPU harness around `configure_stitching`, with eight
retained 8K stills on NFS and the page cache dropped, spent 3.1 and 3.2 s in
two runs where timeline 2 has 9.9 s: 0.8 s decoding, 0.7 s in AKAZE, and
1.7 s on the inspection images and the published match inputs, one pair after
another.

That harness is not in the repository, so its three figures here cannot be
repeated from a checkout: this one, the cost of retaining a plan's stills and
the harness memory peaks below. It was a scratch program that called
`configure_stitching` with copies of two real 8K stills, as image readers or
as a retained plan, with scripts in place of Hugin's tools so that it stopped
at the first solve attempt, and printed the timing records and its own
resident size. The time to encode eight stills at once, under "Stills are
written when something reads them", came from another scratch benchmark and
cannot be repeated from a checkout either.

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

The capture and mask rows are from before the changes described under
[The mask pass](#the-mask-pass), and each teardown in these timelines still
waited out its fixed second.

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
| 30.1 s | 15.2 s | Crop dialog: hash, copy, `pano_modify` (3.3 s), preview `nona` (3.0 s), ice and scoreboard models on the CPU (8.8 s) |
| 45.2 s | 0.4 s | `pano_modify` for the crop |
| 45.6 s | 21.6 s | `nona` |
| 67.2 s | 14.7 s | `enblend` |
| 81.9 s | 0.8 s | Seam and map checks, hash, publish |
| 82.7 s | 8.9 s | Load the stitcher: validation with snapshot 7.8 s, masks 0.2 s, verification 0.8 s |
| 91.7 s | 3.3 s | Tear down and rebuild the pipeline at 00:04:30; the second load takes 1.7 s |
| 95.0 s | 0.4 s | Playback has restarted; the first frame reaches the preview |
| 95.4 s | | First stitched frame |

An earlier run of the same flow on a quieter host took `nona` 16.5 s and
`enblend` 14.7 s. The two stitcher loads of this timeline, 8.9 s and 1.7 s,
were measured before the load was changed, and this flow was not timed again.

The two `pano_modify` rows are records of 0.45 s and 0.37 s, and most of each
was the way tools were started and waited for: see "Starting a tool". The same
two commands, on a project of this game on NFS and from a caller that holds
5.5 GB, take 0.06 s each as tools are started now and took 0.40 s and 0.23 s
as they were started then. This flow has not been run again in the desktop
since that changed.
The two dialog rows are that run's. Since then the dialogs time their own
work, a solve's Use crop no longer waits for the crop preview or the Auto
estimate, and the dialogs' digests of the stills come from OpenSSL instead of
QCryptographicHash. The same flow on the same host later that day, from the
dialogs' own records, in a build that only adds the records and in the build
with both changes (one run each, load averages 6 to 12 from other jobs):

| Step | Records only | Now |
| --- | ---: | ---: |
| **Leveling dialog, from ready to answered** | **6.3 s** | **5.0 s** |
| Snapshot: hash, copy, hash the copy, decode both stills (`leveling-open`) | 3.09 s | 2.28 s |
| Preview: two `pano_modify`, `nona` on the full-size stills (`leveling-preview`) | 2.52 s | 2.51 s |
| Check at Use angles: hash (`leveling-accept`) | 0.54 s | 0.08 s |
| **Crop dialog, from ready to answered** | **13.7 s** | **0.4 s** |
| Snapshot: hash, copy, hash the copy (`crop-open`) | 1.17 s | 0.23 s |
| Preview: `pano_modify`, `nona` (`crop-preview`) | 2.52 s | not waited for |
| Auto estimate, two models on the CPU (`crop-estimate`) | 9.38 s | not waited for |
| Answer at Use crop: check (hash), stop the render (`crop-accept`) | 0.55 s | 0.11 s |
| Calibration applying an answer (`prompt-apply`), each | 0.03 s | 0.03 s |

What is left of the leveling row is the copy and decode of both stills in its
snapshot, and `nona` reading them again for the preview that Use angles
requires.

The crop row is the solve's prompt, which is the one the target counts. The
same dialog opened on a saved game, from **Adjust crop…** or for the crop
review before Play, still keeps Use crop disabled while its preview is
rendered and while its estimate runs, as it did before and as the browser's
saved editor does: the two steps that took 2.52 s and 9.38 s in the solve's
dialog above. Of the time before it can be answered, only the digests are
faster there. That editor was not timed on its own.

A second pair of runs that evening, on another private copy while other jobs
loaded the host more (load averages 16 to 28), took 8.5 s and 15.6 s for the
two rows on the unchanged master and 5.1 s and 0.4 s with the changes.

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
are the `HSTREAM_TIMING` records described below. At `2d24e2302`:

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
| 109.4 s | 3.9 s | Load the stitcher: snapshot on local scratch 1.8 s, its checks and hash 0.9 s, masks 0.5 s, verification 0.6 s, GPU 0.1 s |

The same run on local disk loads the stitcher in 0.9 s; everything else is
within a few seconds of the NFS figures. `enblend` took between 10 and 30 s
over nine runs with the same stills and control points.

The first four rows are the 46.0 s from the captured frames to Hugin's first
tool; a run of the same command just before the stills path changed took
46.9 s there. They now take 3.0 s, in each of two runs, and the solve
publishes the same bytes: `left.png`, `right.png`, `hm_project.pto` and
`autooptimiser_out.pto` have the SHA-256 of the earlier run's. Counted from
the captured frames:

| At | Took | Step |
| ---: | ---: | --- |
| 0.0 s | 8 ms | Read the configuration. The eight frames' metadata is read from their two chapters on another thread, 0.3 to 1.0 ms a frame |
| 0.0 s | 0.35 s | Eight GPU downloads, 41 to 45 ms each |
| 0.4 s | 0.7 s | AKAZE on the four pairs at once (0.29 s for a pair on its own) |
| 1.1 s | 1.2 s | Encode the representative pair's two PNGs, side by side |
| 2.3 s | 0.7 s | Tag the two PNGs, side by side |

The two chapters are GoPro's, so each frame's metadata comes from its chapter
(`frame-exif-native`) and nothing waits for ExifTool. A chapter the native
reader does not take is read by ExifTool beside the same steps, and the first
tagged still waits for that read: with both chapters forced through ExifTool
(`HSTREAM_FRAME_EXIF_READER=exiftool`) the same run took 9.9 s here, with
the read at 9.1 and 9.2 s. Earlier runs of that path took 9.7 to 10.5 s
undisturbed and 13.9 to 22.6 s on a busier host, everything but the wait
being 3.1 to 4.2 s. Both paths publish the same bytes.

The three short tools of the 51.4 s row now take 0.16 s together, which is
what their processes take: see "Starting a tool".
The load row is from a later run of the same command. In the run of the rows
above it the load took 8.4 s: validation with snapshot 5.9 s, masks 0.4 s,
verification 1.9 s, GPU 0.1 s. The same run on local disk loads the stitcher
in 0.9 s; everything else is within a few seconds of the NFS figures.

## What the time is spent on

- **Frame metadata: milliseconds from a GoPro chapter.**
  `frame_exif::ReadGoproRangeMetadata` reads one frame's metadata from the
  chapter's own metadata track and gives the tags ExifTool's read gives. The
  eight frames of timeline 3 took 0.3 to 1.0 ms each, on another thread
  while the frames were downloaded. `docs/calibration-frame-exif.md` says what
  the reader takes and how it was compared.
- **ExifTool's metadata read, for every other chapter: 7 to 10 s cached, up
  to minutes not.** The `-ee` read parses a whole chapter's telemetry to tag
  one frame. It is one thread of Perl: 7.6 s of CPU for 30 MB read from the
  11 GB file on an idle core. For frames from one chapter of each camera it
  starts with calibration and runs beside the downloads, the matching and the
  encode. It is slower beside them than alone: 9.0 s of wall time and 8.4 s
  of CPU for each chapter's process in the quietest run, against 7.7 s and
  7.6 s when nothing else ran, and 21.5 s of wall time in the run taken while
  the host was busiest. A chapter that has not been read recently makes it
  wait for the data, which is what a first calibration meets: eight such
  chapters, read three at a time while other jobs ran, took 9.8, 11.0, 21.1,
  24.6, 34.9, 62.9, 72.8 and 108.5 s. The writer stops a read at 90 s and
  leaves that chapter's stills untagged. Frames from more chapters, as
  end-relative samples are, are read ahead only when every still is tagged:
  a plain solve reads the two chapters of the pair it publishes once that
  pair is known. With four samples from four chapter pairs that ExifTool
  read, writing and tagging the solve's stills took 12.1 s that way, and
  46.6 s when all eight chapters were read. With the native reader that step
  takes 0.6 s: two reads of under a millisecond and the tag. The eight seeked
  stills of such a run take 31 to 40 s to write, which nothing here changes.
- **ExifTool's PNG rewrite, 0.6 s.** It took 5 to 6 s a still because ExifTool
  checked every chunk's CRC in Perl. With `-fast` it writes the same bytes in
  0.25 s run by hand and in 0.4 to 1.0 s inside calibration, on local disk as
  on NFS.
- **Stills are written when something reads them.** The four pairs are
  consecutive frames, 50 ms of video: nothing sets
  `calibration-sample-span-ns`. The matcher, which shrinks a frame to 1920
  pixels of 8-bit gray, takes them from memory, and only the pair a Hugin
  attempt reads is encoded and tagged. A selected-frame plan or match
  inspection keeps every still: those are encoded on up to eight threads
  (eight at once took 1.4 s on local disk in a benchmark, one took 1.0 s) and
  tagged two at a time, and the matcher takes the frames that were downloaded
  for them. A larger set is matched from its stills, decoded four pairs at a
  time, as retained and writer-made stills are.
- **Host memory, 2.2 GiB above the idle pipeline while pairs are matched.**
  At most eight frames are in memory: 1.6 GB of 16-bit frames, or 1.1 GB of
  8-bit frames with their alpha channel and 0.8 GB of the matcher's copies
  without it. The four matchers that run beside each other allocate on top of
  that. `hstream-cli`'s resident size went from 4.1 GiB with the frames
  captured to 6.3 GiB during matching; the whole run peaked at 5.25 GiB
  before. In the CPU harness the peak was 2.8 GiB above the process before
  calibration for a plain solve and 3.0 GiB with every still kept or retained.
- **Retaining a plan's stills, 6 to 20 s.** `PublishPlayerFrameInputs` copies,
  hashes, decodes for a thumbnail and syncs the eight stills one after
  another. In the CPU harness that took 6 s on local disk and 20 s on NFS,
  after 1.8 s for the downloads and encodes.
- **`nona`, 16 to 32 s.** About 11 s of every run is one thread writing the
  coordinate maps. The remapped RGBA pixels, two thirds of the bytes, are read
  by `enblend` only: the stitcher reads the placement tags, the maps and the
  seam.
- **`enblend`, 10 to 30 s.** Nearly all of it is OpenMP threads spinning
  while they wait. With `OMP_WAIT_POLICY=passive` in its environment the same
  cropped render takes 4.3 s instead of 15.6 s (7.8 CPU-seconds instead of
  177) and writes the same seam mask for the same inputs. `nona` does not
  change with it.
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
- **The mask pass, 22 to 28 s in those logs.** A second pipeline for one
  frame: about 10 s to tear down, configure and build its graph, then the
  capture of the frame and the mask. Those two took 12 to 13 s in the logs
  and 16 s on a 16673x5418 canvas, where they take about 6 s now
  ([The mask pass](#the-mask-pass)). The rink model's session is created
  again, beside the capture.
- **NFS, about 4 s for the stitcher load after a solve, down from 8 to 11 s.**
  A game on NFS never takes the bindings fast path, so each identity check
  hashes the generation again (1.32 GB on the uncropped canvas, 624 MB on the
  cropped one), and a load decodes a private copy of the artifacts. What is
  left is one read of the generation from the server, two hashes from memory,
  one seam decode by the checks, and hm-cupano's own decode of the seam and
  the maps; see "The stitcher load on NFS" below. The work needed is about
  0.5 s. A calibration loads two or three times, 2.5 s each after the first,
  and every later Play loads once. Those figures hold while the kernel
  reclaims no pages during the load: the published files and the copy, about
  2.6 GB for this generation, have to stay in the page cache until the
  verification. With other jobs making this host reclaim memory, loads of 6
  to 19 s were recorded. A managed run on shared storage keeps its copy in
  the game and takes 5.2 to 7.4 s. These are the figures of a generation
  `nona` and `enblend` rendered, or one in the classic form. An in-process
  render's generation is 25 MB, its first load takes the renderer's images in
  0.2 to 0.3 s and a later one reads the files in 0.6 s
  ([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)).
- **The mask pass, 22 to 28 s.** A second pipeline for one frame. The frame
  is copied to the host a row at a time into a one-row-per-strip Deflate TIFF
  with an `fstat` per row (6 to 24 s in the logs); `s.png` is encoded twice
  and decoded twice; the 281 MB rink model is loaded again.
- **Graph and configuration passes.** Each pass configures again (2 to 17 s
  in the logs). Every teardown also waited out a fixed second, which is gone
  ([Teardown](#teardown)).
- **Dialogs, 22 s.** Each one hashes, copies and decodes both 16-bit stills
  on the UI thread, then runs `nona` on the full-size stills for a 1600 pixel
  preview. The crop dialog also keeps Accept disabled until a CPU run of two
  models finishes (8.8 s), even for a manual crop.
- **Starting a tool, 0.2 to 0.4 s a call in these timelines, now under a
  millisecond.** Every Hugin tool the solver runs and every ExifTool run paid
  for a copy of the calling process's page tables and for one or two 100 ms
  waits after the tool had gone. See "Starting a tool".
  in the logs) and waits out a fixed second at teardown.
- **Dialogs, 22 s then and 5.4 s now.** Each one hashes and copies both
  16-bit stills on the UI thread, and the leveling dialog decodes them. Each
  pass over the stills took 0.55 s with QCryptographicHash and takes 0.08 s
  with OpenSSL. The leveling dialog then runs `nona` on the full-size stills
  for a 1600 pixel preview, which Use angles requires. The crop dialog kept Use
  crop disabled until its own preview (3.0 s) and a CPU run of two models
  (8.8 s) had finished, even for a manual crop. In a solve it no longer waits
  for either: its row is the snapshot it loads before it can be answered, the
  check it makes at Use crop and stopping its render. Opened on a saved game
  it still waits for both.

## What runs more than once

| Work | Times | Why |
| --- | ---: | --- |
| Full `nona` and `enblend` | 1 per solve, 1 more per saved leveling or crop edit | The dialogs inside a solve come before the render. An edit saved afterwards is a reframe: maps, seam and panorama are built again and the rink mask and scoreboard are invalidated. Leveling and crop saved separately are two reframes. |
| PNG encode | 2 for each pair a solve attempt reads; 8 with a plan or match inspection, and for a writer-made set | A reader's frame becomes a file when an attempt reads it or something keeps it. Writers make their files before matching |
| ExifTool rewrite | 2 for each pair a solve attempt reads; 8 with a plan or match inspection | A still is tagged before an attempt reads it or before it is kept. The rest stay untagged |
| Read of a frame's metadata from its GoPro chapter | 8 when the frames come from one chapter of each camera or every still is tagged; otherwise 2 for each pair a solve attempt reads | Milliseconds each. A frame is read once |
| ExifTool read of a chapter | None for a GoPro chapter the native reader takes. For any other: 2 for frames from one chapter of each camera; otherwise 2 for each pair a solve attempt reads, or every chapter with a plan or match inspection | Only a tagged still needs its chapter |
| GPU download of a calibration frame | 8, and 2 more for each fallback pair that is tried | Only the frames of the pair with the most matches stay in memory for their stills |
| Decode of `left.png` and `right.png` | 2 per `nona` run, 2 per dialog; 8 in the matcher for retained or writer-made stills | Every tool starts from the files |
| Full render of maps, seam and panorama | 1 per solve, 1 more per saved leveling or crop edit | The dialogs inside a solve come before the render. An edit saved afterwards is a reframe: maps, seam and panorama are built again and the rink mask and scoreboard are invalidated. Leveling and crop saved separately are two reframes. In the timelines the render is `nona` and `enblend`. |
| PNG encode, ExifTool rewrite, PNG decode | 8 each | Four pairs, six of the eight discarded |
| Decode of `left.png` and `right.png` | 2 in the matcher, 2 per render, 2 per dialog | Every tool starts from the files, and so does the in-process render |
| Decode of `left.png` and `right.png` | 2 in the matcher, 2 per `nona` run, 2 in the leveling dialog | Every tool starts from the files |
| SHA-256 of the 624 MB generation | 6 per solve, 17 with the mask and playback passes, 8 per reframe | NFS only |
| Decode of `left.png` and `right.png` | 2 in the matcher, 2 per `nona` run, 2 per dialog | Every tool starts from the files |
| SHA-256 of the whole generation | 4 in a calibration-mode CLI run, 16 in a Program-mode run up to the scoreboard selector | NFS only. Counted in from-scratch runs on the 1.32 GB generation with a preloaded counter on OpenSSL's digest calls, 0.55 to 0.75 s a pass, all from memory since the snapshot moved to local disk. Calibration mode: publication, the load's two, the completion message. Program mode: publication; two per load, six in all; two completion messages; the configurator three times (each reconfiguration's validation and the timed-mask input check); the mask pass three times (the stitcher's output check, `create_field_mask`, the rink profile save); the scoreboard selector once. A reframe was not counted. A compact generation is 25 MB a pass, and the load that takes the renderer's images hashes once, in its verification, not twice ([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)) |
| Stitcher load with snapshot | 2 in calibration mode, 3 in Program mode | One per pipeline |
| Pipeline build and configuration | 2 in calibration mode, 3 in Program mode | Alignment, mask, playback |
| `hstream-cli --clean` | 1 per Play that calibrates, 1 more per Clean | The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles, 1 in the crop dialog (CPU), 1 for the mask | Never kept. The mask's is created while its frame is captured |

## The mask pass

A Program run whose timed rink mask is missing builds a pipeline of its own
for one frame. It stitches the pair at `stitching.rink_mask_frame_time`, keeps
that frame's panorama as it is before rotation and tone, the mask's retained
input (`_hockeymon/rink-mask-input/<id>/input.tiff`), runs the rink model on
it and publishes the mask. The pipeline figures below are from clones of one
calibrated copy of caha-golden-bears with default framing (16673x5418 canvas,
722 MB of half-float pixels), game on NFS, run with
`hstream-cli --enable-sinks=FAKE -t=1`, so that the mask is the only thing
missing; `HM_NO_SCOREBOARD=1` keeps such a run from waiting at the scoreboard
dialog. Other jobs were using the host; a figure is the range over at least
three runs, and every run published the same `rink_mask_0.png` and `s.png`,
byte for byte. The earlier column is master before the change, at `5349c064e`
and at `e443e2b70`, whose mask code is the same. Later runs spread wider: of
six, three took 6.14 to 6.41 s from the mask frame to the mask and three took
10.35 to 12.53 s with every step slower, while other jobs were building and
running on the host.

### Capture

| | Before | Now |
| --- | ---: | ---: |
| `Rink-mask input capture` in the pipeline, 16673x5418 (722 MB) | 6.9 to 7.2 s | 1.6 to 2.1 s |
| The store alone, 12050x3259 (314 MB), local disk | 2.5 s | 0.5 s |
| The store alone, 12050x3259 (314 MB), NFS | 3.1 to 3.3 s | 0.5 s |

The capture copied the canvas to the host a row at a time, each row a
synchronized GPU copy of its own, wrote it through libtiff's Deflate encoder
at its default level on one thread, called `fstat` after every row to bound
the file, which on NFS writes the row out to the server first, and read the
finished file twice to hash it. It now copies a band of at most 64 MiB per GPU
call, compresses the band's rows at level 1 on up to eight threads, writes
them as the same strips with `TIFFWriteRawStrip`, bounds the file by adding up
the strips, and hashes it once. The file is the TIFF it was, one Adobe Deflate
strip per row with the same tags, so a build from before reads it and this one
reads theirs. It decodes to the same pixels and is 8 to 9% larger: 112 MB
instead of 103 MB at 12050x3259. Host memory holds one band and zlib's bound
on its compressed size, about 128 MiB whatever the canvas: the bound adds
0.03% and 13 bytes a row to the band, which makes 128.0 MiB together at 16673
pixels a row and 128.8 MiB if rows were 1 KiB. The benchmark's resident size
grew by 100 MB.

Inside 1.6 s of capture: the artifact identity the input is bound to, which
hashes the whole generation, 0.57 s; GPU copies 0.05 s; compression 0.6 to
0.75 s; strip writes and the final sync 0.25 s for 239 MB; the hash, manifest
and publication of the bundle 0.12 s.

The two store rows are `//src/libs/stitching:rink_mask_input_store_benchmark`
on the retained input of the user's game, three runs each. It times the store
without a GPU on the filesystem it is pointed at and compares what it reads
back with the source. An earlier pass of the same benchmark, while other jobs
were building, took 5.1 to 6.6 s and 0.9 to 1.5 s on local disk, 4.4 to 6.0 s
and 0.7 s on NFS; the load average was about 20 during both passes.
`HSTREAM_RINK_MASK_INPUT_THREADS` sets the number of compression threads for
such a measurement: one thread compresses that input in 2.0 s, eight in
0.3 s, and with one thread the store takes 2.2 s on NFS where it took 3.1 to
3.3 s. Most of the gain is the threads. `HSTREAM_RINK_MASK_INPUT_BAND_BYTES`
is the other diagnostic switch. It can only lower the 64 MiB band: the store's
test uses it, and the timed-mask lifecycle case sets it to 64 KiB so that its
small canvas reaches the stitcher's GPU copy in several bands. Neither changes
the bytes written.

### The mask

| | Before | Now |
| --- | ---: | ---: |
| `Rink-mask inference/publication`, 16673x5418 | 8.6 to 9.2 s | 4.0 to 4.5 s |
| Mask frame to published mask | 15.6 to 16.1 s | 5.6 to 6.3 s |

`create_field_mask` wrote the frame as a PNG into a scratch directory in the
game and decoded it again to hand it to the model, and publication decoded
`s.png` and every mask it had just written to check them. The model now gets
the downloaded frame, converted in memory to what that round trip produced:
8-bit BGR, with alpha dropped and the high byte of a 16-bit sample kept.
`field_mask_inference_image_test` compares the two bit for bit for each frame
a stitched surface downloads to, so the mask and `s.png` are the bytes they
were. A staged PNG is encoded in memory and written through one descriptor,
with the write, the sync and the size checked, instead of being decoded
again. The scratch directory, and the inventory refresh that followed its
removal, remain for the mask review only.

The model's session takes 1.0 to 1.2 s to create on a calm host and was
created after the capture, for 4.9 to 5.3 s of inference and publication. The
preparation pass creates it on another thread now, from the moment the mask
frame arrives, and on a calm host it is ready before inference asks for it.
Evicting the 281 MB model file from the page cache first did not change that
in one run: 1.07 s, the file reading back from the NFS home in 0.25 s. A busy
host does. In two runs while the host and its NFS home were loaded the
creation took 8.9 and 13.2 s, and inference waited 2.0 and 6.2 s for what was
left of it, which `rink-session-wait` reports. What inference allocates on the
GPU, its 8-bit canvas on the half-float path and the rotation scratch on the
8-bit one, is still allocated before the session: a GPU without room for all
of it keeps those and runs the model on the CPU, as it did. The reload after a
live rotation is as it was, with the session created after the reload: an
attempt there can end before inference, when a newer rotation owns
publication.

A Stop does not wait for that session. The stitcher keeps its creation in an
object that outlives the frame (`RinkModelPrewarm`). A capture or a mask that
is cancelled or fails gives the session up and returns, the wait for a session
that is not ready yet ends at a Stop too, and the thread creating the session
drops it when it has it. Creating a session cannot be interrupted, so the
process still exits only when that thread has ended, where the stitcher is
destroyed. That wait is in the disposal of the pipeline, whose watchdog allows
30 s, and no longer in the stop, where a cancellation has 5 s during preroll
and the graceful stop 13 s. Interrupted Program runs on the 16673x5418 canvas,
master and this build taking turns, nine runs each for the first Stop and four
for the second:

| | master `e443e2b70` | Now |
| --- | ---: | ---: |
| Stop 0.06 to 0.13 s after the mask frame, to the stitcher's cancellation | 0.51 to 0.95 s | 0.49 to 0.91 s |
| The same Stop, to the exit of the process | 1.63 to 2.20 s | 1.14 to 2.90 s |
| Stop 0.73 to 0.78 s after the mask frame, to the stitcher's cancellation | 0.12 to 0.25 s | 0.24 to 0.37 s |
| The same Stop, to the exit of the process | 1.31 to 1.38 s | 0.51 to 1.48 s |

The first Stop arrives during the artifact identity, which neither build
interrupts. The second arrives during the capture's compression, where this
build finishes the band in hand before it looks. master's exit holds its fixed
second. This build's exit is the end of the session's creation, which took
1.0 to 2.4 s in these runs, and 0.16 to 0.54 s after it: later than master's
when the session is slow to create.

Inside 4.0 s: the generation identity 0.56 s; the GPU download and its
conversion 0.2 s; inference 0.5 to 0.7 s; encoding and writing `s.png`,
75 MB, 1.5 s, and the mask 0.1 s; and the check that binds the retained input
to the mask, which hashes the input and the generation again, 0.9 s. Of the
5.6 s from frame to mask, 2.0 s are those three identity checks, 1.5 s is
`s.png`, and 1.0 s is the capture's own compression and writes.

### Teardown

| | Before | Now |
| --- | ---: | ---: |
| `App run successful` of one pass to the run's next record | 1.02 to 1.05 s | 0.02 to 0.03 s |
| Last record of a run to the exit of the process | 1.3 s | 0.25 to 0.3 s |

`destroy_pipeline` waited on a condition until one second after it had been
entered. The wait came with NVIDIA's sample application, where a one-second
sleep for EOS stood in front of it and used up the deadline. When the sleep
became a wait for the EOS message itself, the condition began to run out what
was left of the second in every teardown: twice in a Program run that
prepares a mask, three times when it calibrates first. Nothing could end it
early. Only the bus callback signals that condition, on the pipeline's change
to NULL, and a pipeline flushes its bus on the way to NULL, so the message is
never delivered. The change to NULL is synchronous, which is the ordering the
rest of the teardown needs, and the wait is deleted. Five Program runs with
an encoder in the playback graph and five calibration runs with a mask pass,
two pipelines each, ended with status 0 and opened their decoders and encoder
in the second graph.

## Maps, seam and panorama in process

`stitching/PanoramaRender` makes the coordinate maps, each camera's placement
file, the seam and `panorama.tif` inside the calibration process, and a
calibration uses it by default. In the timelines above that work is `nona` and `enblend`: 55 s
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

The stitcher load that follows the phase is not part of this change, and in
these runs it did not care which renderer made the files: 12.3 s after the
in-process run on NFS, 12.5 s after the reference run on NFS, 1.0 s on local
disk. The first load after an in-process render now takes the renderer's
images ([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)).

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
`render-native` carries the canvas, the grid step and the form of the files
(`compact` or `classic`); a render that declines or fails prints none. `render-seam` carries the length of the camera boundary
and how much of it lies on a camera's image edge, the two numbers a layout is
declined by: `boundary 7949 px, 4 on an image edge` for the uncropped project
below and `boundary 5457 px, 0 on an image edge` for the cropped one. The
table's run is from before that count; with it `render-seam` took 0.05 s in
the faster of the two later runs.

The render waits first on the two stills, which the same process wrote as PNG
seconds earlier (0.67 s to decode), and on the transform with its maps and
check (0.58 s). In the classic form this run wrote, the two RGBA remaps and
the panorama are then written at once, each on four threads, and the render
ends with the panorama. The seam is
encoded meanwhile and written between them: after the mapping files, because
HockeyMON's blender takes a mapping file newer than the seam for a stale seam,
and before the panorama is done, so the order costs nothing. In the run on NFS
the published seam is 0.6 s newer than the newest mapping file. The eight
files are 2.0 GB in that form, of which the two RGBA remaps are 867 MB that
nothing reads: the renderer makes the seam from the stills and the maps. A
render now writes the compact form, 741 MB
([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)). The
publication that followed was unchanged code: `canvas-validate` 0.41 s,
`publish-prepare` 0.57 s and `publish-commit` 0.16 s.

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
  where a default-framing run beside it peaked at 5.9 GB.
- Stereographic with an automatic canvas asks for 17756x17753 and the cameras
  cover 15867x7863. `panorama-render` took 3.3 s for it in one run and peaked
  at 1.4 GB; 21 and 17 of 50.8 and 50.4 million coordinates differ from
  `nona`'s, each by one pixel, with the same covered pixels.

The same view rolled further, (0, -34, 12), asks for 25032x17168 and its
cameras cover 21929x13252, more than an image may have, so it is declined by
size. At a quarter of that size it is declined by its seam, with 770 of 4200
boundary pixels on an image edge.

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
| Cleanup of the stale calibration | 1 per Play that calibrates, 1 more per Clean | In the desktop's own process: 0.03 to 0.05 s where nothing is left to delete and 0.13 to 0.57 s for 14 files on NFS, in ten runs; 0.10 s and 3.4 s on a busy server. It was an `hstream-cli --clean` process, 1 to 3 s each. The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles, 1 in the crop dialog (CPU), 1 for the mask | Never kept |
| SHA-256 of the two stills in a dialog | 3 per dialog; 1 per Play of a calibrated game whose crop is not yet reviewed | The snapshot, its copy and the check at accept. Play used to hash before it looked whether the crop was reviewed, on every Play. |

## The stitcher load on NFS

One load of the uncropped generation from timeline 3's command, game on the
NFS home: 1.32 GB hashed, 1.49 GB with the two stills. "Before" is unchanged
master, twice: timeline 3's run, and a run taken two minutes before the one
in the last column.

| Part | Record | Before, timeline 3 | Before, second run | Now |
| --- | --- | ---: | ---: | ---: |
| Artifact lock and checks on the published files | `load-source-check` | | | 0.06 s |
| Private snapshot: one read of the generation from the server | `load-snapshot` | | | 1.78 s |
| The checks again on the snapshot, with the seam's one decode | `load-snapshot-check` | | | 0.37 s |
| SHA-256 of the snapshot | `load-identity` | | | 0.56 s |
| The four above | `load-validate` | 5.92 s | 8.90 s | 2.77 s |
| hm-cupano reads the maps and the seam | `load-masks` | 0.44 s | 0.49 s | 0.45 s |
| SHA-256 of the published files | `load-verify` | 1.90 s | 1.92 s | 0.56 s |
| GPU | `load-gpu` | 0.10 s | 0.11 s | 0.10 s |
| **Load** | | **8.36 s** | **11.43 s** | **3.88 s** |

The two runs before the change differ by the wait described first below.
Sixteen more loads that followed a solve took 3.7 to 5.6 s; slower ones,
recorded while the host reclaimed memory, are further down. What varies is
the read from the server, 1.7 to 3.2 s for the same 1.32 GB. The first part
was 0.05 to 0.55 s, once 1.5 s; every other part stayed within 0.1 s of the
table.

A Program-mode run loads three times, once per pipeline. Only the first load
reads from the server; the published files are then in the page cache and the
snapshot of the second and third is a copy from memory:

| Load | Before | Now | Of which the snapshot |
| --- | ---: | ---: | ---: |
| After the solve | 12.6 s | 3.7 s | 1.72 s |
| Mask pass | 9.9 s | 2.5 s | 0.54 s |
| Playback | 14.3 s | 2.5 s | 0.54 s |

The kernel reclaimed no page during that run (`pgsteal` in `/proc/vmstat` did
not move), and it built no TensorRT engine; the run before the change built
one in its playback pass. Eight earlier runs of the same loads took 3.9 to
5.6 s for the first and 2.5 to 3.1 s for each of the others.

Three things went.

The first is a wait of 3 s and more. The snapshot used to be made beside the
artifacts with reflinks. The server refuses to clone a file whose blocks it
has not committed yet, and the Linux client retries inside the ioctl, sleeping
twice as long each time. The seam, the provenance file and the identity file
are written 0.1 to 2 s before the load. Measured in isolation on this server:
a reflink of a 116 KB file written 0.5 s earlier took 3.1 s and 6.5 s, of a
440 MB file 6.5 s at 0.5 s old, 3.2 s at 5 s and 29 ms at 20 s; copying the
116 KB file took 0.1 ms. A load no longer reflinks at all, so it does not
depend on how old the artifacts are, and rollback copies copy any file of
64 MiB or less (`kMaximumCopiedSnapshotBytes`).

The second is two reads of the generation from the server. Publication's
rename makes the client drop its cached pages of every artifact. A snapshot
cloned on the server was then read back over the wire to be hashed, and the
published files were read over the wire again for the verification. The
snapshot is now a copy on local disk (`stitching/LoadSnapshotScratch`,
docs/game-storage.md): the one read that fills it also fills the page cache,
and both hashes run from memory at 2.3 GB/s. Reading the published files in
parallel does not shorten that read: four threads took 1.29 s where one took
1.41 s for the same 1.49 GB.

The third is work the load did twice or for nothing. The seam was decoded
for the checks on the published files and again for the same checks on the
snapshot; it is now decoded once, on the bytes that are loaded, and the
published seam is only normalized when its layout needs it. The two stills,
173 MB that the stitcher never reads, were copied into the snapshot for the
dependency check, which needs their timestamps; the snapshot now links them to
their pinned files.

Outside the load, three callers read the whole generation twice where once
gives the same answer, and now read it once. The configurator, when a timed
rink mask is configured, asked for the generation and then for its
fingerprint; one pass returns both (`stitch_artifact_identity_locked`). The
completion handler checked the generation and then the rink mask, each with
its own pass on the GLib main loop; the mask is now checked against the
generation the first check resolved. A mask still saved under a legacy
generation label keeps the second pass, because that pass is what rewrites
the label. Publication read the generation it was about to replace; a
version-3 identity needs nothing before it is replaced, and a rollback
fingerprints the restored files again as it always did. That is one pass of
0.55 s each for the uncropped generation once its pages are in memory.

A probe mode of `configure_stitching_test` holds the first point. It publishes
a copy of a generation into a private game and loads it at once, then
publishes it again over the first and loads again:

```
HSTREAM_TEST_LOAD_PROBE_DIR=<a directory on the NFS home> \
HSTREAM_TEST_LOAD_PROBE_GENERATION=<a calibrated game>/_hockeymon \
  bazel-bin/src/libs/stitching/configure_stitching_test
```

It fails when a load asks for a reflink, and when the directory it is given,
which is on the game's filesystem, is taken as snapshot scratch. On a quiet
host (load average 3 to 6, 45 GB of memory available) eighteen loads of files
written 0 to 3 s earlier took 3.48 to 3.74 s, 1.54 to 1.81 s of that in the
snapshot. No probe load recorded for this change waited on the files' age,
whatever else slowed it: the snapshot took 1.3 to 3.6 s in every one. With
the snapshot kept in the game and its large files reflinked again, the
probe's first load took 14.1 s, 9.6 s of it in the snapshot.

What the load does depend on is the page cache. From the copy to the
verification it counts on the kernel keeping the published files and the
copy, about 2.6 GB for this generation, beside 1.1 GB of decoded maps. With
the probe confined to 2.5 GB and to 1.5 GB (`systemd-run --user --scope -p
MemoryMax=...`), eight loads took 4.4 to 6.1 s: the verification fetched the
published files from the server again (1.2 to 1.8 s instead of 0.56 s), and
under the tighter limit the hash read the copy back from disk (1.1 to 1.2 s
instead of 0.57 s). A host that reclaims pages while a load runs does worse.
The condition is reclaim during those seconds, not how much memory is free:
25 to 45 GB were available in every slow load recorded. What was recorded,
none of it a bound:

- While another job wrote 270 MB/s to local disk (`sar -B`: 53 thousand
  pages reclaimed a second over ten minutes), the three loads of a
  Program-mode run took 10.1, 2.5 and 8.1 s. The first and the third read the
  generation from the server in 7.9 and 6.0 s; both hashes stayed at 0.55 to
  0.6 s.
- In ten minutes at 134 thousand pages a second, ten probe loads took 3.5 to
  13.3 s, eight of them 7.0 to 9.2 s, and the load after one solve took
  11.0 s, as long as an unchanged load.
- In review, loads after a solve took 5.5, 6.2 and 8.1 s at 57 to 147
  thousand pages a second, and six of forty probe loads took 8.5 to 18.7 s.

A busy host alone costs much less: at a load average of 12 to 28 with 38 GB
and more available, loads took at most 0.6 s longer than in the tables above.
Hashing the bytes while they are copied would take one of the two hashes out
of this dependence. No load was timed on a Jetson. On the one used for build
checks the home is on NFS and `TMPDIR` is unset, so the copy would go to
`/var/tmp`, which is ext4 on the SD card with 734 GB free and qualifies; the
copy is not synced, but a load that runs into reclaim there would write it to
the card.

Without usable scratch the copy stays in the game. That is the case on a host
that has none, and in a managed run (`HSTREAM_JOB_MANAGED_RUNTIME=1`) whose
runtime directory is on shared storage, because such a run is offered no
other place (docs/game-storage.md). Ten such loads in the probe took 5.0 to
8.2 s, the six of them that ran as a managed run 5.2 to 7.4 s: the server
copies the large files in 0.8 to 1.35 s, and both hashes then read from the
server, as before.

A game on local disk is loaded as before, from links to its pinned files.
One calibrated game loaded in turns by unchanged master and with the change
took 0.87 and 0.90 s against 0.87 and 0.86 s (checks 0.30 to 0.33 s, links
0.02 s, map decode 0.45 to 0.46 s, GPU 0.09 to 0.11 s); eleven earlier loads
with the change took 0.84 to 0.90 s. A busy host shows more here: either
build took 1.0 to 1.2 s at a load average of 20, and 1.4 and 2.1 s were
recorded when the maps had left the page cache and were read from disk.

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
calibration frame downloaded (`frame-download`), each still encoded
(`frame-encode`) or produced by a writer (`frame-write`), each frame's
metadata read from its chapter (`frame-exif-native`, which says why when it
leaves the chapter to ExifTool), each chapter ExifTool reads
(`frame-exif-read`), each still tagged (`frame-exif-write`),
each pair decoded from files (`feature-load`) and matched (`feature-match`),
every Hugin tool (`tool`), staged-map validation (`canvas-validate`),
publication (`publish-prepare`, `publish-commit`) and the four parts of a
stitcher load (`stitcher/load-validate`, `load-masks`, `load-verify`,
`load-gpu`). Records from worker threads overlap: an ExifTool read ends long
after the steps it ran beside. Process start to the first frame, pipeline
teardown and rebuild, the mask pass and the dialogs' own work have phase
boundaries only.
calibration still written (`frame-write`), EXIF tagging (`frame-exif`), each
pair's reload and match (`feature-load`, `feature-match`), every Hugin tool
(`tool`), staged-map validation (`canvas-validate`), publication
(`publish-prepare`, `publish-commit`) and the four parts of a stitcher load
(`stitcher/load-validate`, `load-masks`, `load-verify`, `load-gpu`). Process
start to the first frame, pipeline teardown and rebuild and the dialogs' own
work have phase boundaries only.

The mask pass reports its capture as `mask-capture`, the interval the
`Rink-mask input capture` line measures, and inside it the artifact identity
(`mask-identity`), the GPU copies (`mask-capture-read`, with the number of
bands), the compression
(`mask-capture-encode`), the strip writes with the final sync
(`mask-capture-write`) and the hash, manifest and publication of the bundle
(`mask-capture-publish`). A reload of the retained input after a live rotation
is `mask-reload`. The mask reports the generation identity
(`mask-generation`), the GPU download and conversion of the frame
(`mask-readback`), the rink model's session (`rink-session`, which the
preparation pass ends on its own thread, during the capture, and which a
stopped run still prints when the creation ends), what inference waited for
it (`rink-session-wait`), inference (`rink-infer`), the session's
release (`rink-session-release`) and publication (`mask-publish`), which holds
each PNG's encode and write (`mask-encode`) and the retained input's binding
check (`mask-input-check`).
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
(`publish-prepare`, `publish-commit`), the four parts of a stitcher load
(`stitcher/load-validate`, `load-masks`, `load-verify`, `load-gpu`) and what
calibration does with a dialog's answer before it goes on (`prompt-apply`,
with `leveling` or `crop` as its detail). Process start to the first frame,
pipeline teardown and rebuild and the mask pass have phase boundaries only.

The leveling and crop dialogs time their own work. They run in the desktop,
whose log is not its stdout, so the desktop writes their records into its run
log, with scope `dialog`: loading the snapshot (`leveling-open`, `crop-open`),
each preview from its request to the picture (`leveling-preview`,
`crop-preview`, with the seam as detail), the crop dialog's Auto estimate
(`crop-estimate`) and what each does when it is answered (`leveling-accept`,
`crop-accept`): the check of its snapshot and, in the crop dialog, the wait
for a running estimate's first read and stopping the render. A snapshot that
could not be loaded and an estimate that returned no rectangle are timed too,
with `no-snapshot`, `no-preview` or `no-estimate` as detail. The desktop's log
view colours a line that says "failed" as an error, so no record says it. A
dialog opened outside a run, from **Level rink…** or **Adjust crop…**, logs
the same records.
(`publish-prepare`, `publish-commit`) and the parts of a stitcher load
(`stitcher/load-source-check`, `load-snapshot`, `load-snapshot-check`,
`load-identity`, `load-masks`, `load-verify`, `load-gpu`). The first four tile
the call that `load-validate` used to time as one; a game on a filesystem with
trusted metadata prints the first two of them. The detail of `load-snapshot`
says where the snapshot is, `copy on local scratch`, `copy in the game` or
`pinned files`, or `rendered images` for a load that was handed the
renderer's images and made none, and nothing else in a log does. A load that finds nothing
configured prints `load-source-check` alone: every from-scratch log has one
such record before the solve. Process start to the first frame, pipeline
teardown and rebuild, the mask pass and the dialogs' own work have phase
boundaries only.

`scripts/calibration_timeline.py LOG` prints the phases of a run and the sum
of each step; `--steps` lists every record in time order. Under a dialog's row
it prints what was timed inside that row, the dialog's records and
`prompt-apply`; the rest of the row is the operator's. It reads a desktop
run log, the desktop's diagnostics `events.log`, or a capture of the CLI's
stdout whose lines begin with epoch seconds and a fraction. hstream-cli's own
diagnostics `events.log` is not enough: it holds only what passes GLib's print
handler, which leaves out most stage records, the dialog records and every
(`stitcher/load-validate`, `load-masks`, `load-verify`, `load-gpu`).

The time around the solve has records too. The NVIDIA hstream-cli prints them
whether or not the desktop launched it, so a desktop log, a capture of the CLI
and a browser session hold the same rows. Its four query modes
(`--program-batch-capabilities`, `--tensorrt-runtime-info`,
`--resolve-engine-path`, `--int8-sample-verify`) print what their callers
parse and no record, and neither does a launch it refuses before the
application starts (exit 78). The ROCm build's hstream-cli is another
application and prints none of them (`docs/amd-gpu.md`):

| Record | What it times |
| --- | --- |
| `startup/process` | From the kernel's start of the process to the application's first line: exec, dynamic linking, the re-exec. The kernel counts the start in 10 ms ticks. |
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
the dialog computes in that interval. The stills appear in three phases:
"write and tag calibration stills" before matching, which is where a plan, an
inspection or a writer puts every still; "load stills and match features";
and "write and tag the solve's stills", the pair written after matching for
Hugin. The optimizer stage reports that last one as started before Hugin's
own start.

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

## Starting a tool

The Hugin tools a solve or a reframe runs (`HuginProject.cpp`), every ExifTool
run, the `ffmpeg` that writes end-relative stills, the playback rink map's
`pano_trafo`, the `hstream-cli` run that prepares a mask for the Rink map
editor and for the browser's rink map, and `v4l2-ctl` go through
`hm::run_command` (`common/Process`). The leveling and crop dialogs, the Rink
map editor and the browser's saved-view adapter start their own `pano_modify`,
`nona` and `pano_trafo` with `QProcess`, which this does not change: the
dialog rows of timeline 2 stand. In the timelines above a call through the runner took 0.2 to
0.4 s longer than its tool, for two reasons:

- It forked the caller. A fork copies the caller's page tables, which the
  child's exec then discards: together 89 ms for a caller with 4 GB resident,
  and `hstream-cli` reaches 5.5 GB while it calibrates.
- A call that can be cancelled, which every calibration tool is, waits in
  100 ms ticks so that the cancellation callback is asked while the tool is
  quiet. It slept one such tick after it had reaped the tool, and another
  before that when the tool was not a zombie yet as its streams closed.

It now starts the tool with `posix_spawn()`, which copies no page tables, and
a pidfd in its `select()` ends the wait when the tool exits. Milliseconds for
one call around `/bin/true`, the median of 50, on `mini` at a load of 6 to 7:

| Caller's resident memory | Cancellation callback | Before | Now |
| --- | --- | ---: | ---: |
| 4 MB | no | 0.19 | 0.16 |
| 4 MB | yes | 100.7 | 0.16 |
| 4 GB | no | 89.0 | 0.18 |
| 4 GB | yes | 197.6 | 0.16 |

Around `pano_modify --canvas`, which runs for 6 ms, the same four cases were
5.8, 208, 120 and 321 ms and are 5.6 to 5.8 ms.

The same solve as timeline 3, one run of each build while other jobs used the
machine. These are the `calibration/tool` records:

| Tool | Before | Now |
| --- | ---: | ---: |
| `pto_gen` | 0.34 s | 0.03 s |
| `autooptimiser` | 0.39 s | 0.09 s |
| `pano_modify` | 0.22 s | 0.03 s |

From the last matched pair to the start of `nona` the first run took 1.2 s and
the second 0.4 s. `nona`, `enblend` and the ten ExifTool runs of the solve
lose the same 0.2 to 0.3 s a call, which is less than they vary from one run
to the next. A process sampler with 50 ms steps saw ExifTool's rewrites, two
at a time, 0.16 to 0.18 s apart in the first run and at most 0.02 s apart in
the second. The `pano_modify` rows after each dialog of timeline 2 are the
solver's and go through the same runner; the tools a dialog starts itself do
not.

A second pair of runs, with the machine busier under the first of them, gave
0.45, 0.56 and 0.39 s for the three tools and then 0.04, 0.09 and 0.03 s, and
1.7 s and 0.4 s up to `nona`.

All four runs published the same stills, the same two projects and the same
four coordinate maps, byte for byte. Within each pair the remapped pixels
differ, and with them the panorama and 0.07% and 0.02% of the seam's pixels:
`nona` does not write the same pixels twice. Run twice by hand on one run's
project and stills, it wrote those coordinate maps again and two more versions
of the pixels.

One thing is given up. `posix_spawn()` returns once the tool has been
exec'ed, and the cancellation callback is first asked after that. A start
that blocks, such as a working directory or an executable on storage that
does not answer, is no longer cut short by a cancellation or by a caller's
time limit. The runner that forked ended such a child at the request, or
500 ms later when the caller handles SIGTERM: with the tool's exec held for
3 s and a limit of 200 ms in the callback it returned after 0.3 s and 0.8 s,
and this one first asks at 3.0 s. The solver's tools start in the game's
staging directory, which the solver itself reads and writes before and after
each tool; ExifTool and ffmpeg start without a working directory and
`pano_trafo` in a private temporary one. The mask run for the Rink map editor
is the one start whose executable and working directory can both be on shared
storage. A tool that hangs once it runs is cancelled as before.

`process_test --benchmark` prints the first table's numbers for the build it
belongs to: add `--resident-mb=4096` for the larger caller, and a command
after the options to time something other than `/bin/true`. It asserts
nothing. The test is built with `linkstatic`, which puts the runner inside
the binary: a copy of `bazel-bin/src/libs/common/process_test` kept from one
revision can be run beside the next one on the same host, at a low load. The
Before columns are this test's source built against the runner of master
`e443e2b70`, which has no such target.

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

The game's chapters are GoPro's, so the run reads its frames' metadata from
them. With `HSTREAM_FRAME_EXIF_READER=exiftool` in the environment it reads
both chapters with ExifTool instead, which is what a chapter the native reader
does not take costs.
The mask pass is timed on the game that run calibrated. Its solve made no
rink mask, so a Program run has that one thing to prepare before it plays, and
`HM_NO_SCOREBOARD=1` keeps the run from waiting at the scoreboard dialog once
it does. A game with its mask has no mask pass: keep the calibrated state and
put it back before each repeat. The first run may also build the detector's
TensorRT engine, which holds playback back and not the mask pass.

```
cp -rp $new/_hockeymon $HOME/calperf/calibrated
out=/var/tmp/calperf/mask-1
mkdir -p $out/output $out/diagnostics
HM_NO_SCOREBOARD=1 HM_GAME_DIR=$HOME/calperf/new HM_OUTPUT_WORK_DIR=$out/output \
HSTREAM_DIAGNOSTICS_DIR=$out/diagnostics \
  ./run.sh --game-id=$game --enable-sinks=FAKE -t=1 |
  python3 -c 'import sys, time; [sys.stdout.write(f"{time.time():.3f} {line}") for line in sys.stdin]' \
  > $out/cli.log
scripts/calibration_timeline.py $out/cli.log --steps
rm -rf $new/_hockeymon && cp -rp $HOME/calperf/calibrated $new/_hockeymon
```

`//src/libs/stitching:rink_mask_input_store_benchmark` times the retained
input's store alone, without a GPU, on the filesystem of its first argument.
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
inside each dialog in timeline 2 came from sampling the run's process tree in
`/proc` every 50 ms; the dialogs' own records, which that build did not have,
now put it in the log.

A Program-mode run with `-t=1` on a game without saved scoreboard corners does
not end by itself. Once playback starts, the cropper opens the scoreboard
selector, which waits for an operator with no deadline. The run timed before
this change ended only because its rebuild for playback, with a TensorRT
engine to build, took more than the 60 s a timed run allows without progress.
Stop such a run once `stage=playback-restart status=complete` is printed, or
bound it.

`hstream_ui_test` takes three more variables in its clean-calibration case:
`HSTREAM_UI_E2E_CLEAN_FRAME_COUNT`, `HSTREAM_UI_E2E_CLEAN_REFERENCE_MS` and
`HSTREAM_UI_E2E_CLEAN_LEVELING_ANGLES=yaw,pitch,roll`, which types the angles
into the leveling dialog and accepts its preview instead of skipping. With the
angles set the case also answers the crop dialog when an operator could, as
soon as the dialog has loaded its snapshot, without waiting for its preview or
its estimate, and requires the saved framing to hold the angles. It
looks at the dialogs every 20 ms, so its polling adds little to their rows. A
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
| Stills: download, encode what is kept, tag | 2.3 s | 1.5 s |
| Match features | 0.7 s | 1.0 s |
| Hugin project, optimizer, projection | 1.1 s | 0.5 s |
| Stills: download, encode what is kept, tag | 39.8 s | 1.5 s |
| Match features | 6.2 s | 1.0 s |
| Hugin project, optimizer, projection | 0.4 s | 0.5 s |
| Leveling dialog's own work | 7.1 s | 0.5 s |
| Crop dialog's own work | 15.2 s | 0.5 s |
| Maps, seam, panorama | 2.6 s | 1.5 s |
| Validate, hash, publish | 1.4 s | 0.3 s |
| Hugin project, optimizer, projection | 1.1 s | 0.5 s |
| Leveling dialog's own work | 5.0 s | 0.5 s |
| Crop dialog's own work | 0.4 s | 0.5 s |
| Maps, seam, panorama | 55.0 s | 1.5 s |
| Validate, hash, publish | 1.5 s | 0.3 s |
| Load the stitcher | 3.9 s (more while the host reclaims memory) | 0.5 s |
| Tear down and rebuild after the solve | 3.3 to 14.9 s | 0, no rebuild |
| Program mode: the timed mask pass | 15 to 17 s | 3.0 s |

The budgets add up to 8.3 s in Stitching Calibration mode and 11.3 s in
Program mode, not to 5 s. The table says where each step has to go. It does
not claim that 5 s is reached. The six rows of the solve (stills, features,
Hugin, maps, publication, stitcher load) are 5.3 s of it.

The budgets of the other six rows are provisional. Those steps have phase
boundaries only, and each needs its own records before it can be held to a
number. The mask pass has them for its capture and its mask, not for the
graph and configuration in front of them.

Today's column is not one run. The solve's rows are timeline 3's and the
dialog rows timeline 2's, except the two rows the in-process render changed.
"Maps, seam, panorama" and "Validate, hash, publish" are the in-process run
with the game on NFS under
[The same solve as timeline 3](#the-same-solve-as-timeline-3); timeline 3
itself has 55.0 s and 1.5 s there, with `nona` and `enblend`. On local disk
the render is 1.5 s, which is its budget; the extra second on NFS is 2.0 GB
going over the wire. The ranges span the timelines: the helper at Play
dialog rows timeline 2's, except the Hugin row, which is the run under
"Starting a tool". The ranges span the timelines: the helper at Play
The budgets of the other six rows are provisional. The two dialog rows have
records now. The other four have phase boundaries only, and each needs its own
records before it can be held to a number.

Today's column is not one run. The solve's rows are timeline 3's and the
dialog rows are the later run under timeline 2's table. The ranges span the
timelines: the helper at Play
took 1.0 s in timeline 2 and 3.2 s in timeline 1 (the Clean click's own helper
comes before Play), the process reached its frames in 5.2 s in
timeline 3 and in 13.0 s in timeline 1, and the rebuild took 3.3 s in timeline
2 and 14.9 s for the playback graph in timeline 1, both with the second a
teardown used to wait ([Teardown](#teardown)). The mask pass is the 9.7 to
10.7 s timeline 1 took to tear down, configure and build its graph, and the
5.6 to 6.3 s from the mask frame to the published mask on a 16673x5418 canvas
([The mask pass](#the-mask-pass)). It was 22 to 28 s.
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

## Unit floor: compact artifacts and the first load

After the in-process render, what a calibration still did between the maps and
the first stitched frame was move bytes. It wrote 2.0 GB, decoded what it had
just written to validate it, hashed it, and the stitcher then copied, checked,
hashed and decoded 1.3 GB that the same process had rendered seconds earlier.
Three changes, one commit each:

1. An in-process render writes small files: Deflate coordinate maps, a
   `mapping_000N.tif` with the placement tags over one 8-bit coverage sample a
   pixel instead of the camera's remapped pixels, and a 1-bit seam.
   `panorama.tif` keeps its form. `docs/game-storage.md` has the table.
2. A staged in-process render is validated on the images its files were
   encoded from, not by decoding the staged files.
3. The stitcher's first load after that render takes those images instead of a
   snapshot of the published files (`lock_stitching_artifacts_for_stitcher`,
   `stitching/ControlMaskImages`). A stitcher load that reads the files
   instead releases them. They are kept only for a caller that asks, which the
   stitcher's own configure and reframe calls do: a process that publishes
   without a stitcher, a web job's saved-view edit or `stitching-replay`,
   keeps none.

`nona` and `enblend` output, promoted generations, generations already on disk
and every later load are handled as before.
`docs/dynamic-one-pass-stitching.md` describes the three and what the first
load proves now.

### Before and after

Timeline 3's command on a new game, `hstream-cli --stitching-calibration-only
--enable-sinks=FAKE -t=1`, canvas 16526x5418. The base (`1e6a5f796`, built in a
clone) and this unit ran in turns inside one hold of the timing lock on `mini`
while other jobs used it: the load average was 12 to 19 at the start of each
run. Two runs each, in seconds.

| Record | NFS, before | NFS, after | Local disk, before | Local disk, after |
| --- | ---: | ---: | ---: | ---: |
| `render-native` | 2.85, 2.57 | 1.59, 1.61 | 1.40, 2.09 | 1.33, 1.29 |
| `render-write`, the eight files summed | 10.89, 6.29 | 2.19, 2.30 | 2.23, 2.69 | 2.36, 2.06 |
| `render-write`, the longest | 2.13, 1.57 | 0.86, 0.85 | 0.65, 0.89 | 0.54, 0.50 |
| Bytes written | 2016.9 MB | 741.3 MB | 2016.9 MB | 741.3 MB |
| `canvas-validate` | 1.09, 1.02 | 0.14, 0.13 | 0.41, 0.48 | 0.13, 0.12 |
| `publish-prepare` | 0.90, 0.56 | 0.02, 0.02 | 0.58, 0.65 | 0.05, 0.04 |
| `publish-commit` | 0.04, 0.03 | 0.03, 0.03 | 0.27, 0.32 | 0.23, 0.35 |
| `load-source-check` | 0.05, 0.05 | 0.05, 0.05 | 0.31, 0.40 | 0.03, 0.04 |
| `load-snapshot` | 1.82, 1.92 | 0.00, 0.00 | 0.03, 0.02 | 0.00, 0.00 |
| `load-snapshot-check` | 0.30, 0.30 | | | |
| `load-identity` | 0.55, 0.57 | | | |
| `load-masks` | 0.48, 0.49 | 0.06, 0.05 | 0.45, 0.65 | 0.05, 0.08 |
| `load-verify` | 0.56, 0.61 | 0.05, 0.04 | 0.00, 0.00 | 0.00, 0.00 |
| `load-gpu` | 0.10, 0.12 | 0.10, 0.09 | 0.10, 0.17 | 0.09, 0.11 |
| **Validate, hash, publish and load** | **5.91, 5.67** | **0.46, 0.42** | **2.14, 2.70** | **0.57, 0.75** |
| Phase "maps, seam, panorama, publication" | 5.2, 4.4 | 1.8, 1.8 | 2.7, 3.6 | 1.8, 1.8 |
| Start to "calibration complete" | 19.7, 18.6 | 12.1, 11.7 | 12.1, 14.0 | 15.5, 11.7 |

The longest write is a camera's RGBA remap or the panorama before, and the
panorama after. The last row is the whole run, and it is noisy in the part
before the solve, which is not this unit's: the local run of 15.5 s took 13.5 s
to reach the render and the one of 11.7 s took 9.6 s.

Six more runs of the unit an hour earlier, three on each filesystem at load
averages of 8 to 24: the bold row was 0.36, 0.71 and 0.57 s on NFS and 0.78,
0.67 and 0.83 s on local disk, and the load alone 0.20 to 0.41 s and 0.29 to
0.48 s.

Over a whole run the process wrote 3.84 GB before and 1.26 GB after with the
game on NFS, where the load's private copy on local scratch was 1.3 GB of the
difference, and 2.54 and 1.26 GB with the game on local disk; from the server
it read 2.3 to 2.8 GB before and 0.4 to 0.5 GB after. Keeping the images for
the load does not show in its memory: `hstream-cli` peaked at 6.66 to 6.76 GB
resident in the four base runs and at 6.71 to 6.92 GB in eight of the unit's
ten, with 7.4 and 7.5 GB in the other two. That peak is not the hand-over's:
one run of the base and two of the unit's first step alone, earlier the same
night, reached 7.5 GB as well.

The plan expected 0.13 s to publish and 0.26 s to load on NFS, and 0.19 and
0.18 s on local disk. On NFS the table has 0.19 and 0.18 s to publish and 0.26
and 0.23 s to load. On local disk publishing takes 0.41 and 0.51 s:
`publish-commit` is the journal's syncs on ext4, 0.23 and 0.35 s, as it was
before the change (0.27 and 0.32 s), where the plan assumed 0.11 s. The load
there is 0.17 and 0.23 s. `canvas-validate` is 0.12 to 0.14 s where the plan
measured 0.04 s for the scan of the images: the rest is the file checks that
stay, the required files, the project, each placement file's first and last
strip and the headers.

What is left between the maps and the stitcher's masks is `panorama.tif`. In
the second NFS run the maps existed 0.57 s into the render. The six mapping
files were complete 0.31 s later, and the panorama, written in 0.85 s, 1.03 s
later, which is when the render ended; validation, publication and the load
then took 0.42 s. Publishing the panorama after the stitcher has its maps is
the next step of the plan and is not done here.

### On a quiet host

The same pairs ran in turns again in one hold of the lock while the host was
quiet, at a load average of 4 to 7. Two runs each, in seconds.

| Record | NFS, before | NFS, after | Local disk, before | Local disk, after |
| --- | ---: | ---: | ---: | ---: |
| `render-native` | 2.48, 2.55 | 1.57, 1.54 | 1.24, 1.35 | 1.14, 1.12 |
| `render-write`, the eight files summed | 6.12, 6.31 | 2.16, 2.22 | 1.87, 2.09 | 1.83, 1.83 |
| `render-write`, the longest | 1.51, 1.58 | 0.83, 0.82 | 0.51, 0.63 | 0.40, 0.41 |
| `canvas-validate` | 0.70, 0.62 | 0.14, 0.14 | 0.41, 0.41 | 0.13, 0.13 |
| `publish-prepare` | 0.55, 0.56 | 0.02, 0.02 | 0.57, 0.57 | 0.03, 0.04 |
| `publish-commit` | 0.04, 0.05 | 0.04, 0.03 | 0.22, 0.19 | 0.15, 0.21 |
| `load-snapshot` | 3.31, 4.22 | 0.00, 0.00 | 0.02, 0.02 | 0.00, 0.00 |
| `load-masks` | 0.47, 0.43 | 0.05, 0.05 | 0.43, 0.43 | 0.05, 0.05 |
| The load, `load-source-check` to `load-gpu` | 5.39, 6.25 | 0.24, 0.21 | 0.85, 0.86 | 0.17, 0.16 |
| **Validate, hash, publish and load** | **6.69, 7.47** | **0.44, 0.39** | **2.06, 2.03** | **0.49, 0.55** |
| Phase "maps, seam, panorama, publication" | 3.8, 3.8 | 1.8, 1.8 | 2.5, 2.5 | 1.5, 1.5 |
| Phase "up to calibration complete" | 5.5, 6.3 | 0.3, 0.3 | 0.9, 0.9 | 0.2, 0.2 |
| Machine time of the run | 18.8, 19.9 | 11.2, 10.8 | 11.1, 11.3 | 9.5, 9.6 |

The base's copy of the generation from the server to local scratch,
`load-snapshot`, took 3.3 and 4.2 s here against 1.8 and 1.9 s on the loaded
host. The phase "up to calibration complete" also holds the completion
message, which hashes the generation once more on NFS: 0.56 and 0.58 s for the
base's 1.3 GB, 0.05 and 0.03 s for the compact files. The process wrote 3.84 GB
before and 1.26 GB after on NFS, 2.54 and 1.26 GB on local disk, read 1.87 GB
from the server before and 0.36 GB after, and peaked at 6.63 to 6.71 GB
resident before and 6.69 to 6.76 GB after.

These runs of the unit are of `ee628040c`. Its last code commit releases the
images a stitcher load did not take. At that commit two more runs on each
filesystem, at a load average of 3, gave 0.38 and 0.39 s in the bold row on
NFS and 0.49 and 0.52 s on local disk, and a machine time of 10.8 and 10.7 s
and of 9.3 and 10.2 s.

### What the render writes

| Canvas | The seven files the stitcher loads, before | After | With `panorama.tif`, before | After |
| --- | ---: | ---: | ---: | ---: |
| 16526x5418, the reference | 1300.6 MB | 25.0 MB | 2016.9 MB | 741.3 MB |
| 12050x3259, cropped | 613.2 MB | 27.9 MB | 927.4 MB | 342.1 MB |

For the reference canvas the two x maps are 8.8 MB each, the two y maps 3.6
and 3.5 MB, each placement file 90 KB and the seam 40 KB instead of 109 KB.
In the cropped view the second camera's x map compresses less, to 14.4 MB,
which is why its seven files are not smaller than the reference's.

The maps are Deflate without a predictor, zlib level 6, compressed strip by
strip on the writer's threads. hm-cupano's loader, timed three times on the
reference generation with its four maps in each form, the placement files and
the seam the same:

| The four maps | Size | Loader |
| --- | ---: | ---: |
| Deflate level 6, no predictor, as written | 24.7 MB | 0.32 to 0.34 s |
| Uncompressed | 433.5 MB | 0.27 to 0.30 s |
| Deflate level 6 with a horizontal predictor | 5.9 MB | 0.61 to 0.62 s |
| Deflate level 1, no predictor | 77.8 MB | 0.46 to 0.48 s |

A predictor would save 19 MB and cost every load from the files 0.3 s.

`panorama.tif` stays as it was: 16-bit RGBA in uncompressed strips, 716 MB for
the reference canvas. Lossless Deflate (zlib level 1, horizontal predictor,
173 MB) was measured against it with `panorama-render` on the reference
project, three rounds on each filesystem at load averages of 6.5 to 8.8, as
the time of the panorama's `render-write`:

| | Local disk | NFS |
| --- | ---: | ---: |
| Uncompressed, composed on 8 threads | 0.42, 0.50, 0.54 s | 0.85, 0.88, 0.87 s |
| Deflate on 8 threads | 0.88, 0.78 s | 0.96, 0.79, 0.92 s |
| Deflate on 16 threads | 0.65, 0.72 s | 0.79, 0.64, 0.80 s |

Another job's writes stalled the local disk during the second round of the two
compressed forms, 2.6 and 2.4 s, which are left out. Compression makes the
render 0.2 to 0.4 s slower on local disk on either thread count. On NFS it is
the same on eight threads and 0.1 to 0.2 s faster on sixteen. An hour earlier,
at load averages of 18 to 30, the uncompressed write took 0.79 and 0.91 s on
local disk and 0.91 to 1.51 s on NFS, Deflate on eight threads 1.34 and 1.59 s
and 1.03 to 1.39 s, and on sixteen 0.88 and 1.06 s and 0.94 to 1.14 s.
A third measurement, at load averages of 14 to 15: uncompressed 0.52, 0.73 and
0.57 s on local disk and 0.91, 0.88 and 0.96 s on NFS; Deflate on eight
threads 0.95, 0.95 and 0.99 s and 1.01, 0.95 and 0.94 s; on sixteen 0.73 and
0.69 s, with a third run of 11 s behind another job's writes, and 0.84, 0.84
and 0.82 s. The panorama is not compressed, because it would slow the render
on local disk. The price is 543 MB of disk a game, and 0.1 to 0.2 s on NFS on
a host with idle cores. The uncompressed panorama's samples are the base's:
the two files differ in one byte of 716,304,660, the last digit of the TIFF
software tag.
With no RGBA remaps to write beside it, the panorama's strips are composed on
eight threads instead of four: 0.47, 0.53 and 0.47 s against 0.61, 0.55 and
0.58 s on local disk, and 0.82, 0.83 and 0.85 s against 1.03, 0.87 and 0.87 s
on NFS, at a load average of 8 to 9.

A canvas wider than the reference has larger maps: a leveled view without a
crop, 21471x11613 with camera rectangles of 148 and 153 megapixels, has x maps
of 37.5 and 39.6 MB and y maps of 13.3 and 12.0 MB, 103 MB for the seven files
where the classic form has 3.6 GB. `kMaximumCopiedSnapshotBytes` went from 16
to 64 MiB so that a rollback copy or an in-game load snapshot still copies
such a map instead of reflinking a file written moments earlier.

### Later loads

One load gets the renderer's images. A second process, and each later pipeline
of the same process, loads the compact files:

| Load | Seconds | Of which |
| --- | ---: | --- |
| Second process, NFS | 0.60 | snapshot on local scratch 0.02, its check 0.13, hash 0.01, `load-masks` 0.29, `load-verify` 0.02 |
| Second process, local disk | 0.71 | `load-source-check` 0.13, `load-masks` 0.42 |
| Second process, local disk, `HM_TEST_STITCH_UNRELIABLE_METADATA=1` | 0.91 | snapshot 0.25, its check 0.12, `load-masks` 0.29 |
| First load with `HM_STITCH_HANDOFF=0`, NFS | 0.65 | `load-masks` 0.34 |
| Program mode on NFS: after the solve, mask pass, playback | 0.26, 0.55, 0.67 | the first from the images, the others from the files |

The same loads of the base's files took 3.9 to 4.1 s on NFS and 0.9 to 1.2 s
on local disk in the table above. Decoding is faster too: hm-cupano's loader
takes 0.28 to 0.32 s for the compact files and 0.50 to 0.55 s for the base's,
because the 1-bit seam decodes in 0.11 s where the 8-bit one takes 0.34 s.
The Program-mode run (`HM_NO_SCOREBOARD=1`, to "playback restart complete")
took 29.5 s, with the timed mask pass loading the compact generation from its
files.

The same loads were measured twice more on a quiet host, at load averages of
3 to 9. A second process took 0.54 and 0.53 s on NFS and 0.51 and 0.51 s on
local disk, and 0.57 and 0.52 s with `HM_TEST_STITCH_UNRELIABLE_METADATA=1`.
The first load with `HM_STITCH_HANDOFF=0` took 0.56 and 0.53 s on NFS and
0.51 s on local disk. A second process on the base's generation took 2.62 s
on NFS (snapshot 0.67, its check 0.29, hash 0.54, `load-masks` 0.45,
`load-verify` 0.55) and 0.85 s on local disk. Two more Program-mode runs on
NFS took 25.5 and 20.3 s, with loads of 0.27, 0.66 and 0.65 s and of 0.21,
0.49 and 0.48 s.

### The stitcher gets the same masks

Three equalities, each checked on the reference project and on the cropped one:

- The masks `FillControlMasks` makes of a render's images equal what
  hm-cupano's `ControlMasks::load` makes of that render's files, in both forms.
- The compact files load to the same masks as the classic ones.
- The classic files are the base's, byte for byte: the base's `panorama-render`
  and this one under `HM_STITCH_ARTIFACT_FORMAT=classic` wrote eight identical
  files for each project.

The first two are a mode of `control_mask_images_test` that is off by default:

```
HSTREAM_TEST_CONTROL_MASKS_PROJECT=<directory with autooptimiser_out.pto, left.png, right.png> \
HSTREAM_TEST_CONTROL_MASKS_SCRATCH=<scratch directory> \
  bazel-bin/src/libs/stitching/control_mask_images_test
```

It printed a 16526x5418 canvas with cameras at (0, 0) and (6520, 0), and a
12050x3259 one with cameras at (0, 0) and (3674, 0). This mode and the one of
`player_frame_overlap_test` in the table below (`HSTREAM_TEST_OVERLAP_GAME`)
are manual: no automatic run sets their variables, so a change to what they
call has to run them by hand. In the pipeline, a run
with `HM_STITCH_VERIFY_HANDOFF=1` and `HM_STITCH_VALIDATE_STAGED_FILES=1` on
each filesystem decoded the staged and the published files beside the images
and found them equal. The generation the base's CLI and this unit's CLI
published for the same solve decode to the same four maps, the same seam
labels and the same placements.

The desktop did the same on a cropped view. Clean, then Play in Stitching
Calibration mode, with the leveling and crop dialogs answered by the test
driver and both switches on, game on NFS, load average 5 to 7: one render of
the 12050x3258 canvas (`render-native` 1.42 s), `canvas-validate` 0.44 s on
the images and the files, a first load of 0.32 s from the images with the
published files decoded beside them (`load-masks` 0.22 s), and 0.30 s for the
load of the pipeline rebuilt for playback, from the files. The run took 20.1 s
from Clean to the first stitched frame, 14.3 s of it the machine's. The same
in Program mode, at a load average of 10 to 12, took 31.9 s to the first
Program frame, 26.0 s of it the machine's: the three loads took 0.32, 0.29
and 0.28 s, the first from the images and compared with the files, and the
timed mask pass published its mask over the compact generation. Both runs
were repeated at the unit's last code commit, at load averages of 3 to 6:
22.0 s from Clean to the first stitched frame, 16.3 s of it the machine's,
with loads of 0.33 and 0.32 s; and 28.2 s to the first Program frame, 22.4 s
of it the machine's, with loads of 0.32, 0.29 and 0.34 s.

### Who reads a compact generation

Every reader found by searching for the artifact names, and how it was held
to a compact generation:

| Reader | Reads | Checked by |
| --- | --- | --- |
| hm-cupano `ControlMasks::load`, for the NVIDIA stitcher element and the AMD stage through `LoadControlMasks` | maps, placement tags, seam | `panorama_render_test`, `control_mask_images_test`; the second-process and Program-mode loads above. The AMD stage ran on AMD hardware on 2026-12-13, see "Older software and other platforms". |
| The load's own checks in `ConfigureStitching.cpp` and `CanvasConstraintCheck.cpp`: dependency order, byte bounds, placement tags, map headers, seam layout and labels, fingerprint, snapshot | tags, headers, seam, bytes | `configure_stitching_test`, on trusted and untrusted metadata, with the lightweight canvas check; the loads above |
| `HuginProject.cpp`: validation from files, `PromoteArtifacts`, `Reframe`, seam and map normalization | maps, seam, tags; a reframe reads the project and the stills | `hugin_project_test`: a native generation is promoted with its files as they are, a view is reframed again from a compact generation, a staged render validates from its files alone |
| The timed rink-mask pass | a load from the files | the Program-mode run above |
| `PlayerFrameOverlap.cpp`, an experiment's frame selection | placement tags, map scanlines | `HSTREAM_TEST_OVERLAP_GAME=<game> player_frame_overlap_test` printed the same canvas, mask and hash for a compact game and for the base's game |
| `PlaybackRinkMap.cpp`, `RinkMapBackend.cpp`, the seam repair in `ConfigureStitching.cpp` | placement tags | the placement reader of the second row |
| The saved-still preview, desktop and web (`StitchingStillImage.cpp`, `CalibrationImage.cpp`, `WebSavedCalibration.cpp`) | `s.png` or `panorama.tif`; the maps and the seam by `stat` only | `hstream-web-job` `calibration-still-read` on copies of a compact and of the base's game, marked complete by hand because a CLI run has no desktop owner: both previews are 2048x671 from `panorama.tif` and byte-identical. On the game the desktop run above calibrated it needed no marking and gave the 2048x553 still of the cropped view. |
| The leveling and crop dialogs, the rink map, `StitchingReframe.cpp`, the web adapters | `autooptimiser_out.pto`, `hm_project.pto`, `left.png`, `right.png`, `stitching_canvas_provenance` | these five files are byte-identical in the two generations; the desktop run above went through both dialogs |
| `RinkFramingControls.cpp`, `WebCalibrationControls.cpp` | names, for `stat` and existence | reading the code |
| `hstream-calibration-export` | the load, then a byte copy with a SHA-256 of each file | run on the game the desktop's Program-mode run calibrated: it exported the 12050x3258 generation with its mask |
| `scripts/benchmark_stitching.py` and the other scripts | TIFF tags through their own parser, byte copies, `panorama.tif` | reading the code; not run |
| HockeyMON `hmlib/stitching`: `load_native_calibration`, `validate_artifact_generation`, `read_mapping_arrays`, `load_owner_seam_mask`, `read_mapping_canvas_size`, the same files at hstream's pin and in the checkout that ran | tags, maps, seam, each file's SHA-256 | run on that export: the manifest verifies, and the maps and the seam equal a decode of the game's own files. Run on the reference generation against the base's as well: the same canvas, positions, maps and seam |
| HockeyMON's Python blender, `blender2.make_seam_and_xor_masks` | **the camera pixels of `mapping_000N.tif`**, when it rebuilds a seam with `enblend` | not supported on a compact generation, see below |
| HockeyMONWeb | names, upper byte bounds, copies, the sidecar | reading the code; it needs nothing |

HockeyMON's Python blender (`stitching.python_blender`, not the default)
rebuilds `seam_file.png` with `enblend` from the two `mapping_000N.tif` files
when the seam is missing, when the rebuild is forced, or when a mapping file is
newer than the seam. A compact generation has coverage in those files, not
pixels, so such a rebuild would make a seam from two masks. The render writes
the seam after the six mapping files so that the timestamps never ask for it,
and a copy that keeps timestamps keeps that; a copy that does not could ask
for it. Nothing in HockeyMON was changed. It would need to refuse the rebuild
for a placement file that has one sample a pixel.

### Older software and other platforms

The installed package (`0.0.1797101569+git.e289fa6`, master before the
in-process renderer) was run on a copy of a game this unit calibrated: it
validated the generation, loaded it in 0.5 s (`load-validate` 0.13 s,
`load-masks` 0.27 s), played to the end of the run and left the eight files as
they were. It rebound the sidecar to the copy's files and kept its generation
and fingerprint, which is its own hash over the compact bytes. Its
`hstream-web-job` made the same saved-still preview as this unit's. A later
package of master (`0.0.1797170467+git.072923e`) did the same with a copy of
another game the unit calibrated: `load-validate` 0.16 s, `load-masks` 0.33 s,
the eight files untouched, the sidecar rebound with its generation and
fingerprint kept, and the same saved-still preview. The hm-cupano loader
HockeyMON pins (`ffc0043`) loads the compact generation to the same masks.

`control_mask_images_test`, `panorama_render_test`, `hugin_project_test`,
`configure_stitching_test` and `transaction_state_test` pass under ROCm and
in the Ubuntu 24.04 package builder image with OpenCV 4.6.0, libtiff 4.5.1 and
libpng 1.6.43. That image predates the one that carries DeepStream, so the run
installed the package at its start, as the image's own entry point does. The
first four pass on the Jetson. `transaction_state_test` passed there in six
runs of the unit and of its base, then failed in one full run and in 3 of 5
repeats at the head while other jobs held the Jetson at a load average above
30. The cases that fail are the recovery markers', which the unit does not
touch: they compare a directory's modification time with a marker's, and that
kernel stamps both on a 4 ms tick. On the Jetson four other tests of the
stitching library fail as they do at the base, and `scoreboard_selector_test`
fails in some runs there, at the base and at the head alike. The stitcher
element's `one_pass_stitcher_test`, which needs a GPU, passes on `mini` and on
the Jetson.

The AMD stage's load ran on AMD hardware on 2026-12-13: `ripper`, an RX 9060
XT with ROCm 6.4.1, the default ROCm CLI, on two private copies of the game
that `mini` had calibrated from the same solve, one in each form. With
`apply_camera.crop_output_image=0` the encoded Program picture is the whole
panorama. The build before this unit on the classic copy, this unit on the
classic copy and this unit on the compact copy wrote the same 120-frame HEVC
stream bit for bit, with the same 2,469 track observations.
`hip_program_fixture --verify-reset`, which creates the stitcher by itself as
well, passes on the compact copy, and the shared element's
`one_pass_stitcher_hip_test` passes. `docs/amd-gpu.md` has the command, the
stream's hash and the load records: the lock's four records took 3.7 to 4.7 s
for the classic copy and 1.0 to 1.9 s for the compact one on that host's NFS
mount. A copy calibrated on one host and loaded on the other kept its
generation token and fingerprint; the second host's first load rewrote the
bindings, where the same NFS file has another device number.
`saved_stitcher_graph_test` fails on that host with the same assertion at
master, at the base and at the head.

### Records and switches

- `render-write` carries the file and its size: `mapping_0000_x.tif 8790054
  bytes`. `render-native` ends with `compact` or `classic`.
- `canvas-validate` says what the coordinate pairs and the seam labels were
  read from: `rendered images`, `rendered images and files`, or `files`.
- `load-snapshot` and `load-masks` say `rendered images` for the load that was
  handed them. That load prints no `load-snapshot-check` and no
  `load-identity`. `load-masks` says `rendered images and files` when
  `HM_STITCH_VERIFY_HANDOFF=1` made it decode the published files beside the
  images, so a log shows whether a run compared them.

Four environment variables, all diagnostic, none a `configs/baseline.yaml` key:

| Variable | Effect |
| --- | --- |
| `HM_STITCH_ARTIFACT_FORMAT=classic` | an in-process render writes the uncompressed files with RGBA remaps and an 8-bit seam, byte for byte what it wrote before |
| `HM_STITCH_VALIDATE_STAGED_FILES=1` | the staged maps and seam are decoded as well and have to equal the images; `canvas-validate` took 0.92 and 1.36 s with it, 0.79 to 0.89 s on a quiet host |
| `HM_STITCH_HANDOFF=0` | no images are kept: the first load reads the files like every other |
| `HM_STITCH_VERIFY_HANDOFF=1` | the load that takes the images also decodes the published files and fails unless the masks are equal; `load-masks` took 0.54 and 0.43 s with it, 0.36 to 0.38 s on a quiet host |

The format is `compact` or `classic`, and the other three are `0` or `1`; unset
or empty is the default. Any other value fails a calibration or a reframe
before it renders in process. The three switches used to read every value but
their one as unset, so that a comparison run started with `=true` passed
without comparing.

### After review

Five changes followed the three steps, none of them to what a render writes
or to how a load reads it:

- A native publication keeps its rendered images only for a caller that asked,
  which the stitcher's own configure and reframe calls do. A web job's
  saved-view edit and `stitching-replay` held the maps and the labels until
  they exited: 523 MB for the reference canvas, by the images' sizes.
- `hugin_project_test` plants defects in the second band of the in-memory
  scan as well; all of them sat in the first.
- `load-masks` says when the hand-over was compared with the files.
- The three switches refuse a value that is neither `0` nor `1`.
- A second `LoadControlMasks` under a lock that handed its images over is
  refused. It used to ask hm-cupano to load from the working directory.

The unit's head before them (`88aec264b`) and after them ran in turns inside
one hold of the timing lock on `mini`, each a from-scratch calibration of a new
copy on NFS, at a load average of 5.0 to 5.5 when each run began. In seconds:

| Record | Before | After |
| --- | ---: | ---: |
| `render-native` | 1.87, 1.85 | 1.52, 1.80 |
| `render-write`, the eight files summed | 3.46, 2.73 | 2.08, 2.77 |
| `render-write`, the longest | 1.06, 0.95 | 0.80, 0.93 |
| `canvas-validate` | 0.14, 0.13 | 0.13, 0.13 |
| `publish-prepare` | 0.02, 0.02 | 0.02, 0.02 |
| `publish-commit` | 0.03, 0.03 | 0.03, 0.03 |
| `load-source-check` | 0.04, 0.04 | 0.04, 0.04 |
| `load-snapshot` | 0.00, 0.00 | 0.00, 0.00 |
| `load-masks` | 0.05, 0.05 | 0.05, 0.05 |
| `load-verify` | 0.04, 0.04 | 0.06, 0.04 |
| `load-gpu` | 0.09, 0.08 | 0.09, 0.08 |
| **Validate, hash, publish and load** | **0.42, 0.40** | **0.42, 0.39** |
| Phase "maps, seam, panorama, publication" | 2.1, 2.1 | 1.7, 2.0 |
| Machine time of the run | 11.4, 10.6 | 10.3, 10.9 |

Each run wrote the same 741.3 MB. Two more runs of the new head, each alone in
the lock while other jobs held the host at a load average of 13: without a
switch, `render-native` 1.77 s, 0.45 s for the bold row and 12.5 s in all;
with `HM_STITCH_VALIDATE_STAGED_FILES=1` and `HM_STITCH_VERIFY_HANDOFF=1`,
`canvas-validate` 0.81 s as `rendered images and files`, `load-masks` 0.47 s
as `rendered images and files`, and 13.4 s in all. Both comparisons found the
files equal to the images. A run started with `HM_STITCH_VERIFY_HANDOFF=true`
ended 9.6 s in, after the solve and before the render, and published nothing:

```
HSTREAM_CALIBRATION stage=calibration status=failed message=INVALID_ARGUMENT: HM_STITCH_VERIFY_HANDOFF must be 0 or 1
```

Not done here: a package build in each builder image. The unit adds `-lz` to
the renderer's link options and a library to the stitcher plugin and to the
AMD stages, and the two images link with different linkers. Only the unit's
tests were linked in the Ubuntu 24.04 image.
