# Stitching calibration wall time

Where the time goes between pressing Play on an uncalibrated game and the
first stitched frame. The goal this document serves is that interval as close
to 5 s as possible: a full stitching calibration, everything up to the point
where a stitched run can be played, without the time the operator spends
answering dialogs. What a dialog computes before it can be answered counts.
[Target](#target) holds the budget.

Timelines 2 and 3 were measured on 2026-12-12 with the timing records
described below built on master `44b3d76c1`, whose calibration code is that
of `2d24e2302`. The host is `mini`: Ryzen 7 9800X3D (8 cores, 16 threads),
RTX 5090, Hugin 2025.0.1, enblend 4.2. Timeline 1 is read from two earlier
desktop runs of an installed package. Games are two GoPro cameras, 7680x4320
HEVC 10-bit at 59.94 fps, seven chapters each, on an NFS 4.2 home over a
20 Gbit link (1.0 GB/s sequential write). Each timeline is one run, taken
while other jobs used some of the CPU. The stitcher load was changed after
those runs and timed again on master `e443e2b70`, that day and the next: the
last row of timeline 3 and "The stitcher load on NFS" are from those runs.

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
written for the pairs a solve tries", came from another scratch benchmark and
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
stitcher load took 68 s where it took 6 to 8 then, Clean's cleanup 3.4 s and
Play's 0.10 s. These runs were made without the changes to the load:
"The stitcher load on NFS" has what a load takes with them.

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

The CLI start row is that run's. Since then a start whose sources are
unchanged keeps the saved camera roles and offsets, so a Play that follows a
Clean no longer loads the rink model or synchronizes: from its start to the
retained frames the CLI took 2.0 s in a later run of this flow, and 6.0 and
7.1 s in two runs of master beside it ("The start of the process").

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
| 109.4 s | 3.7 s | Load the stitcher: checks on the published files 0.1 s, snapshot on local scratch 1.5 s, its checks and hash 0.9 s, masks 0.5 s, verification 0.6 s, GPU 0.1 s |

The load row is from a later run of the same command. In the run of the rows
above it the load took 8.4 s: validation with snapshot 5.9 s, masks 0.4 s,
verification 1.9 s, GPU 0.1 s. The same run on local disk loads the stitcher
in 0.9 s; everything else is within a few seconds of the NFS figures.
`enblend` took between 10 and 30 s over nine runs with the same stills and
control points.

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
  on NFS. `calibration_frame_exif_test` holds the two rewrites to the same
  bytes for PNGs laid out like the stills.
- **Stills are written for the pairs a solve tries.** The four pairs are
  consecutive frames, 50 ms of video: nothing sets
  `calibration-sample-span-ns`. The matcher, which shrinks a frame to 1920
  pixels of 8-bit gray, takes them from memory, and only the pair a Hugin
  attempt is given is encoded and tagged. That is the pair the solve
  publishes, and also the pair of any attempt that was turned down first.
  Since an attempt starts on stand-ins
  ([handoff](#handoff-the-frames-a-solve-matched-go-straight-on)), nothing
  opens the stills of one that is turned down. A selected-frame plan or match
  inspection keeps every still: those are encoded on up to eight threads
  (eight at once took 1.4 s on local disk in a benchmark, one took 1.0 s) and
  tagged two at a time, and the matcher takes the frames that were downloaded
  for them. A larger set is matched from its stills, decoded four pairs at a
  time, as retained and writer-made stills are.
- **Host memory, 0.4 to 1.7 GiB more at the peak of a plain run.** At most
  eight frames are in memory: 1.6 GB of 16-bit frames, or 1.1 GB of 8-bit
  frames with their alpha channel and 0.8 GB of the matcher's copies without
  it. The four matchers that run beside each other allocate on top of that.
  `hstream-cli`'s resident size went from 4.1 GiB with the frames captured to
  6.3 GiB during matching. Its peak over a whole run, from the process
  sampler: 5.25 and 5.81 GiB in two runs before the change; after it 6.22,
  6.27, 6.31 and 6.90 GiB in four plain runs, 6.31 and 7.12 GiB
  end-relative, whose file-backed pairs are now decoded four at a time where
  it was one, and 6.84 and 6.85 GiB with both chapters forced through
  ExifTool. In the CPU harness the peak was 2.8 GiB above the process before
  calibration for a plain solve and 3.0 GiB with every still kept or retained.
  The bound is the same on every host. `runtime.gpu_memory_profile` does not
  lower it: the CLI's configurator resolves the profile and hands the
  stitcher the settings it implies (buffer counts, the compact workspace),
  and `create_control_points`, three calls below the stitcher, is given
  neither the profile nor any of them. A small unified-memory device, which
  resolves the profile to `low`, therefore takes the same eight frames and
  four matchers. No calibration of 8K sources was run on one: the Jetson
  these changes were built and tested on is an AGX Orin with 61 GB, and its
  tests use small frames.
- **Retaining a plan's stills, 6 to 20 s.** `PublishPlayerFrameInputs` copies,
  hashes, decodes for a thumbnail and syncs the eight stills one after
  another. In the CPU harness that took 6 s on local disk and 20 s on NFS,
  after 1.8 s for the downloads and encodes.
- **`nona`, 16 to 32 s.** About 11 s of every run is one thread writing the
  coordinate maps. The remapped RGBA pixels, two thirds of the bytes, are read
  by `enblend` only: the stitcher reads the placement tags, the maps and the
  seam. A calibration now runs `nona` and `enblend` only where the in-process
  renderer does not apply or `stitching.canvas_renderer: hugin` asks for them.
- **`enblend`, 10 to 30 s.** Nearly all of it is OpenMP threads spinning
  while they wait, and how long that takes depends on what else wants the
  cores. Calibration now starts it with `OMP_WAIT_POLICY=passive`, unless the
  process was started with a policy of its own. The cropped blend took 4.4 to
  4.8 s and 7.7 to 7.9 CPU-seconds in five runs with it, against 5.4 to 15.3 s
  and 20 to 153 CPU-seconds in five runs without, taken in turns on the same
  busy machine, and wrote the same seam mask in all ten. `panorama.tif`
  differs between any two `enblend` runs either way. `nona` does not change
  with it.
- **NFS, 3.5 to 3.7 s for the stitcher load after a solve, down from 8 to 11 s.**
  A game on NFS never takes the bindings fast path, so each identity check
  hashes the generation again (1.32 GB on the uncropped canvas, 624 MB on the
  cropped one), and a load decodes a private copy of the artifacts. What is
  left is one read of the generation from the server, two hashes from memory,
  one seam decode by the checks, and hm-cupano's own decode of the seam and
  the maps; see "The stitcher load on NFS" below. The work needed is about
  0.5 s. A calibration loads once where the solve keeps its graph, twice
  where playback is rebuilt after it and three times in Program mode ("What
  runs more than once"), 2.2 to 2.3 s each after the first, and every later
  Play loads once. Two things can still add seconds.
  When the host has to reclaim memory to make room for the load's own pages,
  it can give up the published files before the verification, which then
  reads them from the server again: a load of 7.2 s was recorded that way. In
  that load and in one of 5.4 s the copy itself also took 2.3 and 2.8 s where
  it usually takes 1.5 s, while the host reclaimed; what waited there was not
  traced. And the copy waits when the scratch disk stops taking writes. A managed run on shared
  storage keeps its copy in the game and takes 5.2 to 7.4 s. These are the figures of a generation
  `nona` and `enblend` rendered, or one in the classic form. An in-process
  render's generation is 25 MB, its first load takes the renderer's images in
  0.2 to 0.3 s and a later one reads the files in 0.6 s
  ([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)).
- **The mask pass, 22 to 28 s in those logs.** A second pipeline for one
  frame: about 10 s to tear down, configure and build its graph, then the
  capture of the frame and the mask. Those two took 12 to 13 s in the logs
  and 16 s on a 16673x5418 canvas, where they take about 6 s now
  ([The mask pass](#the-mask-pass)). The rink model's session is created
  again, beside the capture.
- **Graph and configuration passes.** Each pass configures again (2 to 17 s
  in the logs). Every teardown also waited out a fixed second, which is gone
  ([Teardown](#teardown)).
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
- **Starting a tool, 0.2 to 0.4 s a call in these timelines, now under a
  millisecond.** Every Hugin tool the solver runs and every ExifTool run paid
  for a copy of the calling process's page tables and for one or two 100 ms
  waits after the tool had gone. See "Starting a tool".

## What runs more than once

| Work | Times | Why |
| --- | ---: | --- |
| Full render of maps, seam and panorama | 1 per solve, 1 more per saved leveling or crop edit | The dialogs inside a solve come before the render. An edit saved afterwards is a reframe: maps, seam and panorama are built again and the rink mask and scoreboard are invalidated. Leveling and crop saved separately are two reframes. In the timelines the render is `nona` and `enblend`. |
| PNG encode | 2 for each pair a solve attempt is given; 8 with a plan or match inspection, and for a writer-made set | A reader's frame becomes a file when an attempt is given its pair or something keeps it. An attempt that is turned down on stand-ins has opened neither still. Writers make their files before matching |
| ExifTool rewrite | 2 for each pair a solve attempt is given, and 2 more for the pair's stand-ins when the solve matched from memory; 8 with a plan or match inspection | A still is tagged before anything opens it or before it is kept, and a stand-in before `pto_gen` reads it. The rest stay untagged |
| Read of a frame's metadata from its GoPro chapter | 8 when the frames come from one chapter of each camera or every still is tagged; otherwise 2 for each pair a solve attempt is given | Milliseconds each. A frame is read once |
| ExifTool read of a chapter | None for a GoPro chapter the native reader takes. For any other: 2 for frames from one chapter of each camera; otherwise 2 for each pair a solve attempt is given, or every chapter with a plan or match inspection | Only a tagged still needs its chapter |
| GPU download of a calibration frame | 8, and 2 more for each fallback pair that is tried | Only the frames of the pair with the most matches stay in memory for their stills |
| Decode of `left.png` and `right.png` | 2 per render that reads the stills, which is `nona` and the in-process render of a reframe or of retained or writer-made stills; 2 in the leveling dialog; 8 in the matcher for retained or writer-made stills | Every tool starts from the files, and so does the in-process render unless a solve that matched from memory hands it the frames |
| SHA-256 of the whole generation | 4 in a calibration-mode CLI run, 16 in a Program-mode run up to the scoreboard selector | NFS only. Counted in from-scratch runs on the 1.32 GB generation with a preloaded counter on OpenSSL's digest calls, 0.55 to 0.75 s a pass, all from memory since the snapshot moved to local disk. Calibration mode: publication, the load's two, the completion message. Program mode: publication; two per load, six in all; two completion messages; the configurator three times (each reconfiguration's validation and the timed-mask input check); the mask pass three times (the stitcher's output check, `create_field_mask`, the rink profile save); the scoreboard selector once. A reframe was not counted. A compact generation is 25 MB a pass, and the load that takes the renderer's images hashes once, in its verification, not twice ([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)) |
| Stitcher load | 1 in calibration mode where the solve keeps its graph, 2 where playback is rebuilt after it, 3 in Program mode | One per pipeline, counted as `load-snapshot` records. `calibration/restart` says `kept` or `rebuild`. The graph is kept with unrestricted playback where the solve's frames and playback both start at zero, as in the CLI runs under "Target". A playback start or a reference time other than zero rebuilds it, as in timeline 2, and so does playback at normal speed. The first load after an in-process render takes the renderer's images and makes no snapshot, and its record says `rendered images`; the others read the files |
| Pipeline build and configuration | 1 in calibration mode where the solve keeps its graph; 2 builds and 1 configuration where playback is rebuilt after it; 3 of each in Program mode | Alignment, mask, playback. Builds are counted as `startup/pipeline` and `restart-create` records, configurations as `startup/stitching`. A rebuild after the solve replaces the graph in the same pass and does not configure again |
| Cleanup of the stale calibration | 1 per Play that calibrates, 1 more per Clean | In the desktop's own process: 0.03 to 0.05 s where nothing is left to delete and 0.13 to 0.57 s for 14 files on NFS, in ten runs; 0.10 s and 3.4 s on a busy server. It was an `hstream-cli --clean` process, 1 to 3 s each. The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles unless the game's source record still vouches for them, 1 in the crop dialog (CPU), 1 for the mask | Never kept. The mask's is created while its frame is captured |
| SHA-256 of the two stills in a dialog | 3 per dialog; 1 per Play of a calibrated game whose crop is not yet reviewed | The snapshot, its copy and the check at accept. Play used to hash before it looked whether the crop was reviewed, on every Play. |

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
8-bit one, is allocated before the attempt starts a session: a GPU without
room for all of it keeps those and runs the model on the CPU, as it did. That
order has one gap. An attempt that is superseded before inference releases
its 8-bit canvas, and if it is tried again while its session is still being
created, it takes that creation over and allocates the canvas after it. On a
GPU without room for both, the second attempt fails with "Could not allocate
the ungraded rink-mask calibration canvas", where creating them in turn, as
master does, keeps the canvas and runs the model on the CPU. The rotation
scratch stays allocated between attempts and has no such gap. No run has
reached this. The reload after a live rotation is as it was, with the session
created after the reload: an attempt there can end before inference, when a
newer rotation owns publication.

A session that finds no room on the GPU says so twice: in
`HSTREAM_ONNX_FALLBACK` on stderr when it happens, and in a progress record,
"GPU memory exhausted; finding the ice surface on CPU (may take longer)". The
attempt that takes the session writes that record: as it takes it when the
session went to the CPU while it was created, and at once when the GPU runs
out during inference. The thread that creates the session does not write it:
the desktop and the browser read the last progress record as the state of the
run, and a creation can meet the GPU's limit after the attempt that asked for
it has failed. A session nobody takes never writes it. The stderr line still comes
from the creating thread when it happens, so it can follow the failed record
of an attempt that gave its session up. The failure synthesis reads that line
as a recovered out-of-memory condition and drops the allocation evidence and
the recent diagnostic lines it had collected; the failed stage and its message
stay.

A Stop does not wait for that session. The stitcher keeps its creation in an
object that outlives the frame (`RinkModelPrewarm`). A capture or a mask that
is cancelled or fails gives the session up and returns, the wait for a session
that is not ready yet ends at a Stop too, and the thread creating the session,
which is named `rink-session`, drops it when it has it. Creating a session
cannot be interrupted, so the process still exits only when that thread has
ended, where the stitcher is destroyed: it prints "Waiting for the rink
model's session, which is still being created and cannot be interrupted" and
waits. That wait is in the disposal of the pipeline, whose watchdog allows
30 s, and no longer in the stop, where a cancellation has 5 s during preroll
and the graceful stop 13 s. A creation that outlasts the 30 s ends the process
through that watchdog: status 70 and "FATAL: Pipeline dispose did not finish
within 30 s; shutdown is wedged", followed by the name of every thread and the
kernel routine it waits in, the creating thread among them as
`name=rink-session`. Like any exit through a shutdown watchdog, on master too,
it leaves the recording's ownership record behind: a run from the command line
that ended that way left `_hockeymon/game-operation.yaml`, and the next run on
the game was refused with "Game is owned by pipeline ..." until the ownership
review of `docs/ownership-recovery.md`; the desktop's supervised launch was not
tried. On master a Stop during the capture finds no session in progress. The longest creation of the real model in any run is the 13.2 s
above, so that exit was provoked: with `HM_SHUTDOWN_WATCHDOG_SECONDS=2` and
the timed-mask lifecycle test's stand-in session, which takes 5 s to create,
the stopped run printed the line, then "Pipeline dispose did not finish within
2 s" with `name=rink-session wchan=hrtimer_nanosleep` in its list, and exited
70. `/proc` showed the thread under that name in each of the seven samples taken
before the process was gone. With the real model a second thread carries the
name, and keeps it: ONNX Runtime starts a thread of its own with the first
session of a process, from the thread that creates that session, and it stays
until the process ends. A `rink-session` that waits in a futex while no
session is being created is that one. Interrupted Program runs on the
16673x5418 canvas, master and this build taking turns, nine runs each for the
first Stop and four for the second:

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
`stitching.canvas_renderer: hugin` selects them, in a configuration layer, as
`--options=stitching.canvas_renderer=hugin` or as **Map renderer** in the
desktop and the browser, and a project the renderer declines, or fails on,
falls back to them by itself. The runs below that name the setting were made
with the environment variable that was the switch before it, on the same
path.
`docs/dynamic-one-pass-stitching.md` describes the artifacts, how the renderer
gets nona's maps from `pano_trafo`, what it declines, and the setting.

### The same solve as timeline 3

A new game, default framing, `hstream-cli --stitching-calibration-only
--enable-sinks=FAKE`, one run each on `mini` while other jobs used the machine.
The phase is `calibration_timeline.py`'s "maps, seam, panorama, publication",
from the projection to the published generation.

| Run | Canvas | Render | Validate, hash, publish | Phase |
| --- | --- | ---: | ---: | ---: |
| Timeline 3: `nona`, `enblend`, game on NFS | 16673x5418 | 55.5 s | 1.5 s | 57.0 s |
| `stitching.canvas_renderer: hugin`, game on NFS | 16673x5418 | 30.9 s | 1.3 s | 32.2 s |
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

A render that is not handed its frames (a reframe, retained or writer-made
stills) waits first on the two stills, which the same process wrote as PNG
seconds earlier (0.67 s to decode), and on the transform with its maps and
check (0.58 s). A solve that matched from memory hands it the frames, and
then nothing is decoded ([handoff](#handoff-the-frames-a-solve-matched-go-straight-on)).
In the classic form this run wrote, the two RGBA remaps and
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
  solve; with `stitching.canvas_renderer: hugin` 53.0 s of `nona`, 38.6 s of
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
answerable, which was still `nona` on a reduced project and the crop dialog's
two models. The stitcher load after the solve (10.5 s) and reading the
retained stills back (10.0 s) were then the two largest machine costs of the
flow. That run had none of the changes to those three. The dialogs' times
with them are under timeline 2's table and a load's in "The stitcher load on
NFS"; retained stills are decoded four pairs at a time ("Three timelines").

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

## The stitcher load on NFS

One load of the uncropped generation from timeline 3's command, game on the
NFS home: 1.32 GB hashed, 1.49 GB with the two stills. "Before" is unchanged
master, twice: timeline 3's run and a second run of the same day. "Now" is a
run of the day after.

| Part | Record | Before, timeline 3 | Before, second run | Now |
| --- | --- | ---: | ---: | ---: |
| Artifact lock and checks on the published files | `load-source-check` | | | 0.09 s |
| Private snapshot: one read of the generation from the server | `load-snapshot` | | | 1.53 s |
| The checks again on the snapshot, with the seam's one decode | `load-snapshot-check` | | | 0.31 s |
| SHA-256 of the snapshot | `load-identity` | | | 0.57 s |
| The four above | `load-validate` | 5.92 s | 8.90 s | 2.50 s |
| hm-cupano reads the maps and the seam | `load-masks` | 0.44 s | 0.49 s | 0.48 s |
| SHA-256 of the published files | `load-verify` | 1.90 s | 1.92 s | 0.60 s |
| GPU | `load-gpu` | 0.10 s | 0.11 s | 0.13 s |
| **Load** | | **8.36 s** | **11.43 s** | **3.71 s** |

The two runs before the change differ by the wait described first below. The
NFS client's counters (`/proc/self/mountstats`) show where the bytes of the
last column came from: 1.32 GB from the server while the snapshot was made,
none during either hash or hm-cupano's decode. Five more loads after a solve
took 3.47, 3.72 and 3.74 s, and 5.39 and 7.17 s while the host reclaimed
gigabytes of memory during the load; "What a load still depends on" below has
those two.

A Program-mode run loads three times, once per pipeline. Only the first load
reads from the server; the published files are then in the page cache and the
snapshot of the second and third is a copy from memory:

| Load | Before | Now | Of which the snapshot |
| --- | ---: | ---: | ---: |
| After the solve | 12.6 s | 3.7 s | 1.52 s |
| Mask pass | 9.9 s | 2.2 s | 0.20 s |
| Playback | 14.3 s | 2.3 s | 0.23 s |

The kernel reclaimed no page during that run (`pgsteal` in `/proc/vmstat` did
not move), and it built no TensorRT engine; the run before the change built
one in its playback pass. The client's counters agree with the table: 1.3 GB
from the server during the first load, nothing during the other two.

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
which is on the game's filesystem, is taken as snapshot scratch. Its loads
are of files written 0 to 3 s earlier, and the second table below is from it.
With the snapshot kept in the game and its large files reflinked again, the
probe's first load took 14.1 s, 9.6 s of it in the snapshot.

### The copy stays in memory

The copy needs no durability, and it is gone a few seconds after it is made.
So nothing on scratch is synced, and each copy is written once into a file
that was just created and is never truncated. The second rule is there
because ext4 takes a truncate to nothing followed by writes for a file that is
being replaced, and at `close()` allocates its blocks and starts writing them
out (`auto_da_alloc`). The first version of this change emptied each new file
with `ftruncate` before it copied into it, and every load sent its whole copy
to the scratch disk and waited in `close()` for the disk to take it. A copy is
now truncated only after the filesystem was asked to make it and stopped
part-way, which does not happen on scratch, and `configure_stitching_test`
counts the truncations. What background writeback has not reached when the
snapshot is removed is dropped unwritten.

A build with the truncate and one without it, in turns, in the probe:

| | With the truncate | Without |
| --- | ---: | ---: |
| Loads with no other writer started, ten each | 3.80 to 4.70 s | 3.21 to 3.74 s |
| While another process wrote 270 MB/s to the scratch disk through the page cache, six each | 3.73 to 21.6 s | 3.21 to 4.05 s |
| While it wrote to another disk instead, four each, at a load average of 22 to 27 | 3.99 to 15.3 s | 3.85 to 5.26 s |
| `close()` of the copies, per load, in the sixteen of those traced with `strace` | 0.35 to 17.6 s | 0.03 s at most |
| Of the copy's 1.32 GB, dropped unwritten with the snapshot, first row | none | 0.96 to 1.32 GB |
| Allocated on disk 1.5 s after the copy (`filefrag`), two loads each | all of it | none and 0.25 GB |

A single `close()` took up to 10.4 s with the truncate. The loads of the
"Without" column were timed on a build that removes the truncate and nothing
else; the last row, and the loads after a solve in the table at the top, are
of the code as it is. A busy host alone costs little: the loads of the first
row ran at a load average of 11 to 15.

On the Jetson used for build checks the truncate was most of the load. Its
home is the same NFS export, which it reads at about 140 MB/s, `TMPDIR` is
unset, and the copy goes to `/var/tmp`: ext4 on the SD card. With the truncate
four probe loads took 39.95 to 40.74 s, 35 to 37 s of each in the snapshot:
1.3 GB written to the card inside `close()` at about 36 MB/s. Without it four
took 13.16 to 13.41 s, 9.2 s of each in the snapshot, which is the read from
the server; 0.2 to 0.3 GB reached the card during a load, and 1.5 s after the
copy `filefrag` found 1.1 to 1.2 GB of it still unallocated where it had found
none. A second session, while other jobs built and wrote on that Jetson, gave
45.7 to 56.5 s and 13.3 to 21.5 s.

### What a load still depends on

The page cache, first. Between the copy and the verification a load counts on
the kernel keeping the published files, 1.32 GB for this generation; when
they are gone the verification reads them from the server a second time. The
load can bring that on itself. The published files and the copy are 2.6 GB of
new pages, and when the host has to reclaim to make room for them, pages that
were read once and never mapped, as the published files just were, are among
the first it gives up. It is not a shortage: 34 GB and more were available in
both slow loads after a solve above. In the 7.17 s one the kernel reclaimed
1.5 million pages (6.2 GB) while the copy was being made and 0.8 million more
during the verification, which, by the client's counters, fetched 1.25 GB
from the server again and took 3.0 s instead of 0.6 s; the copy took 2.3 s
instead of 1.5 s. The hash of the copy took 0.64 s, close to its usual 0.57 s:
most of the copy has not been written at that point, and a page that has not
been written cannot be given up. In the 5.39 s one 1.7 million pages were
reclaimed, the copy took 2.8 s and the two hashes 0.70 and 0.85 s; that run
sampled no server counters, so nothing shows a second fetch in it. In both
loads the copy itself was slower than its usual 1.5 s, and what it waited for
was not traced: it is a third effect beside the two named here. A load
during which 0.9 million pages were reclaimed took 3.74 s, as long as loads
during which none were. With the probe confined to 2.5 GB and to 1.5 GB
(`systemd-run --user --scope -p MemoryMax=...`), eight loads took 4.4 to
6.1 s: the verification fetched the published files again (1.2 to 1.8 s
instead of 0.56 s), and under the tighter limit the hash read the copy back
from disk (1.1 to 1.2 s instead of 0.57 s). That was measured with the
truncate, which had put the copy on disk. Hashing the bytes while they are
copied would take the verification's second pass out of this dependence.

Loads of 6 to 19 s were recorded for this change before the truncate was
found, and all of them were put down to reclaim. They were both things. The
logs that were kept hold fourteen such probe loads on an unconfined host. Two
have the snapshot at 3.9 and 6.5 s with both hashes at 0.6 to 0.7 s, which is
`close()` waiting for the disk: pages that were lost would have slowed the
hashes. The Program-mode run that overlapped a job writing 270 MB/s to local
disk is of that kind too: its first and third loads took 10.1 and 8.1 s with
the snapshot at 7.9 and 6.0 s and the hashes at 0.55 to 0.6 s. The other
twelve, eleven of them recorded while other jobs made the host reclaim 57 to
147 thousand pages a second, have the verification at 1.6 to 3.3 s and the
hash of the copy at 0.9 to 4.7 s: lost pages, and with the copy written out
at `close()` the kernel could give up the copy as well.

The scratch disk, second, when it stops taking writes. An `O_DIRECT` writer
asking 500 MB/s of the scratch disk, a QLC drive, brought it down to 7 to
90 MB/s twice within a minute. The three loads without the truncate that ran
in those windows took 6.4, 8.2 and 11.3 s with `close()` at 0.00 s: the writes
into the copy and the reads of it were slow, and which call waited was not
traced. The four loads with the truncate in that minute ran while the drive
kept up and took 3.8 to 5.2 s, so the minute compares nothing. The Jetson's
second session shows the same on its card: without the truncate a load took
13.3 s when 0.1 GB reached the card while it ran and 21.5 s when 0.8 GB did.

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

A new game did the work of the second row once: 2.50, 2.95, 3.83 and 2.76 s
for the roles and 0.47, 0.14, 0.52 and 0.48 s to synchronize, at loads of 7.4,
5.9, 6.7 and 6.0. Its parts overlap since; "startup", below, has what it
takes now. A second start of the third of those games kept them in 18 ms. Its
resolved pipeline configuration is the first start's.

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
name; a new reader that filters on text has to do the same. A reader that
compares two runs has to leave `ms=` out: `scripts/configurator_guard.py`
keeps each record's scope, step and detail, in order, and no detail holds a
time. The order is the same in two runs only for steps that run one after the
other: steps that run side by side print their records as each ends. A start
that infers the roles of two cameras prints `roles-model`, `roles-decode`,
`sync-audio` and `source-format-ahead` so
(["startup"](#startup-the-first-start-of-a-new-game)), and the guard's
reference fixture, which keeps its saved roles, prints none of them. Timed
today: each
calibration frame downloaded (`frame-download`), each still encoded
(`frame-encode`) or produced by a writer (`frame-write`), each frame's
metadata read from its chapter (`frame-exif-native`, which says why when it
leaves the chapter to ExifTool), each chapter ExifTool reads
(`frame-exif-read`), each still tagged (`frame-exif-write`),
each pair decoded from files (`feature-load`) and matched (`feature-match`),
every Hugin tool (`tool`), the in-process render (`render-native`) and its
parts (`render-transform`, `render-decode`, `render-maps`, `render-guard`,
`render-seam`, `render-blend`, `render-encode`, `render-write`), staged-map
validation (`canvas-validate`), publication (`publish-prepare`,
`publish-commit`), the parts of a stitcher load
(`stitcher/load-source-check`, `load-snapshot`, `load-snapshot-check`,
`load-identity`, `load-masks`, `load-verify`, `load-gpu`) and what
calibration does with a dialog's answer before it goes on (`prompt-apply`,
with `leveling` or `crop` as its detail). Before any of that, under
`scope=startup` and in the table below with the other records of the start:
each camera's audio read for synchronization (`sync-audio`), the correlation
of the two (`sync-correlate`) and the track formats a start that infers reads
ahead (`source-format-ahead`). The parts of a render overlap, so
their sum is more than `render-native`. On the reference path the two `nona`
processes, one a camera, are one `tool` record for the pair. Records from
worker threads overlap: an ExifTool read ends long after the steps it ran
beside. The first four parts of a load tile the call that `load-validate`
used to time as one; a game on a filesystem with trusted metadata prints the
first two of them. The detail of `load-snapshot` says where the snapshot is:
`copy on local scratch`, `pinned files`, `rendered images` for a load that
was handed the renderer's images and made none, or `copy in the game: `
followed by why scratch was not used: what is wrong with each candidate
directory in the order they were tried, or that the copy on scratch failed,
or that the diagnostic switch kept it in the game. Nothing else in a log says
either. A
load whose copy does not have the fingerprint its identity records prints the
three records after `load-source-check` twice, the second `load-snapshot`
with `second copy on local scratch` or `second copy in the game`
(docs/game-storage.md). A load that finds nothing configured prints
`load-source-check` alone: every from-scratch log has one such record before
the solve.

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
view colours a line that says "failed" as an error, so no dialog record says
it. A dialog opened outside a run, from **Level rink…** or **Adjust crop…**,
logs the same records.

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
| `startup/optics`, `artifacts`, `roles`, `sync`, `source-format`, `bit-depth` | Inside `stitching`. `roles` says where Left and Right came from: `inferred` by the rink model, `named` by recordings that name their side, `explicit` for the operator's lists, or `reused` for saved ones the start keeps; a start that settles neither side leaves the initial `reused`. `sync` says `reused`, or the configured `stitching.sync_method` when the cameras are synchronized again: `audio`, `imu` or `auto`. `auto` tries the gyroscopes and falls back to audio, and the record does not say which of the two ran. `source-format` has no detail. `bit-depth` says `header`, `probed N` for the chapters the discoverer was asked about, or `forced`. See "The start of the process". |
| `startup/roles-model`, `roles-decode`, `roles-infer` | When the rink model decides the roles: the session, each camera's frame, read while the session is created, and each camera's inference. Each frame is read on a thread of its own, or the two one after the other on one thread in a build against an OpenCV before 4.7. The session and the frames overlap, so the records add up to more than `roles`. |
| `startup/sync-audio`, `sync-correlate`, `source-format-ahead` | When the cameras are synchronized by audio: one camera's audio read (`sync-audio`, with the first chapter of the window it reads as detail) and the correlation of the two (`sync-correlate`, inside `sync`). A start that infers the roles of two cameras reads every chapter's track format on a thread of its own meanwhile (`source-format-ahead`) and, where `stitching.sync_method` is `audio` and the offsets are due, each camera's audio on a thread of its own too, so those records overlap `roles`. Any other start reads the audio inside `sync` and prints no `source-format-ahead`. See ["startup"](#startup-the-first-start-of-a-new-game). |
| `startup/teardown` | From the end of one pass's main loop to the next pass's configuration, where a run builds more than one pipeline: the graceful stop, the destruction of the graph and the reload of the configuration. The last pass of a run prints none. |
| `calibration/invalidate` | The cleanup of a stale calibration, detail `all` or `control-points`. The desktop writes the same record into its own log for a cleanup it runs itself, with `manual` for Clean Stitching and the number of files removed, also by a cleanup that then failed. |
| `calibration/retained-frames` | The check of retained stills when the stitcher starts. |
| `calibration/completion` | The check of the stitcher's completion message against the published generation. |
| `calibration/restart` | From that message to playback restarted, detail `kept` where the graph continues and `rebuild` where it is replaced. A rebuild also prints `restart-pause`, `restart-destroy`, `restart-create` and `restart-preroll`; `restart-create` holds the second stitcher load. |

A Program run of a new game builds three pipelines and prints `startup/teardown`
twice. One such run of the CLI at `7169a0159`, with the game on NFS and the
host quiet, in seconds:

| Between | `teardown` | `stitching` | `pipeline` | `video` | `first-batch` |
| --- | ---: | ---: | ---: | ---: | ---: |
| Alignment and the mask pass | 0.18 | 0.28 | 0.14 | 0.63 | 0.11 |
| The mask pass and playback | 0.17 | 0.94 | 0.08 | 0.70 | 0.04 |

A teardown no longer holds a fixed second ([Teardown](#teardown)).
`stitching` is the configuration again: 0.19 and 0.80 s of it are the check
of the saved artifacts (`artifacts`), and the bit depth of the fourteen
chapters (`bit-depth`) comes from their track headers and reads 0.00 s.
`video` holds the stitcher's load, which reads the compact files there.

`scripts/calibration_timeline.py LOG` prints the phases of a run and the sum
of each step; `--steps` lists every record in time order and `--run N` reads
the Nth run of a log that holds several. Under a dialog's row it prints what
was timed inside that row, the dialog's records and `prompt-apply`; the rest
of the row is the operator's. It reads a desktop run log, the desktop's
diagnostics `events.log`, or a capture of the CLI's stdout whose lines begin
with epoch seconds and a fraction. hstream-cli's own diagnostics `events.log`
is not enough: it holds only what passes GLib's print handler, which leaves
out most stage records, the dialog records and every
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
own start. For a solve from memory that phase now holds the pair's two
stand-ins only: the stills are written beside the phases that follow.

The desktop's Stitching calibration dialog prints a time at the right of a
stage row once that stage has completed or failed, in the same form as the
experiment workflow graph. It is how long that stage was the active one as the
window saw its `HSTREAM_CALIBRATION` lines arrive: from its `started` line to
its `complete` or `failed` line, to the `started` line of whatever replaced it,
or to the end of the calibration. The stage a calibration begins with is active
from the moment the dialog
opens. When Play opens the dialog, that is before the runner has printed
anything, so that stage's time includes starting the pipeline. It is a reading
for the operator and not a measurement to quote.
A leveling, crop or mask dialog answered during a stage is inside that stage's
time. A step without a row, such as `projection`, ends the row before it and is
counted in none, so the rows can add up to less than the run. A stage a resumed
calibration reuses, one that is only marked complete when the whole calibration
ends, and a skipped one have no time. A stage that becomes active again adds to
its total; the runner prints a stage's `started` line again when it has a new
message, as it does when a stage falls back to the CPU, and only the first
begins its time. A calibration that begins after the last one ended starts with
no times. The browser's dialog shows what its
supervisor measures instead: from a stage's `started` line to that stage's own
`complete` or `failed` line, or to the end of the calibration, as fine as the
supervisor's passes over the log. It has no dialog-opening moment, so the
pipeline's start-up is in none of its rows: the stitcher prints `input` started
and complete together once both cameras have delivered frames, and the
browser's `input` row reads `0.0 s` where the desktop's reads that wait. The
desktop dialog closes a quarter of a
second after a calibration succeeds, so the times are for watching a run, and
the records and the tool above remain the reference.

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

That run renders its maps, seam and panorama in process. With
`--options=stitching.canvas_renderer=hugin` added, the same command renders
them with `nona` and `enblend`, as timeline 3 did. The render alone, without a
pipeline, is `bazel-bin/src/libs/stitching/panorama-render DIRECTORY` on a
directory that holds `autooptimiser_out.pto`, `left.png` and `right.png`: copy
those three out of a game's `_hockeymon` first, because the tool writes into
the directory it is given and refuses one that holds a published calibration.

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
dialogs. What each step has to become, and what it takes at `7169a0159`,
which is master `85b5af7d0` with the changes described above and those of the
three sections that follow this one:

| Step | Today | Budget |
| --- | ---: | ---: |
| `hstream-cli --clean` helper process | removed; Play's cleanup in process takes 0.03 to 0.05 s | 0, removed |
| Process start to the captured frames | 2.8 s on NFS and on local disk | 2.0 s |
| Stills: download, encode what is kept, tag | 0.5 s before the Hugin tools and 0.41 and 0.22 s after the render on NFS; 0.4 s and 0.05 and 0.08 s on local disk | 1.5 s |
| Match features | 0.7 s on NFS and on local disk | 1.0 s |
| Hugin project, optimizer, projection | 0.1 and 0.2 s on NFS; 0.1 s on local disk | 0.5 s |
| Leveling dialog's own work | 5.0 s | 0.5 s |
| Crop dialog's own work | 0.4 s | 0.5 s |
| Maps, seam, panorama | 1.65 and 1.72 s on NFS; 1.10 and 1.06 s on local disk | 1.5 s |
| Validate, hash, publish | 0.19 s on NFS; 0.28 s on local disk | 0.3 s |
| Load the stitcher | 0.20 and 0.21 s on NFS; 0.16 and 0.18 s on local disk | 0.5 s |
| Tear down and rebuild after the solve | none in these runs of Stitching Calibration mode, which keep their graph; 2.0 s in Program mode on NFS | 0, no rebuild |
| Program mode: the timed mask pass | 4.8 s on NFS | 3.0 s |

The budgets add up to 8.3 s in Stitching Calibration mode and 11.3 s in
Program mode, not to 5 s. The table says where each step has to go. It does
not claim that 5 s is reached. The six rows of the solve (stills, features,
Hugin, maps, publication, stitcher load) are 5.3 s of it.

The budgets of the other six rows are provisional. The start of the process
and the restart after the solve have their own records now, and so have the
two dialogs and the mask pass, for its capture and its mask and for the
teardown, the configuration and the graph in front of them.

Today's column is not one run. The start of the process and the solve's rows
are two runs of timeline 3's command with the game on NFS and two with it on
local disk, on 2026-12-13 while the host was quiet (one-minute load 1.5 to
4.3, the runs' own). They took 6.8 and 6.7 s of machine time on NFS and 5.8 s
twice on local disk, where timeline 3's run took 117.8 s. A cell with one
figure for a filesystem had it in both runs. "Process start to the captured
frames" and "Hugin project, optimizer, projection" are the tool's phases
"start to captured or retained frames" and "Hugin project and optimizer".
"Stills" before the Hugin tools is the eight downloads, 0.3 s, and the phase
"write and tag the solve's stills", which holds the pair's stand-ins: 0.2 s
on NFS and 0.1 s on local disk. The stills are encoded and tagged beside the
tools and the render. After the render the solve waits for them
(`frame-await`, 0.19 and 0.00 s on NFS and 0.03 and 0.06 s on local disk) and
asks `pto_gen` again with them (0.22 s on NFS, 0.02 s on local disk). "Match
features" is the longest of the four `feature-match` records, which run side
by side. "Maps, seam, panorama" is `render-native`, and "Validate, hash,
publish" is `canvas-validate`, `publish-prepare` and `publish-commit`
together. On local disk the render is under its budget. On NFS, where its
741 MB go over the wire, it is 0.15 and 0.22 s over. "Load the stitcher" is
the load's records together, `load-source-check` to `load-gpu`. That load
takes the renderer's images: `load-snapshot` and `load-masks` say
`rendered images`. The start is a new game's: it infers the camera roles and
synchronizes. In the later Clean and Play under timeline 2's table, whose
roles and offsets were kept and whose stills were retained, the process
reached its frames in 2.0 s.

Those four runs keep their graph after the solve: `calibration/restart` says
`kept`, as it does with unrestricted playback where the solve's frames and
playback both start at zero. Timeline 2's run, at 00:04:30, rebuilt its graph
in 3.3 s, with the second a teardown used to wait ([Teardown](#teardown)).
What follows the load in the four runs is the check of the completion
message: 0.03 s on NFS, where it hashes the generation again, and 0.00 s on
local disk.

The two Program rows are one Program run of a new game on NFS that evening,
14.0 s of machine time up to "Playback restarted". The mask pass is its 1.3 s
from the teardown of the alignment graph to the mask frame (`teardown` 0.18 s,
`stitching` 0.28 s, `pipeline` 0.14 s, `video` 0.63 s, `first-batch` 0.11 s)
and the 3.5 s from that frame to the published mask
([The mask pass](#the-mask-pass)). The rebuild is the tool's "tear down and
rebuild for playback" after the mask.

The trees below this one ran in turns with it. `08bb1f21a`, which is master
with the changes described above, took 15.0 and 15.3 s on NFS, 9.8 and 9.7 s
on local disk and 30.2 s in Program mode. With the start-up overlap
(`066d9a5f9`) it took 13.5 and 14.1 s and 8.7 s twice, and with the stills
hand-off as well (`55586daa2`) 12.9 and 14.0 s and 7.4 s twice.

The two dialog rows are the later run under timeline 2's table; the runs
above open no dialog.

The helper's row holds what replaced it. The helper at Play took 1.0 s in
timeline 2 and 3.2 s in timeline 1. Play's own cleanup in the desktop's
process took 0.03 to 0.05 s in ten runs of timeline 2's flow, where the Clean
before it had left nothing to delete. The Clean click's cleanup, 0.13 to
0.57 s in those runs, comes before Play and is outside the interval.

## startup: the first start of a new game

A game with nothing saved does three things at its first start that do not
need each other: it creates the rink model's session, reads one frame of each
camera to infer which is Left, and reads both cameras' audio to synchronize
them. After that it reads every chapter's track format. These ran in turn.
Now, in a game of two cameras, each camera's frame, each camera's audio and
the track formats are read on five threads while the session is created; the
start then infers the two frames, saves the roles and correlates the audio it
already holds. A build against an OpenCV before 4.7 reads the two frames on
one thread, one after the other ("An OpenCV before 4.7", below).
[camera-source-starts.md](camera-source-starts.md#a-start-that-infers-and-synchronizes)
has the rules: what is reported and saved is what doing them in turn gave.

This section is the change against the tree it was made on, and its runs were
taken while other jobs loaded the host. With the change on `08bb1f21a`, as
`066d9a5f9`, and the two run in turns on a quiet host (the command, the host
and the evening of the runs under [Target](#target)), a complete calibration
took 13.5 and 14.1 s with the game on NFS and 8.7 s twice with it on local
disk, where `08bb1f21a` took 15.0 and 15.3 s and 9.8 and 9.7 s. The process
reached its captured frames in 2.9 and 2.8 s on NFS and in 2.8 s on local
disk, against 4.1 s and 3.9 and 3.8 s, and `startup/stitching` took 1.74 to
1.78 s against 2.79 to 3.14 s.

"Before" is `calib-integration` at `2d442b404`, the changes above merged.
"After" adds this one. The figures are from 2026-12-13 on `mini`: first starts
of fresh private copies of caha-golden-bears on the NFS home, from the command
line, each stopped at its first batch, four before and four after in turns
under one hold of the GPU lock. The one-minute load was 11.6, 11.1, 8.6 and
7.2 when the runs before began and 12.6, 10.5, 8.3 and 6.9 for the runs
after. Seconds, in the order of the runs:

| Record | Before | After |
| --- | ---: | ---: |
| `startup/stitching` | 3.79, 3.61, 3.71, 3.79 | 2.17, 2.04, 1.96, 1.99 |
| `roles` | 2.82, 2.81, 2.86, 2.97 | 1.78, 1.75, 1.66, 1.70 |
| `roles-model` | 1.08, 1.12, 1.10, 1.22 | 1.18, 1.20, 1.12, 1.13 |
| `roles-decode`, each camera | 0.50 to 0.59 | 0.33 to 0.35 |
| `roles-infer`, first camera | 0.43, 0.38, 0.38, 0.43 | 0.42, 0.37, 0.37, 0.39 |
| `roles-infer`, second camera | 0.10 to 0.11 | 0.10 to 0.11 |
| `sync` | 0.58, 0.43, 0.49, 0.47 | 0.13, 0.12, 0.12, 0.12 |
| `sync-audio`, each camera | inside `sync` | 0.17 to 0.21 |
| `sync-correlate` | inside `sync` | 0.10 |
| `source-format` | 0.15, 0.10, 0.13, 0.11 | 0.0001 |
| `source-format-ahead` | | 0.13, 0.12, 0.13, 0.12 |
| Process start to the first batch | 4.85, 4.60, 4.69, 4.80 | 3.30, 3.02, 3.00, 3.00 |

The stage went from 3.75 to 2.02 s at the median and the first batch from
4.75 to 3.01 s. Complete calibrations in the same hold took 16.9 s before and
15.1 s twice after, with 4.8 s against 3.4 and 3.2 s to the captured frames.
A copy of the game with its cameras in `cam1` and `cam2` took 3.61 s for the
stage before and 1.98 s after, and reached its first batch in 4.62 and 2.93 s.

The overlap came in three commits, and three runs of each took turns with
three of the base in a later hold, at loads of 5.0 to 6.6. One of the base's
runs was disturbed: its session took 2.28 s.

| Build | `startup/stitching` | Process start to the first batch |
| --- | ---: | ---: |
| Before | 3.41, 3.40, 5.22 | 4.50, 4.41, 6.59 |
| The frames read beside the session, with one decoder thread | 2.56, 2.38, 2.62 | 3.71, 3.41, 3.72 |
| And the audio read ahead of the roles | 2.36, 2.10, 2.13 | 3.53, 3.11, 3.16 |
| And the track formats read ahead of their pass | 2.05, 1.93, 2.01 | 3.15, 2.89, 3.01 |

The records no longer add up to their stage. `roles-model`, both
`roles-decode`, both `sync-audio` and `source-format-ahead` begin together
and overlap; `roles` is the session, then the two inferences and the save,
and `sync` is what is left of synchronization once the roles are known: the
windows, the correlation and the save. `source-format` is the pass that
finds every chapter remembered. The third run after, as
`scripts/calibration_timeline.py --steps` lists it:

```
      at      took  step
    0.78      1.96  startup/stitching
    0.85      0.06  startup/optics
    0.93      0.02  startup/artifacts
    0.94      1.66  startup/roles inferred
    0.95      0.13  startup/source-format-ahead
    0.96      1.12  startup/roles-model
    0.96      0.20  startup/sync-audio GX010106.MP4
    0.96      0.21  startup/sync-audio GX010107.MP4
    0.96      0.35  startup/roles-decode 107
    0.96      0.34  startup/roles-decode 106
    2.08      0.37  startup/roles-infer 106
    2.45      0.10  startup/roles-infer 107
    2.61      0.12  startup/sync audio
    2.61      0.10  startup/sync-correlate
    2.73      0.00  startup/source-format
    2.73      0.00  startup/bit-depth header
```

Each of the six records that overlap is printed when its step ends, so their
order is not the same from one start to the next. The four quiet-host runs of
`08bb1f21a` above print their `startup` records in one order, and each of the
four runs of the change in an order of its own: the two on NFS differ in which
camera's `roles-decode` comes first, and the two on local disk in which
camera's `sync-audio` does. A comparison of two starts' records in order,
which `scripts/configurator_guard.py` makes, holds only for starts that keep
their roles.

New records, all under `scope=startup`:

| Record | What it times |
| --- | --- |
| `sync-audio` | One camera's audio read for synchronization, with the first chapter of the window it reads as detail. Two for a start that reads ahead, on threads of their own, and one more inside `sync` for a camera whose read begun ahead is not the window and length synchronization reads; two inside `sync` otherwise. |
| `sync-correlate` | The correlation of the two cameras' audio, inside `sync`. |
| `source-format-ahead` | Every chapter's track format read on a thread of its own while the roles are inferred. Only a start that infers the roles of two cameras prints it. |

**What each part costs beside the others.** A camera without a source start
is read from its file's first frame with one decoder thread; a camera with one
is further down. With OpenCV's default, a thread for each of this host's
sixteen processors and each on a frame of its own, the decoder works through
sixteen frames to return the first, and two such decoders beside the session
took the processors the session was using. Four runs of each build took turns
with the runs above:

| Build | `roles-model` | `roles-decode` | `roles-infer` | Stage |
| --- | ---: | ---: | ---: | ---: |
| Before, in turn | 1.08 to 1.22 | 0.50 to 0.59 | 0.38 to 0.43, 0.10 to 0.11 | 3.61 to 3.79 |
| Frames beside the session, default decoder threads, session on a thread of its own | 1.58 to 1.88 | 0.88 to 1.15 | 0.51 to 0.57, 0.12 | 2.71 to 2.99 |
| The same with one decoder thread | 1.12 to 1.37 | 0.33 to 0.40 | 0.50 to 0.56, 0.12 | 2.21 to 2.54 |
| After: one decoder thread, session on the calling thread | 1.12 to 1.20 | 0.33 to 0.35 | 0.37 to 0.42, 0.10 to 0.11 | 1.96 to 2.17 |

One thread reads the file's first frame in 0.34 s where sixteen take 0.57 s
alone and 0.9 to 1.1 s beside the session; a probe linked to the libraries the
application links, `libopencv_videoio.so.410` and `libavcodec.so.62`, took
0.40 s against 0.65 s for the open, the read and the decoder's release, and
read the same bytes with one, two, four, eight and sixteen threads. A
session created on one thread and used on another paid 0.13 s more for its
first inference and 0.01 s for the second, so the session stays on the thread
that infers. The audio reads take 0.17 to 0.21 s each beside the rest,
against 0.14 to 0.19 s alone in a probe build of the base at a load of 2, and
the format reads 0.12 to 0.13 s against 0.10 to 0.15 s for the pass. The
session is 0.04 s slower at the median than alone. Nothing new uses the GPU:
the two inferences still run one after the other, and the GPU memory sampled
every 250 ms peaked at 3.6 to 3.8 GB during `roles` after and 3.8 to 5.0 GB
before, the desktop's 0.5 GB included.

**What is saved.** The game's saved configuration after the first start has
one SHA-256, `97f229e5…`, in all sixteen runs of the four builds, in the
twelve runs of the three commits and after the three complete calibrations;
the `camN` copy's has another, `e8a6bfe1…`, in two runs before and one after.
It holds no time and no generated id at that point. The complete calibrations
before and after have the same hashes for the Hugin project, the optimizer's
output, the coordinate maps, both stills and the canvas provenance.

**Interrupts.** SIGINT or SIGTERM sent when a `roles-decode`, `sync-audio`,
`roles-infer` or `roles` record appeared ended the process within 0.17 to
0.26 s in six runs after, with nothing of it left running. Three runs before,
interrupted at `roles-model`, `roles-decode` and `roles`, ended within 0.24 to
0.28 s. The configuration they left has the same hash before and after:
`9deeec59…` without roles when the signal came before they were saved, and
`860cc0cf…` with the roles and without offsets when it came after the `roles`
record. A start that follows is refused as it was before, because the game
stays owned by the ended process.

**Not taken.** The first inference takes 0.38 s and the second 0.10 s; in a
probe build the model's run was 0.33 s against 0.05 s. The frames are read in
0.35 s and the session takes 1.1 s to create, so by the time anything can be
inferred no read is left for a warm-up to overlap, and a warm-up run would
add a run of its own. The correlation's 0.10 s remains after the roles: it
needs to know which camera is Left, and doing it for both assignments ahead
would be work thrown away. Its three transforms have 1,439,999 points, two
fifteen-second windows at 48 kHz less one, which is 11 x 109 x 1201; one more
zero makes it 1,440,000 and the same three transforms take 20 ms instead of
106 ms in a probe outside the application, with the same peak. That changes
what synchronization computes in its last bits, so it is left as it is. The
first 0.2 s of the stage, before the roles are looked at, could hold the
start of the session, but only by guessing that the roles will be inferred.
With `sync_method` `imu` or `auto` no audio is read ahead.

**A camera with a source start.** A camera's source start
([camera-source-starts.md](camera-source-starts.md)) makes its orientation
frame another than the file's first. OpenCV reaches it by decoding forward
from a keyframe before it. These recordings have a keyframe every 60 frames,
a second apart, so that is dozens of 8K frames, and how many depends on where
the start falls between two keyframes. One decoder thread is then the slowest
way to the frame: 5.5 s for a start of 5 s, where the default's sixteen
threads took 1.6 to 1.9 s. With one thread for every read, as this change
first had it, a new game with a start on a camera could start more slowly
than before the change. A read that seeks uses several: four in the runs
that follow, and six since, for which "Six threads, an older OpenCV and the
Jetson" below has the figures.

First starts of fresh private copies whose configuration holds nothing but
`stitching.input_start_times`, each stopped at its first batch, the builds in
turns under one hold of the GPU lock for each set of starts. "One thread" is
this change before the thread count followed the start, and "Four threads" is
the change as it then was. The loads were 3.7 to
5.9 for 5 s on both cameras, 3.6 to 6.7 for 5 s on one, 6.0 to 8.4 for 270 s
and 3.8 to 5.3 for 12.3 s. Seconds:

| Source starts | Build | `roles-decode` | `roles-model` | `startup/stitching` | Process start to the first batch |
| --- | --- | ---: | ---: | ---: | ---: |
| 5 s, both cameras | Before | 1.63 to 1.69, in turn | 0.97 to 1.02 | 5.51, 5.56, 5.45 | 6.85, 6.89, 6.78 |
| | One thread | 5.52 to 5.55 | 1.15 to 1.16 | 6.34, 6.33, 6.33 | 7.72, 7.66, 7.72 |
| | Four threads | 2.30 to 2.65 | 1.61 to 1.84 | 3.75, 3.28, 3.12 | 5.16, 4.62, 4.47 |
| 5 s, one camera | Before | 1.65 to 1.73 and 0.51 to 0.53, in turn | 1.00 to 1.09 | 4.38, 4.57, 4.55 | 5.70, 5.87, 5.92 |
| | One thread | 5.44, 5.46 and 0.33 | 1.05, 1.14 | 6.22, 6.25 | 7.54, 7.57 |
| | Four threads | 1.98 to 2.07 and 0.33 to 0.35 | 1.34 to 1.41 | 2.88, 2.78, 2.86 | 4.27, 4.07, 4.21 |
| 270 s, both cameras | Before | 1.39 to 1.47, in turn | 1.01 | 5.23, 5.03 | 6.55, 6.30 |
| | One thread | 4.05 to 4.12 | 1.16, 1.17 | 4.90, 4.85 | 6.10, 6.07 |
| | Four threads | 1.82 to 1.88 | 1.67, 1.80 | 2.68, 2.70 | 3.98, 3.94 |
| 12.3 s, both cameras | Before | 1.05 to 1.08, in turn | 1.00, 1.02 | 4.37, 4.36 | 5.48, 5.44 |
| | One thread | 1.87 to 1.91 | 1.14 | 2.68, 2.67 | 3.77, 3.76 |
| | Four threads | 1.04 to 1.14 | 1.42, 1.43 | 2.22, 2.21 | 3.39, 3.33 |

The runs for one camera are from two holds: an earlier one gave 4.46 and
4.44 s before and 2.74 s with four threads, and a disturbed 4.69 s with them,
in which the session took 2.90 s and each audio read 0.7 s. Beside two
four-thread decoders the session takes 1.4 to 1.8 s instead of 1.0 to 1.1 s.
The frames take longer than that to read in all but the 12.3 s runs, where
the slower session is what the roles wait for.

Four threads were what measured best on this host beside the session and the
other camera's read, in two runs of each count, 5 s on both cameras, from one
probe build that took the count from its environment, in turns with the build
before, at loads of 3.7 to 9.3. The memory is the peak of the process's
resident set as the harness sampled it every 50 ms.

| Decoder threads of a read that seeks | `roles-decode` | `roles-model` | `startup/stitching` | First batch | Memory |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 | 5.72 to 5.92 | 1.22, 1.31 | 6.64, 6.76 | 8.05, 8.21 | 3.9 GB |
| 2 | 3.35 to 3.47 | 1.38, 1.40 | 4.23, 4.31 | 5.60, 5.74 | 3.9 GB |
| 4 | 2.40 to 2.66 | 1.60, 1.81 | 3.24, 3.40 | 4.57, 4.81 | 4.2 GB |
| 8 | 2.51 to 2.65 | 2.61, 2.61 | 3.45, 3.41 | 4.82, 4.80 | 5.3 GB |
| OpenCV's default, 16 here | 3.24 to 3.36 | 3.16, 2.96 | 4.17, 4.19 | 5.62, 5.59 | 8.1 GB |
| Before: the default, in turn | 1.65 to 1.89 | 1.10, 1.12 | 5.87, 6.14 | 7.36, 7.58 | 5.6 GB |

On this host more threads than four return the pair's frames no sooner, take
the processors the session is created on, and hold a frame for each thread.

The probe that is linked to the application's libraries read both cameras'
frames at once, and one camera's alone: the open, the seek, the frame and the
decoder's release. Seconds, at loads of 1.8 to 4.2:

| Start | One thread | Four threads | The default, 16 |
| --- | ---: | ---: | ---: |
| None, both cameras at once | 0.42 | 0.46 | 0.85 |
| None, one camera | 0.41 | 0.41 | 0.62 |
| 5 s, both at once | 5.57 | 2.26 | 3.01 |
| 5 s, one camera | 5.42 | 1.98 | 1.77 |
| 12.3 s, both at once | 1.97 | 1.14 | 1.82 |
| 12.3 s, one camera | 1.90 | 0.97 | 1.20 |
| 270 s, both at once | 4.18 | 1.96 | 2.62 |
| 270 s, one camera | 4.11 | 1.57 | 1.56 |

Both at once with a start peaked at 1.2 GB with one thread, 2.0 GB with four
and 6.1 GB with the default. Each camera's frame had the same bytes with all
three counts at every one of the four starts, and with two and eight threads
at none and at 5 s in an earlier run of the probe.

For each set of starts the saved configuration has one SHA-256 in every build:
`6c45336f…` for 5 s on both cameras in 21 first starts, `b65ca8c2…` for 5 s on
one in 12, `c5380436…` for 270 s in six and `0ae9980f…` for 12.3 s in six. A
game without starts still has `97f229e5…`: three runs before and three after,
in turns at loads of 6.4 to 8.8, took 3.26, 3.30 and 3.18 s for the stage
against 1.83, 2.06 and 1.86 s, and 4.27, 4.22 and 4.13 s to the first batch
against 2.76, 3.14 and 2.75 s. The `camN` copy still has `e8a6bfe1…`, with
3.17 s before and 1.80 s after. Complete calibrations with 5 s on both cameras
took 18.6 s before and 15.4 and 16.7 s after, at loads of 2.8 to 4.0, with
6.8 s against 4.5 and 5.7 s to the captured frames, and published the same
bytes in fourteen files: the Hugin project, the optimizer's output, both
stills, the six map files, the seam, the panorama, the canvas provenance and
the saved configuration. Without starts a complete calibration took 13.6 s
after.

SIGINT at the first `sync-audio` record and SIGTERM at `roles-model`, with 5 s
on both cameras and both four-thread decoders still running, ended the process
0.14 and 0.20 s after the signal. Nothing of it was left running, and the
saved configuration held no roles: `20b93969…`, the file a start of the same
game leaves in either build when its session cannot be created. With
six-thread decoders the same two signals ended it 0.16 and 0.21 s after, with
the same file left.

**More than two recordings.** Each recording number in a game's root and each
`camN` directory is a camera, and only two can be given sides: with more, the
inferences end at the third camera at the latest. Frames, audio and track
formats are read ahead only for a pair. Any other number is read as it was
before the overlap, a frame at each camera's turn and nothing else. First
starts of a private folder of fourteen recordings, one 8K chapter in each of
`cam1` to `cam14`, at loads of 4.1 to 5.5:

| Build | Frames read | `roles` | Memory |
| --- | --- | ---: | ---: |
| Before | 3, in turn, 0.45 to 0.53 s each | 3.19 s | 5.1 GB |
| Every camera read ahead | 14, at once, 0.48 to 0.61 s each, and all the track formats | 2.05 s | 4.7 GB |
| After | 3, in turn, 0.24 to 0.27 s each | 2.49 s | 2.4 GB |

All three end in `Multiple cameras classified as right` after the same three
inferences. Reading fourteen at once put the peak 2.3 GB above reading three
in turn with the same one-thread decoder, and every further recording in the
folder would add its own decoder and frame to it.

**A session that cannot be created.** Every return waits for the frames that
are being read, so a start whose session cannot be created says so later than
it did. With a file that is no model named in `HM_RINK_ONNX_MODEL` the start
failed 0.12 to 0.15 s into `roles` before, with or without starts. After, it
fails with the same error once the frames are read: 0.34 and 0.38 s into
`roles` without starts, and with 5 s on both cameras 2.21 s when a read that
seeks used four threads and 2.43 s with six. Neither build saves roles, and
both leave the same configuration: `9deeec59…` without starts, as an
interrupted start does, and `20b93969…` with them. Those are the build that
sets the thread count. A build that reads the pair in turn also begins the
second frame's read after the session has failed, and waits for it: with the
older OpenCV imitated one start without starts failed 1.27 s into `roles`,
beside 0.43 s as built, at loads of 8 to 10.

**Six threads, an older OpenCV and the Jetson.** A read that seeks used four
decoder threads when the figures above were taken, and four were chosen on
`mini` alone, whose sixteen processors are eight cores. Two things were wrong
with that. The thread count is a setting OpenCV has from 4.7, so the read did
not compile with the 4.6 of Ubuntu 24.04; and on the Jetson four threads are
the slowest of the counts measured. A read that seeks now uses six threads
where OpenCV has the setting. A build against an older OpenCV opens every file
as it did before the change, with a decoder thread for each processor, and
reads the two frames one after the other.

On `mini`, first starts of fresh private copies with one probe build that took
the count of a read that seeks from its environment, the counts in turns with
the build before under two holds of the GPU lock, two runs of each at loads of
4.4 to 7.3. `startup/stitching` in seconds:

| Source starts | Before | 4 threads | 6 | 8 |
| --- | ---: | ---: | ---: | ---: |
| 5 s, both cameras | 5.61, 5.51 | 3.11, 3.20 | 3.10, 3.13 | 3.26, 3.32 |
| 5 s, one camera | 4.27, 4.38 | 2.85, 2.81 | 2.58, 2.47 | 2.56, 2.53 |
| 270 s, both cameras | | 2.79, 2.85 | 2.76, 2.96 | 2.98, 3.10 |
| 12.3 s, both cameras | | 2.15, 2.16 | 2.51, 2.37 | 2.58, 2.59 |

With 5 s and with 270 s on both cameras six threads do as four do, and with
5 s on one camera they are 0.3 s sooner: that camera's frame took 2.04 and
2.06 s with four, 1.68 and 1.79 s with six and 1.73 and 1.74 s with eight. A
start of 12.3 s is seventeen frames past its keyframe. Its frames are read in
1.1 to 1.4 s whatever the count, and the roles then wait for the session,
which the decoders slow: 1.35 and 1.37 s beside two four-thread decoders, 1.59
and 1.70 s beside six-thread ones, 1.78 and 1.79 s beside eight-thread ones.
That start is 0.2 to 0.4 s slower with six threads than with four. Eight are
slower than six in three of the four sets. The process's resident memory
peaked at 4.0 to 4.4 GB with four threads, 4.1 to 4.8 GB with six and 4.2 to
5.6 GB with eight.

A second set of runs of four and of six threads in turns, three of each for
12.3 s and for 5 s on one camera and two for the others, at loads of 6.0 to
8.5, gave the same picture. The stage took 2.24 to 2.59 s with four threads
and 2.47 to 2.69 s with six for 12.3 s, 2.78 to 3.01 s and 2.60 to 2.72 s for
5 s on one camera, 3.30 and 3.59 s against 3.36 and 3.42 s for 5 s on both,
and 2.94 and 2.99 s against 2.94 and 3.09 s for 270 s.

On the Jetson, `stubby`, twelve Cortex-A78AE cores and JetPack's OpenCV 4.8.0,
the probe that reads a frame as the application does, built against the
platform's OpenCV: the open, the seek, the frame and the decoder's release,
nothing of it on the GPU. Three or four runs of each. "12" is OpenCV's
default there. Seconds:

| Start | Cameras | 4 threads | 6 | 8 | 12 |
| --- | --- | ---: | ---: | ---: | ---: |
| 5 s | One | 9.35 to 9.42 | 7.07 to 7.16 | 5.88 to 5.93 | 5.15 to 5.20 |
| 5 s | Both at once | 9.40 to 9.53 | 7.39 to 7.79 | 7.40 to 8.12 | 8.44 to 8.88 |
| 12.3 s | One | 3.90 to 3.97 | 3.18 to 3.29 | 3.13 to 3.14 | 3.01 to 3.07 |
| 12.3 s | Both at once | 3.98 to 4.06 | 3.40 to 3.56 | 3.50 to 3.90 | 4.53 to 4.77 |
| 270 s | One | 7.25 to 7.45 | 5.61 to 5.65 | 4.78 to 4.84 | 4.33 to 4.56 |
| 270 s | Both at once | 7.37 to 7.44 | 5.94 to 6.57 | 5.96 to 6.96 | 6.76 to 7.28 |

Without a start one thread read one camera's first frame in 1.15 and 1.16 s
and both at once in 1.17 to 1.20 s, where the default took 1.22 s and 1.48 to
1.61 s. Both at once with a start peaked at 2.0 GB with four threads, 2.5 to
2.6 GB with six, 3.1 to 3.3 GB with eight and 4.5 to 4.7 GB with the default.
Each camera's frame had one hash for every count at each of the starts. The
load the host reported went from 0.4 to 31 while the probe ran, most of it the
probe's own threads; another job was building there.

In the application on the Jetson, first starts of private copies with a probe
build that took the count from its environment, at loads of 5.0 to 9.0.
`roles` in seconds:

| Source starts | 4 threads | 6 | 8 |
| --- | ---: | ---: | ---: |
| 5 s, both cameras | 12.47, 12.34 | 11.12, 10.66 | 11.49, 11.13 |
| 5 s, one camera | 12.30, 12.30 | 9.96, 10.12 | 8.85, 8.81 |
| 270 s, both cameras | 10.29 | 9.55 | 9.85 |
| 12.3 s, both cameras | 7.39 | 7.60 | 7.78 |

The session takes 4.3 to 4.8 s there beside four-thread decoders, 4.3 to 5.3 s
beside six-thread ones and 4.6 to 6.5 s beside eight-thread ones, and the two
inferences 1.2 and 0.9 s. A frame 5 s into a recording took 9.3 to 9.5 s with
four threads; with six, 7.0 and 7.1 s for one camera and 7.7 to 8.2 s for
both. As on `mini`, the start that is a few frames past its keyframe waits for
the session and is 0.2 s slower with six threads; the others are 0.7 to 2.3 s
sooner. Eight threads do better than six only where one camera has a start.
Every one of these starts then failed at synchronization, with `Cannot decode
synchronization audio`: the FFmpeg the application links on that Jetson, the
libavcodec 62.11 of an FFmpeg 8.0.1 built with the Jetson's hardware decoders,
has no AAC decoder. The lookup that fails is code this change did not touch,
so a start before it fails there the same way; the build before was not run
there to show it, and nothing of it is fixed here.

"After" in what follows is the change as it is, with six threads. First
starts of fresh private copies on `mini`, before and after in turns under one
hold of the GPU lock, each stopped at its first batch. The loads were 4.4 to
6.2 without starts, 5.6 to 8.5 for 5 s on both cameras, 6.1 to 8.8 for 5 s on
one, 6.7 to 7.4 for 270 s and 7.0 to 7.6 for 12.3 s. Seconds:

| Source starts | Build | `roles-decode` | `roles-model` | `startup/stitching` | Process start to the first batch |
| --- | --- | ---: | ---: | ---: | ---: |
| None | Before | 0.50 to 0.60, in turn | 1.01 to 1.09 | 3.45, 3.29, 3.60 | 4.48, 4.30, 4.69 |
| | After | 0.35 to 0.40 | 1.05 to 1.17 | 1.96, 1.83, 1.99 | 3.01, 2.74, 2.99 |
| 5 s, both cameras | Before | 1.67 to 1.70, in turn | 1.01, 1.22 | 5.65, 5.85 | 6.95, 7.44 |
| | After | 2.32 to 2.40 | 2.24, 2.09 | 3.20, 3.16 | 4.50, 4.46 |
| 5 s, one camera | Before | 1.63 to 1.68 and 0.50 to 0.52, in turn | 0.98 to 1.03 | 4.43, 4.34, 4.36 | 5.81, 5.63, 5.68 |
| | After | 1.65 to 1.80 and 0.34 to 0.36 | 1.43 to 1.62 | 2.44, 2.61, 2.44 | 3.76, 3.93, 3.74 |
| 270 s, both cameras | Before | 1.40 to 1.43, in turn | 0.98, 1.00 | 5.05, 5.11 | 6.24, 6.30 |
| | After | 1.87 to 1.91 | 2.00, 2.01 | 2.77, 2.79 | 4.01, 3.97 |
| 12.3 s, both cameras | Before | 1.05 to 1.07, in turn | 1.01, 1.00 | 4.37, 4.32 | 5.43, 5.36 |
| | After | 1.12 to 1.25 | 1.61, 1.55 | 2.38, 2.33 | 3.47, 3.45 |

A third pair with 5 s on both cameras was disturbed: the load rose from 6.4 to
8.5 during it, the frames took 2.25 and 2.28 s before and 3.14 and 3.19 s
after, and the stage 7.24 s and 4.18 s.

The saved configuration has the hash it had, in every build of this round
too: `97f229e5…` without starts in fifteen first starts, `6c45336f…` for 5 s
on both cameras in twenty, `b65ca8c2…` for 5 s on one in twenty, `c5380436…`
for 270 s in fourteen and `0ae9980f…` for 12.3 s in sixteen. The `camN` copy
has `e8a6bfe1…`, with 3.71 s before and 1.99 s after for the stage and 4.71
and 3.04 s to the first batch. Complete calibrations took 20.3 s before
and 17.8 s after with 5 s on both cameras, 8.6 and 5.3 s of that to the
captured frames, and 17.3 and 14.8 s without starts, with 5.2 and 3.8 s, at
loads of 9.2 to 13.6. Each pair published the same bytes in the fourteen
files.

**An OpenCV before 4.7** cannot be told the count, and gives every decoder a
thread for each processor. From 4.7 OpenCV's own default is sixteen at most,
and this code sets the count anyway; 4.6 has no cap. On `ripper`, 32
processors with Ubuntu 24.04.5 and its OpenCV 4.6.0, a probe that opens a
chapter the plain way ran 32 decoder threads, and 64 while it read both
cameras at once. Each decoder thread holds a frame, so two such decoders at
once hold twice what one after the other did before the overlap. A build
against an older OpenCV therefore reads the pair's two frames one after the
other, in camera order, on one thread, still while the session is created.
Audio and track formats are read as in any other build.

The change first read the pair at once in such a build too. A probe build
that opened every file the plain way, which on `mini` is with sixteen decoder
threads, then took 2.17, 2.17 and 2.18 s for the stage without starts and
3.88 and 4.14 s with 5 s on both cameras, and peaked at 6.4 to 6.5 GB and 8.1
to 8.2 GB resident, where the build before the overlap peaked at 5.0 to
5.3 GB and 5.5 to 5.6 GB.

The pair in turn was imitated the same way, by four builds: the tree this is
stacked on, `edb175da1`; the change with its version check turned off, as it
was at `d83ab8a4c` and with the pair read in turn; and the change as built.
Three first starts of each took turns in each of two holds of the GPU lock on
`mini`, at loads of 1.7 to 4.7 without starts and 4.4 to 10.6 with 5 s on
both cameras. `startup/stitching` in seconds, and the process's peak resident
memory:

| Build | No starts | Peak | 5 s, both cameras | Peak |
| --- | ---: | ---: | ---: | ---: |
| Before the overlap: each frame at its turn | 3.14 to 3.37 | 5.0 to 5.2 GB | 5.42 to 6.73 | 5.5 to 5.6 GB |
| Older OpenCV imitated, the pair at once | 2.18 to 2.26 | 6.3 to 6.5 GB | 3.96 to 4.16 | 8.1 to 8.2 GB |
| Older OpenCV imitated, the pair in turn | 2.10 to 2.28 | 4.8 to 4.9 GB | 3.97 to 4.34 | 5.2 to 5.4 GB |
| As built, with the count set | 1.78 to 2.35 | 3.7 to 4.1 GB | 3.14 to 3.63 | 4.6 GB |

In turn the process peaks under where it did before the overlap, and the
stage takes what it took with the pair at once, to within 0.2 s. One
sixteen-thread decoder leaves the session processors that two took from it:
with 5 s on both cameras the session took 1.90 to 2.08 s beside the pair in
turn and 2.75 to 3.27 s beside the pair at once, and each frame 1.71 to
2.05 s instead of 3.12 to 3.33 s. Without starts each frame took 0.54 to
0.65 s instead of 0.78 to 0.88 s. A complete calibration peaks at 6.0 to
6.2 GB later on, before and after the overlap alike, so the pair at once
raised what a calibration needs of such a build by about 2 GB and the pair in
turn does not. The saved configuration is `97f229e5…` in the 24 runs without
starts and `6c45336f…` in the 24 with them.

On `ripper` itself the probe read both cameras' frames, three runs of each,
at a load that rose from 2.3 to 6.8 while the probe ran. Without a start the
pair at once took 2.97 to 3.03 s and peaked at 9.4 GB, and in turn
4.93 to 5.07 s and 4.8 GB. At 5 s the pair at once took 4.93 to 5.11 s and
11.3 GB, and in turn 7.79 to 7.83 s and 5.8 GB. One camera alone took 2.7 s
and 4.7 GB without a start, and 4.1 s and 5.7 GB at 5 s, one run each: a
32-thread decoder works through 32 frames to return one. Each camera's frame
had one hash both ways. So on that host a pair read in turn is 2 to 2.9 s
later than a pair read at once would be, and holds half as much. Those are
the probe's figures, frames only: the NVIDIA application was not built or run
on `ripper`. The ROCm build compiles there and the tests of the frames and of
the audio pass, the case that holds the pair's reads in turn among them; the
ROCm application infers no roles, so no start was timed there.

## handoff: the frames a solve matched go straight on

A solve that matched its pairs from memory used to make files of the pair it
reads before it did anything else with them. It encoded the two frames as
16-bit PNG, tagged both with ExifTool, copied them into the attempt's staging
directory and gave `pto_gen` the paths, and the renderer then decoded the two
PNGs the same process had just encoded. In a run of the build this change
starts from, with the game on the NFS home and the host at load 1.7, `pto_gen`
started 1.94 s after the last match, the render spent 0.95 s decoding beside
its transforms, and `publish-commit` ended 5.99 s after the last match.

The figures of this section are the change against that build, taken while
other work ran on the host. With the change on `066d9a5f9`, as `55586daa2`,
and the two run in turns on a quiet host (the command, the host and the
evening of the runs under [Target](#target)), a complete calibration took
12.9 and 14.0 s with the game on NFS and 7.4 s twice with it on local disk,
where `066d9a5f9` took 13.5 and 14.1 s and 8.7 s twice. From the last match
to the end of `publish-commit` the solve took 4.89 and 5.56 s on NFS against
5.67 and 5.87 s, and 2.70 and 2.67 s on local disk against 4.05 and 3.90 s.

What this section says of the published files and of the stitcher load after
the solve was true of the classic files a render wrote then. A render now
writes its maps and its seam in the compact form, on which `canvas-validate`
and `publish-prepare` take 0.14 and 0.02 s on NFS, and the first load takes
the renderer's images in 0.2 s
([Unit floor](#unit-floor-compact-artifacts-and-the-first-load)).

Three changes, one commit each:

1. The renderer takes the frames. The solve keeps the two frames of the pair
   an attempt is given and hands them to the in-process renderer
   (`HuginProject::Options::image_pixels`,
   `PanoramaArtifactOptions::stills`). A still that was handed over prints no
   `render-decode` record. A reframe, retained stills and writer-made stills
   are decoded from their files as before.
2. Hugin and the render start while the stills are written. The pair is
   encoded and tagged on other threads. `pto_gen` and `autooptimiser` get two
   stand-ins, each a PNG header with the still's EXIF and no pixels, which is
   what they read of a still. The attempt waits for the stills where
   something opens one: a leveling or crop prompt, `nona`, an OpenCV backend,
   the validators, publication. `pto_gen` is then asked again with the
   stills, and a project that differs in a byte gives the pass up for one
   made from the stills. `docs/calibration-frame-exif.md` has the stand-ins,
   what the tools read, and each way a pass is given up.
3. A captured still is published as a hard link to the scratch file instead
   of a copy of it. The scratch name is removed before the publication, so
   the published still has one name from the start.

An attempt that the optimizer turns down has run on its stand-ins and opened
neither still. The two stills are written all the same: the attempt's cleanup
waits for them before its staging directory goes, and the solve waits for
them before its next attempt. So a solve whose first pairs are turned down
encodes and tags two stills for every pair it tries, as it did when a pair's
stills were written before its attempt began. `calibration_stills_test`
holds the count with an optimizer that turns every attempt down: every
pair's two stills are encoded once.

### Before and after

From-scratch runs of `caha-golden-bears` with `hstream-cli`
(`--stitching-calibration-only --enable-sinks=FAKE -t=1`, canvas 16526x5418),
that build ("base") and this change in turn under one hold of the host's GPU lock. Times
are seconds; the columns up to `publish-commit` count from the end of the last
`feature-match`. Load is the host's one-minute load average when the run
began: other work ran on the host throughout.

The game on the NFS home:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| base | 3.1 | 1.95 | 2.54 | 4.61 | | | 0.63 | 0.88 | 6.17 |
| this change | 3.3 | 0.21 | 2.65 | 3.01 | 0.00 | 0.23 | 0.42 | 0.55 | 4.28 |
| this change | 3.6 | 0.22 | 2.52 | 2.90 | 0.50 | 0.22 | 0.61 | 1.14 | 5.43 |
| base | 8.2 | 2.03 | 2.81 | 4.95 | | | 0.64 | 0.55 | 6.19 |
| this change | 8.3 | 0.25 | 2.68 | 3.15 | 0.19 | 0.25 | 0.46 | 0.57 | 4.66 |
| base | 6.3 | 2.00 | 2.63 | 4.81 | | | 0.63 | 0.94 | 6.44 |
| this change | 6.5 | 0.23 | 2.66 | 3.10 | 0.19 | 0.23 | 0.42 | 0.55 | 4.54 |
| base | 7.0 | 2.03 | 2.56 | 4.74 | | | 0.42 | 1.18 | 6.40 |
| this change | 5.6 | 0.23 | 2.78 | 3.22 | 0.00 | 0.24 | 0.86 | 0.94 | 5.31 |

The game on local disk:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| base | 9.5 | 1.44 | 1.40 | 2.99 | | | 0.42 | 0.57 | 4.27 |
| this change | 8.7 | 0.22 | 1.41 | 1.77 | 0.00 | 0.02 | 0.44 | 0.57 | 2.99 |
| base | 7.2 | 1.40 | 1.32 | 2.81 | | | 0.71 | 0.60 | 4.25 |
| this change | 4.3 | 0.19 | 1.17 | 1.47 | 0.00 | 0.02 | 0.41 | 0.57 | 2.60 |

A second batch the same way, begun with the host idle. On the NFS home:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| base | 0.1 | 2.05 | 2.49 | 4.66 | | | 0.73 | 0.56 | 6.00 |
| this change | 0.7 | 0.24 | 2.68 | 3.09 | 0.00 | 0.23 | 0.42 | 0.93 | 4.72 |
| base | 1.0 | 1.99 | 2.69 | 4.79 | | | 0.65 | 1.02 | 6.53 |
| this change | 3.3 | 0.20 | 2.70 | 3.09 | 0.00 | 0.22 | 0.65 | 0.56 | 4.57 |
| base | 3.2 | 2.00 | 2.57 | 4.70 | | | 0.65 | 0.55 | 5.96 |
| this change | 3.0 | 0.21 | 2.68 | 3.08 | 0.00 | 0.23 | 0.61 | 0.55 | 4.52 |

and on local disk:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| base | 3.2 | 1.42 | 1.47 | 2.99 | | | 0.41 | 0.58 | 4.21 |
| this change | 3.5 | 0.21 | 1.35 | 1.68 | 0.00 | 0.02 | 0.41 | 0.58 | 2.90 |

A third batch, after four corrections to how the stills are handed on (the
frames the renderer is given, an exception in a writer, a still that cannot
be dated, the `frame-stage` detail), at load 5 to 7 from other work on the
host. "Earlier" is this change as it stood before them. On the NFS home:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| base | 5.5 | 1.98 | 2.79 | 5.02 | | | 0.43 | 0.55 | 6.04 |
| this change | 5.8 | 0.21 | 2.57 | 2.96 | 0.47 | 0.31 | 0.70 | 1.15 | 5.66 |
| base | 7.4 | 2.00 | 2.59 | 4.73 | | | 0.62 | 0.55 | 5.96 |
| this change | 7.3 | 0.23 | 2.52 | 2.91 | 0.43 | 0.22 | 1.04 | 1.12 | 5.79 |
| base | 7.3 | 2.02 | 2.72 | 4.84 | | | 0.66 | 0.55 | 6.11 |
| earlier | 6.9 | 0.22 | 2.53 | 2.94 | 0.37 | 0.22 | 0.84 | 0.88 | 5.31 |
| this change | 6.5 | 0.18 | 2.50 | 2.87 | 0.37 | 0.23 | 0.42 | 0.55 | 4.49 |
| base | 5.4 | 1.97 | 2.56 | 4.68 | | | 0.42 | 0.55 | 5.69 |
| this change | 5.3 | 0.22 | 2.72 | 3.09 | 0.00 | 0.23 | 0.43 | 0.90 | 4.72 |
| earlier | 5.5 | 0.21 | 2.51 | 2.90 | 0.38 | 0.22 | 0.82 | 0.90 | 5.27 |

and on local disk:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| base | 6.4 | 1.40 | 1.25 | 2.74 | | | 0.41 | 0.57 | 3.89 |
| this change | 5.8 | 0.17 | 1.36 | 1.65 | 0.00 | 0.02 | 0.42 | 0.59 | 2.83 |

One more run on the NFS home, of the change as it stands since a still's
scratch name goes before the publication (below), begun with the host idle.
No base run was taken beside it:

| Build | Load | `pto_gen` starts | `render-native` | Render ends | `frame-await` | Second `pto_gen` | `canvas-validate` | `publish-prepare` | `publish-commit` ends |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| this change | 1.0 | 0.16 | 2.54 | 2.89 | 0.47 | 0.24 | 0.64 | 0.94 | 5.24 |

From the last match to `publish-commit` the solve takes 4.3 to 5.8 s on the
NFS home where it took 5.7 to 6.5 s, and 2.6 to 3.0 s on local disk where it
took 3.9 to 4.3 s. On NFS the render ends 2.9 to 3.2 s after the last match
where it ended 4.6 to 5.0 s after it, and how much of that reaches
`publish-commit` varies: between runs taken in turn the solve was 0.2 to
2.0 s shorter. In the two runs that gained least the attempt waited 0.4 to
0.5 s for its stills, and the checks and the preparation of the publication
behind them took 1.9 and 2.2 s, twice what they take in the quickest runs of
either build. Four runs on local disk are left out of the tables, two of
each build: the disk stalled under the render's writes in them, 10.5 and
5.3 s of `render-native` in the base's runs and 15.1 and 3.5 s in this
change's.

The whole run, by `scripts/calibration_timeline.py`, took 15.2 to 18.7 s on
NFS where the base took 16.6 to 19.3 s, and 9.7 to 10.4 s on local disk where
it took 11.3 to 11.8 s. The run's other parts move by more than this change
saves: the process reached its frames in 5.0 to 7.9 s, and the stitcher
load's snapshot of an NFS game took 1.5 to 3.8 s in these runs and 6.5 and
9.8 s in two base runs of an earlier batch.

The published generation of every run, of either build, on NFS or local disk,
is the same twelve files byte for byte: the two stills with their EXIF, both
projects, the six maps, the seam and the panorama. The stills have one link
and mode 664 afterwards, are not newer than `hm_project.pto`, and no scratch
or staging directory is left in the game.

### Where the stills end

On local disk the stills are done before the render is. Their encoders took
1.1 to 1.2 s beside the Hugin tools and the render, ExifTool 0.30 to 0.45 s
after that, and `frame-await`, the time the attempt waits for them once the
render is done, was 0.00 s in every run. A later run, begun at load 7.2,
waited 0.12 s: its stills were tagged that long after its render ended.

On NFS everything after the transforms waits for the wire. The render writes
2.0 GB in 2.0 s, and the two encoders' output queues with it: `frame-encode`
took 1.3 to 2.9 s where it takes 1.2 s by itself, and ExifTool, which rewrites
each still, another 0.3 to 1.4 s where it takes 0.4 s. The attempt waited
0.19, 0.19 and 0.50 s for its stills in three of the five runs of the first
batch, and not at all in the other two or in the second batch, where the
stills were tagged 0.02 s before the render ended in all three runs. In the
third batch it waited 0.37 to 0.47 s in five of six runs.
The stills cross the wire twice, 346 MB beside the render's 2.0 GB, where
they crossed it three times before the copy became a link.

`pto_gen` asked about the stills takes 0.22 to 0.25 s on NFS, 0.31 s in one
run of eighteen, which is two 8K stills walked chunk by chunk, and 0.02 to
0.03 s on local disk. On NFS it reads
them over the wire. The client drops a file's cached pages when its
attributes change under it, and the rename that ends ExifTool's rewrite, the
link and the time change each do that: in a probe on a loaded host the same
`pto_gen` took 0.03 to 0.07 s on cached stills and 0.3 to 0.7 s after each of
the three, also when it was given the scratch stills before they were linked.

`publish-prepare` gives part of the head start back on NFS in most runs. In
the three batches above it took 0.55 to 0.57 s in some runs of either build
and 0.88 to 1.18 s in the others: in four of the base's eleven runs and in
eight of this change's fourteen. Since a still's scratch name goes before
the publication (below), fourteen runs of this change that render in process
took 0.94 to 1.57 s in twelve: 0.94 s in the single run of the last table
above, 0.97 and 1.26 s in the two of the quiet batch under
[Target](#target), 1.07 to 1.57 s in six runs of `7f2a4279a`, and 1.12, 1.22
and 1.16 s in three runs of the build of `82e1ea59c`, begun at load 5.0 to
7.6. The other two took 0.55 s, begun at load 8.8, and 0.56 s, with the
chapters left to ExifTool (under [The other flows](#the-other-flows)).

Builds without this change ran beside few of those, and about a second is
not new with it. In the quiet batch `066d9a5f9` took 0.55 s twice, and the
build under it 0.55 and 0.87 s, and 1.28 s in the batch's warm-up run. In
the hour of the run at load 8.8 each of the two took 0.55 s once, begun at
load 1.5 and 4.3. None ran beside the other eleven.

What `publish-prepare` waits for was not traced, and the stills' writes
beside the render's do not decide it by themselves. With the chapters left
to ExifTool the stills are encoded seven seconds before the render begins,
and of two such runs one took 0.56 s and the other 1.40 s. With `nona` the
stills are half a minute old when the generation is prepared, and of three
such runs two took 0.56 and 0.57 s and the third 1.52 s. On local disk it
took 0.57 s twice without this change and 0.58 s twice with it in the quiet
batch, and 0.68 and 0.93 s in two runs of this change begun at load 7.2 and
6.6: the host's load moves it as well.

### A published still does not change

A captured still goes into its generation as a second name of the scratch
file. Its scratch name used to go with the scratch directory, when the solve
returned, which is after the attempt has released the stitch lock. In review,
a second process that queued on that lock during a solve on NFS got it with
both stills at two links, and found them a quarter of a second later at one
link each, with change times 28 and 29 ms later.

No record made at publication holds a still's link count or change time.
`stitching_generation_id` binds ten files by device, file number, size and
both times: the two projects, the six maps, the seam and the provenance, and
a reviewed crop mask where there is one. The provenance holds the stills'
dimensions, and the game's inventory their size. What does compare a still's
change time compares it around its own read: the stable load snapshot of a
game on NFS, which pins both stills, the reader behind the stills'
dimensions and the rink-map revision, and the desktop's signature of the
map's files. The late change could fail only a reader that got the lock
inside those milliseconds, and the stitcher's own load starts after the
solve has returned.

`Configure` now removes the scratch name of a still it staged as a link when
the attempt is about to publish, between `canvas-validate` and
`publish-prepare` (`docs/calibration-frame-exif.md`). The removals have no
record of their own. `publish-prepare` began 5.1 ms after `canvas-validate`
ended in the run above; it began 4.2 to 5.5 ms after it in seven earlier
runs of this change and 4.3 to 9.8 ms after it in six of the base, which
removed nothing there.

In that run a second process queued on the stitch lock while the attempt
held it, and waited 5.1 s. When it got the lock each still had one link and
the change time of its publication, 15 ms earlier, and the solve's scratch
directory was still there. It let the lock go at once and looked again every
5 ms for two seconds: neither still changed, and the scratch directory was
gone.

The stitcher load that follows the solve is the load it was. Seconds, for
the run above, for seven earlier runs of this change and for six of the
base, all on the NFS home:

| Record | The run above | This change before | Base |
| --- | ---: | ---: | ---: |
| `load-source-check` | 0.04 | 0.04 to 0.05 | 0.04 to 0.06 |
| `load-snapshot`, `copy on local scratch` in every run | 1.96 | 1.58 to 3.10 | 1.60 to 3.77 |
| `load-snapshot-check` | 0.30 | 0.29 to 0.37 | 0.29 |
| `load-identity` | 0.55 | 0.54 to 0.55 | 0.54 to 0.55 |
| `load-masks` | 0.45 | 0.43 to 0.46 | 0.43 to 0.46 |
| `load-verify` | 0.55 | 0.55 to 0.58 | 0.55 |
| `load-gpu` | 0.09 | 0.08 to 0.10 | 0.09 |
| **Load** | **3.94** | **3.62 to 5.06** | **3.54 to 5.74** |

Each load made one snapshot, one check of it and one pass for each hash.

`calibration_stills_test` queues a reader on the stitch lock while an attempt
publishes. From the moment it has the lock each still has to have one name
and to keep its change time, through the rest of the solve and after it, and
what the generation recorded of its files has to be what `stat` gives. With
the scratch names left to the scratch directory, as they were, it failed in
six runs of six with `left.png had 2 names`. It cannot see a name that goes
within microseconds of the lock: with the removal moved to just after the
attempt's return it passed. `hugin_project_test` sees that one too. It looks
at the published images when `Configure` reports the canvas complete, which
is inside the lock, and failed in both forms.

### Records

- `frame-stage`: both images, or their stand-ins, put into the staging
  directory. Its detail is `stand-ins`, `linked` when both images were, or
  `copied`. A copy of the retained pair took 0.18 s in the desktop flow
  below, the two links 1 ms.
- `frame-await`: how long an attempt waited for its stills when it came to
  need them.
- `frame-exif-write` is printed for each stand-in as well,
  `<still>.stand-in.png`: 0.14 to 0.20 s for the pair, ahead of `pto_gen`.
- `tool pto_gen` appears twice in a solve from memory: for the stand-ins and
  for the stills.
- No `render-decode` for a still that was handed over.

In the timeline tool's phases, "write and tag the solve's stills" holds the
stand-ins only for such a solve, 0.2 s. The stills' own records fall under
"Hugin project and optimizer" and "maps, seam, panorama, publication".

### Memory

The solve holds the pair's two frames, 398 MB for 8K 16-bit, from the end of
matching until the attempt has returned: 4.3 to 5.8 s on NFS. The base held them
until they were encoded and its renderer then held the two decoded stills, so
the amount during the render is the same. That holds for 16-bit frames, which
the renderer shares with the solve, in a run without prompts. Frames of 8-bit
BGRA are held beside the BGR copy the renderer makes of them, 265 MB beside
199 MB at 8K, where the base held the 199 MB its renderer decoded. With a
leveling or a crop prompt the attempt lasts as long as the operator takes, and
the pair stays in memory for as long as the dialogs are open, where the base
had released the frames before the attempt began. The eight-frame bound while
pairs are matched is unchanged, and one pair's stills are on their way at a
time.

Resident size of `hstream-cli`, sampled every 20 ms: 5.38 to 5.42 GB before
matching. While the four pairs are matched it peaked at 6.67 to 7.65 GB in
the base's runs and at 6.68 to 7.57 GB in this change's, and that is the
run's peak in both. From the end of matching to the published generation it
peaked at 5.85 to 6.05 GB in thirteen base runs and at 5.94 to 6.08 GB in
sixteen of this change's. In the runs of either build whose matching had
peaked above 7.4 GB it stayed at 6.7 to 6.85 GB afterwards.

The desktop's flow with both prompts and three frames, sampled the same way
in two runs of each build taken in turn: the `hstream-cli` it launches peaked
while the pairs were matched, at 6.07 and 6.92 GB in the base's runs and at
6.13 and 6.17 GB in this change's. While the two dialogs were open, 4.0 s,
it stood at 5.20 GB in both of this change's runs and at 4.76 GB in the
base's run that had peaked lower: the pair that is held, 0.43 GB. The base's
other run stayed 0.85 GB above its first from matching on, at 5.62 GB during
the dialogs. Four earlier runs of the flow, without the series, peaked at
6.14 to 6.15 GB three times, two of the base and one of this change, and at
7.00 GB once, this change. The pair held through the dialogs stays under
the peak that matching sets, which moves by more between two runs of one
build.

### The other flows

- A leveling and a crop prompt: the desktop's Clean and Play in Stitching
  Calibration mode with three frames, driven through the E2E harness on a
  private copy. The solve matched from memory, started on stand-ins, waited
  1.1 s for its stills before the leveling dialog (`frame-await`), linked
  them, and rendered in process after both dialogs. All thirteen published
  files, the provenance among them, are the base's of the same flow byte for
  byte, in three more runs since the scratch names go before the publication
  as well. In one of those a second process waited on the stitch lock through
  both dialogs, 7.2 s: it got the lock with both stills at one link, and
  neither changed in the two seconds after.
- Retained stills: the same flow with the game's four selected frames. The
  stills are matched from their files, copied (`frame-stage` `copied`,
  0.18 s) and decoded by the renderer, and the thirteen files are again the
  base's.
- `stitching.canvas_renderer: hugin`: the solve waited 1.14 s for its stills
  before `nona`. The stills, both projects, the four coordinate maps and the
  provenance are the base's byte for byte. `nona`'s RGBA remaps are not: they
  differ by one part in 65535 in 36% of their pixels between this change's
  run and the base's, as between any two runs: six runs of the same stills and
  project, three of them from before this change, gave six files. `enblend`'s
  seam and panorama follow them.
- Chapters left to ExifTool, on the NFS home: the reference game with
  `HSTREAM_FRAME_EXIF_READER=exiftool`, 21.5 s of machine time. The two
  chapters were read ahead, `frame-exif-read` 9.7 s each, and the stills were
  encoded meanwhile, 1.2 s each. The stand-ins were tagged when the reads
  ended, and `pto_gen` took 0.02 s on them. The render took 2.46 s,
  `frame-await` 0.00 s, the two links 1 ms, the second `pto_gen` 0.24 s and
  `publish-prepare` 0.56 s. A second process queued on the stitch lock for
  3.9 s and got it with both stills at one link and the scratch directory
  still there; neither still changed in the two seconds after, and the
  scratch directory was gone. The thirteen published files are the native
  reader's byte for byte. Frames from more than two chapters, whose chapters
  are read when a still is tagged, were not run this way.
- A renderer that declines, Auto Crop's preview, an OpenCV mapping backend, a
  second attempt after a rejected one, a plan from its captured frames and
  from its retained bundle, match inspection, manual matches, writer-made
  stills, 16-bit frames with alpha, a still that cannot be encoded, an
  encoder that throws, a stand-in that does not serve, an attempt that ends
  while its stills are tagged, one that is cancelled as it begins, which has
  to wait for its stills all the same, and cancellation at each new point are
  held by `calibration_stills_test`, `hugin_project_test` and
  `configure_stitching_test` with scripted tools, and what the installed
  tools make of stand-ins by the same test where they exist: `pto_gen`'s
  project, `autooptimiser` in both modes a solve runs it in, `pano_modify`
  with a solve's arguments and `pano_trafo` as the renderer asks it.
  `pipeline_stitching_calibration_lifecycle_test`, which interrupts solves of
  a synthetic game with the real tools, passed in 111 to 116 s in three runs
  where the base passed in 133 and 142 s, and in 111 s once more with the
  scratch names removed before the publication.
- Two rules were checked by hand. With an exception thrown in the thread
  that writes the stills, the solve ends with `Unable to write the camera
  stills`; before the exception was caught there, the attempt's cleanup ended
  the process. `calibration_stills_test` has since been given an encoder that
  throws, with its own `cv::imwrite` in OpenCV's place: the solve ends with
  that failure, and not before the other still is written. With `utimensat`
  made to fail for a staged still as it does for a file the process does not
  own, the solve says that the stand-ins did not serve and publishes from the
  stills; before that pass was given up, the solve failed with `Unable to
  date staged image`. No test provokes that one.

### Tried and left out

- Asking `pto_gen` about the stills on a thread of its own, beside the checks
  of the render. On NFS the checks did not start any sooner, and the question
  took 0.35 to 0.53 s in six runs where it takes 0.22 to 0.25 s asked in turn.
  On local disk it takes 0.02 s either way.
- Detecting and describing the two images of an AKAZE pair at the same time.
  A benchmark of four pairs at once on a loaded host went from 1.13 to 1.39 s
  a round to 0.75 to 0.80 s with the same matches, and its peak resident size
  from 2.14 to 2.92 GB. In calibration the four `feature-match` records took
  0.62 to 0.80 s with it and 0.56 to 0.80 s without, in runs taken in turn:
  the four pairs already keep the cores busy.

### What it leaves

- ExifTool's pass over the two stills. It is 0.3 to 1.4 s beside the render
  on NFS, a second 173 MB over the wire, and the attempt waits for it when
  the render ends first. The `eXIf` chunk it writes into a still is the one it
  wrote into the stand-in, ahead of the image data, so a still could be
  written once with that chunk in place. That changes how a published still
  gets its EXIF and needs its own proof against ExifTool's file for every
  kind of frame.
- The stand-ins' own ExifTool run, 0.14 to 0.20 s, is on the path before
  `pto_gen`.
- With a shorter render the attempt will wait for its stills on local disk
  too: they were done within 0.1 s of the render's end in these runs.
- Before a leveling or crop prompt the attempt still waits for the whole
  stills, 1.1 s, because the dialogs read them.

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

The figures of this section are the unit against its base, `1e6a5f796`, which
had neither the start-up overlap nor the stills hand-off: its render decodes
the two stills, and a run takes longer to reach the render there than it does
now. [Target](#target) has the three changes together on a quiet host: a
complete calibration in 6.8 and 6.7 s with the game on NFS and in 5.8 s twice
with it on local disk, where the tree below (`55586daa2`) took 12.9 and
14.0 s and 7.4 s twice.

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
well, passed on the compact copy on its fifth run; the four before it stopped
at the fixture's seek, after stitching, in the VA playlist's chapter identity
check (`Playlist chapter changed after discovery`). The shared element's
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
or empty is the default. Any other value fails a NONA solve or a reframe where
it begins, before anything is solved and before the operator's dialogs, where
its renderer is the in-process one, an Auto Crop solve included.
Until the pull request's first review round the refusal came at the render,
after the solve and the dialogs. The three switches used to read every value
but their one as unset, so that a comparison run started with `=true` passed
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

The unit adds `-lz` to the renderer's link options and a library to the
stitcher plugin and to the AMD stages, and the two builder images link with
different linkers. On the unit's branch only its tests were linked in the
Ubuntu 24.04 image. Both packages were built once the unit was merged with the
levels under it, at `4c74c7bd5` on `mini`: `scripts/make_deb_docker.sh
--target-ubuntu=24.04` and `--target-ubuntu=26.04` each ended with exit status
0, in 3 min 54 s and 3 min 17 s, and wrote
`hstream_0.0.1797234195+git.4c74c7b_amd64.deb`, 304.6 MB and 308.3 MB. In both
packages `opt/hstream/lib/gst-plugins/libnvdsgst_videoprep.so` needs
`libz.so.1`, `libtiff.so.6` and `libpng16.so.16`, and both declare `zlib1g`,
`libtiff6` and `libpng16-16t64`. The packages were built, not installed.

### After the pull request's first review round

Five changes, none of them to what a render writes or to what a load reads
when nothing goes wrong:

- A load that was handed the images reads the published files once, in the
  hash of its verification, where a load from the files reads them a second
  time before it believes a hash that does not match. When that hash does not
  match, the stage now loads the generation once more, from the files
  (`VerifyLoadedControlMasks`), and goes on with that load when it finds the
  same generation and artifact revision. A line on stderr says that the first
  reading was wrong. Files that did change fail as before, once the second
  load has given them a new generation identity.
- `FillControlMasks` no longer lets an exception out of one of its threads: a
  copy that cannot be allocated is images that cannot be used. A hand-over
  whose images cannot fill the masks is loaded once more, from the files, in
  the same way.
- `LoadControlMasks` refuses artifacts that hold neither images nor a
  snapshot. It took its game directory for the artifacts' directory there.
- An unknown value of one of the four switches is refused where a solve or a
  reframe begins, before `pto_gen` or `pano_modify` is asked. It was refused
  at the render, after the solve and the operator's dialogs.
- `configure_stitching_test` holds the second reading of the sidecar before
  the images are taken.

Runs at the round's head on `mini`, each a from-scratch calibration of a new
copy on NFS, with other jobs on the host (load averages of 2.4 to 5.2 when
they began):

- Without a switch: 6.9 s. Its load and publication records are the ones of
  the quiet-host run before the round, each within 4 ms: `canvas-validate`
  0.13 s, `publish-prepare` 0.02 s, `publish-commit` 0.03 s, and the first
  load 0.04, 0.00, 0.04, 0.04 and 0.08 s for `load-source-check`,
  `load-snapshot`, `load-masks`, `load-verify` and `load-gpu`. The thirteen
  published files have the SHA-256 of a run before the round. `render-native`
  took 1.80 s, and 1.89 s in a second run, where the quiet host has 1.65 and
  1.72 s: every part of the render is a few percent longer on the busier host,
  `pano_trafo`'s own two runs included (0.49 to 0.53 s against 0.48 to
  0.49 s). The round changes nothing in the render.
- With `HM_STITCH_ARTIFACT_FORMAT=classic`: the thirteen files have the
  SHA-256 of the classic run before the round.
- With both cross-checks: `canvas-validate` 0.80 s and `load-masks` 0.40 s,
  both as `rendered images and files`, and 7.9 s in all.
- Program mode, twice: 15.3 and 15.0 s to "playback restart complete", where
  the quiet host has 14.0 s. The first load takes 0.22 s from the images in
  both and the second 0.47 and 0.49 s from the files, as before the round
  (0.22 and 0.47 s). The third took 0.60 and 0.47 s where the quiet-host run
  has 0.45 s; in the first run every one of its seven records is longer.
- With the test hook that makes the hand-over's hash come out wrong once
  (`HM_TEST_STITCH_MISREAD_HANDOFF_VERIFY=1`): the stitcher loads once more
  from the files and the calibration completes in 7.4 s. `load-verify` reads
  `loaded again from the files` and takes 0.48 s, with the second load's
  `load-source-check`, `load-snapshot` (`copy on local scratch`),
  `load-snapshot-check` and `load-identity` printed before it, and one line on
  stderr says that the first reading was wrong.
- With `HM_STITCH_HANDOFF=yes`: the run ends with exit status 13 and
  `INVALID_ARGUMENT: HM_STITCH_HANDOFF must be 0 or 1`. No Hugin tool was
  asked, and the game's state holds no stitching file. The failure is printed
  1.6 s after the control points are matched: the solve waits for the stills
  that are still being written before it returns.
