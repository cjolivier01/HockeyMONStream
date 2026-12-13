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
| 109.4 s | 8.4 s | Load the stitcher: validation with snapshot 5.9 s, masks 0.4 s, verification 1.9 s, GPU 0.1 s |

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
- **Graph and configuration passes.** Each pass configures again (2 to 17 s
  in the logs). Every teardown also waited out a fixed second, which is gone
  ([Teardown](#teardown)).
- **Dialogs, 22 s.** Each one hashes, copies and decodes both 16-bit stills
  on the UI thread, then runs `nona` on the full-size stills for a 1600 pixel
  preview. The crop dialog also keeps Accept disabled until a CPU run of two
  models finishes (8.8 s), even for a manual crop.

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
| SHA-256 of the 624 MB generation | 6 per solve, 17 with the mask and playback passes, 8 per reframe | NFS only |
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
the dialog computes in that interval. The stills appear in three phases:
"write and tag calibration stills" before matching, which is where a plan, an
inspection or a writer puts every still; "load stills and match features";
and "write and tag the solve's stills", the pair written after matching for
Hugin. The optimizer stage reports that last one as started before Hugin's
own start.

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
| Stills: download, encode what is kept, tag | 2.3 s | 1.5 s |
| Match features | 0.7 s | 1.0 s |
| Hugin project, optimizer, projection | 1.1 s | 0.5 s |
| Leveling dialog's own work | 7.1 s | 0.5 s |
| Crop dialog's own work | 15.2 s | 0.5 s |
| Maps, seam, panorama | 55.0 s | 1.5 s |
| Validate, hash, publish | 1.5 s | 0.3 s |
| Load the stitcher | 8.4 s | 0.5 s |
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
dialog rows timeline 2's. The ranges span the timelines: the helper at Play
took 1.0 s in timeline 2 and 3.2 s in timeline 1 (the Clean click's own helper
comes before Play), the process reached its frames in 5.2 s in
timeline 3 and in 13.0 s in timeline 1, and the rebuild took 3.3 s in timeline
2 and 14.9 s for the playback graph in timeline 1, both with the second a
teardown used to wait ([Teardown](#teardown)). The mask pass is the 9.7 to
10.7 s timeline 1 took to tear down, configure and build its graph, and the
5.6 to 6.3 s from the mask frame to the published mask on a 16673x5418 canvas
([The mask pass](#the-mask-pass)). It was 22 to 28 s.
