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
those runs and timed again on master `e443e2b70`, that day and the next: the
last row of timeline 3, "The stitcher load on NFS" and the load row of the
target are from those runs.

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
`enblend` 14.7 s. The two stitcher loads of this timeline, 8.9 s and 1.7 s,
were measured before the load was changed, and this flow was not timed again.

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
| 109.4 s | 3.7 s | Load the stitcher: checks on the published files 0.1 s, snapshot on local scratch 1.5 s, its checks and hash 0.9 s, masks 0.5 s, verification 0.6 s, GPU 0.1 s |

The load row is from a later run of the same command. In the run of the rows
above it the load took 8.4 s: validation with snapshot 5.9 s, masks 0.4 s,
verification 1.9 s, GPU 0.1 s. The same run on local disk loads the stitcher
in 0.9 s; everything else is within a few seconds of the NFS figures.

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
- **NFS, 3.5 to 3.7 s for the stitcher load after a solve, down from 8 to 11 s.**
  A game on NFS never takes the bindings fast path, so each identity check
  hashes the generation again (1.32 GB on the uncropped canvas, 624 MB on the
  cropped one), and a load decodes a private copy of the artifacts. What is
  left is one read of the generation from the server, two hashes from memory,
  one seam decode by the checks, and hm-cupano's own decode of the seam and
  the maps; see "The stitcher load on NFS" below. The work needed is about
  0.5 s. A calibration loads two or three times, 2.2 to 2.3 s each after the
  first, and every later Play loads once. Two things can still add seconds.
  When the host has to reclaim memory to make room for the load's own pages,
  it can give up the published files before the verification, which then
  reads them from the server again: a load of 7.2 s was recorded that way. In
  that load and in one of 5.4 s the copy itself also took 2.3 and 2.8 s where
  it usually takes 1.5 s, while the host reclaimed; what waited there was not
  traced. And the copy waits when the scratch disk stops taking writes. A managed run on shared
  storage keeps its copy in the game and takes 5.2 to 7.4 s.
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
| SHA-256 of the whole generation | 4 in a calibration-mode CLI run, 16 in a Program-mode run up to the scoreboard selector | NFS only. Counted in from-scratch runs on the 1.32 GB generation with a preloaded counter on OpenSSL's digest calls, 0.55 to 0.75 s a pass, all from memory since the snapshot moved to local disk. Calibration mode: publication, the load's two, the completion message. Program mode: publication; two per load, six in all; two completion messages; the configurator three times (each reconfiguration's validation and the timed-mask input check); the mask pass three times (the stitcher's output check, `create_field_mask`, the rink profile save); the scoreboard selector once. A reframe was not counted |
| Stitcher load with snapshot | 2 in calibration mode, 3 in Program mode | One per pipeline |
| Pipeline build and configuration | 2 in calibration mode, 3 in Program mode | Alignment, mask, playback |
| `hstream-cli --clean` | 1 per Play that calibrates, 1 more per Clean | The main CLI cleans a pending generation itself |
| Rink model session | 1 for camera roles, 1 in the crop dialog (CPU), 1 for the mask | Never kept |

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
16 MiB or less (`kMaximumCopiedSnapshotBytes`).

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
(`publish-prepare`, `publish-commit`) and the parts of a stitcher load
(`stitcher/load-source-check`, `load-snapshot`, `load-snapshot-check`,
`load-identity`, `load-masks`, `load-verify`, `load-gpu`). The first four tile
the call that `load-validate` used to time as one; a game on a filesystem with
trusted metadata prints the first two of them. The detail of `load-snapshot`
says where the snapshot is: `copy on local scratch`, `pinned files`, or
`copy in the game: ` followed by why scratch was not used: what is wrong with
each candidate directory in the order they were tried, or that the copy on
scratch failed, or that the diagnostic switch kept it in the game. Nothing
else in a log says either. A load whose copy does not have the fingerprint its
identity records prints the three records after `load-source-check` twice,
the second `load-snapshot` with `second copy on local scratch` or `second copy
in the game` (docs/game-storage.md). A load that finds nothing
configured prints `load-source-check` alone: every from-scratch log has one
such record before the solve. Process start to the first frame, pipeline
teardown and rebuild, the mask pass and the dialogs' own work have phase
boundaries only.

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
| Maps, seam, panorama | 55.0 s | 1.5 s |
| Validate, hash, publish | 1.5 s | 0.3 s |
| Load the stitcher | 3.7 s (5.4 and 7.2 s were recorded while the host reclaimed memory during the load) | 0.5 s |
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
comes before Play), the process reached its frames in 5.2 s in
timeline 3 and in 13.0 s in timeline 1, and the rebuild took 3.3 s in timeline
2 and 14.9 s for the playback graph in timeline 1. The mask pass is the range
given under "What the time is spent on".
