# Shift detection

Shift detection finds when each player is on the ice from a finished run's published files. It reads jersey
numbers out of the run's Program archive and turns them, with a roster, into shifts; `docs/shift-videos.md` is
what is then cut from them.

This page describes what exists. Today that is three parts of the detection that no command runs yet: the
evidence file, which is what a scan of a run will write and what the solver will read; the play detector,
which says when the puck was in play and where the periods are; and the first part of the solver, its front
end and its three decoders. The scan and the rest of the solver arrive after them and get their
sections here.

## The evidence file

`src/libs/shifts/ShiftEvidence.*`, target `//src/libs/shifts:evidence`. No Qt and no GPU: the same code on a
CUDA build, a ROCm build and the Jetson.

A scan looks at a run twice: at its telemetry database, for the tracked boxes, and at the key frames of its
Program archive, for what stands on each tracked sweater. What it finds goes into one file, the run's
evidence. The solver reads that file and nothing else, so shifts can be solved again, with another roster or a
better solver, without the archive and without the database, which is 2 to 3 GB.

### It is no telemetry database

The file is an SQLite database of a kind of its own:

- its application id is 1213416790 (the letters `HSEV`) where a telemetry database has 1213027156, and its
  `user_version` is 1;
- its name will end in `.evidence`, which is none of the suffixes a recording is found by (`.db`, `.sqlite`,
  `.sqlite3`);
- a scan will put it at `<game>/_hockeymon/shifts/shifts[--label]-N.evidence`, named for the run's database,
  and not in the game's root, where recordings are looked for;
- nothing publishes it as a run's output, and `recording::Database::Validate` refuses it.

The library itself knows no game directory. Its callers name every path: the work file, the staging name and
the destination.

### What it holds

Times are the run's clock in nanoseconds. Boxes are pixels of the stitched canvas, as telemetry has them.

| table | a row is | columns |
| --- | --- | --- |
| `meta` | a key and its text | `key`, `value` |
| `instants` | a key frame of the archive that the scan looked at | `k` (0, 1, 2 … in time order), `frame` (the archive's picture), `sample_id` (the telemetry sample it shows), `pts_ns`, `archive_pts_ns` (the picture's own time in the archive), `camera_left`, `camera_top`, `camera_width`, `camera_height` (the sample's Program camera), `angle_deg` (the picture's rotation), `looks` (the tracked boxes at this instant) |
| `looks` | a tracked box at an instant | `k`, `ordinal` (its place among the instant's boxes), `track_id`, `class_id`, `left`, `top`, `width`, `height`, `score`, `source_height` (its height in pixels of the picture), `in_source` (it lies inside the picture), `inside_box` (the share of it that does), `velocity_x`, `velocity_y` (canvas pixels a second), `velocity_dt` (seconds between the two boxes the velocity is from), `speed_heights` (body heights a second), `colour` |
| `reads` | what one reader read in one band of a look | `k`, `ordinal` (the look), `reader`, `band`, `inside` (the share of the band inside the picture), `overlay` (the band meets something the run drew into its own picture), `text` (one or two digits, or nothing), `confidence`, `logit1`, `logit2` (the largest raw value of the first two positions) |
| `tracks10` | a tracked box of the ten-a-second grid | `sample_id`, `ordinal`, `pts_ns`, `track_id`, `class_id`, `left`, `top`, `width`, `height`, `score` |
| `play` | a stretch of play | `start_ns`, `end_ns` |
| `periods` | a period | `number` (from 1), `start_ns`, `end_ns` |

Four things about the values:

- **A value the run does not give is NULL** in the file and NaN in the structs: the Program camera of an
  instant that has none, the velocity and the speed of a look whose id has no box before and after, the two
  logits of a band that had no input. Every other number has to be one: a writer that is handed NaN for it
  refuses the instant.
- **A tracker's id keeps its 64 bits.** Telemetry writes it as the decimal text of an unsigned number; here it
  is SQLite's signed integer with the same bits, and `uint64_t` again in the structs. An id is compared for
  equality and nothing else.
- **`colour`** is the 69 single-precision numbers of the sweater's colour descriptor as one blob of 276
  bytes, least significant byte first. It comes back bit for bit, the NaN of a region outside the picture
  included.
- **A negative zero comes back as zero** in every other real column: SQLite stores a real without a fraction
  as an integer.

### The meta rows

Three rows are the file's own, and a caller cannot set them: `binding` (the keys the scan was bound to, a line
each), `tracks` (`1` once the ten-a-second tracks, the play and the periods are in) and `complete` (`1` in a
file whose scan finished).

The rest are named in `ShiftEvidence.h` (`evidence_key`), in two groups. **What a scan is bound to**: the
run (`run.id`, `game.id`, `database.name`, `database.size`, `run.samples`, `run.frame_period_ns`), the canvas,
the class names (`class.<id>`), the archive (`archive.name`, `.size`, `.frames`, `.route`, `.width`, `.height`,
`.pairing`), the run's origin and its source, the stitcher's two offsets, the cameras' starts and first
chapters, each reader's file by its SHA-256 (`reader.<id>`), the bands (`band.<name>`), the settings' hash,
the scanner's version, the rectangles the run drew into (`overlay.<name>`) and the play model's id. **What a
scan found and what a person allowed**: instants before the first camera row and instants skipped after it,
the largest rotation, the looks a second the archive gave, a BF16 detector, a frame rate the play model was
not fitted on, a picture scanned on a person's word. The keys exist so that the scan and the solver name the
same rows; the scan, when it arrives, fixes each value's text.

### How it is written

`EvidenceWriter` builds the file as a work file, which its caller places on a local disk.

- **Rollback journal, from the first byte.** The writer asks SQLite for it before the first page is written
  and refuses a work file that is in any other mode. A file left in write-ahead mode and copied alone would
  make every later reader create a `-wal` and a `-shm` file beside it, in a directory the web service
  compares file by file.
- **The unit of resumption is the instant.** `AppendInstant` adds an instant with all its looks and reads, or
  nothing of it. `Commit` makes everything added since the last commit durable in one transaction. A scan
  that commits every so many instants loses at most those when it is interrupted, whether its process was
  killed or it stopped by itself: the next `Open` of the same file answers how many instants are in, and the
  scan goes on with the instant of that number. The ten-a-second tracks, the play and the periods are one
  such unit together (`WriteTracks`). A meta row set with `SetMeta` is committed with the instants it was set
  among.
- **What SQLite refuses.** An addition SQLite refuses is undone alone, the status carries SQLite's words, and
  the writer stands where it stood: a row a table rules out, a file another writer has locked, a directory
  in which no journal can be made. Where SQLite gives up the whole transaction (a write that fails) or cannot
  finish a commit, the writer no longer knows what is in the file: it says so and takes nothing more
  (`...; open the work file again`), and the next `Open` answers what SQLite kept.
- **The binding.** `Open` takes what the scan is bound to as meta rows. A new file records them. A file that
  is there is continued only under the same ones, key for key and value for value; otherwise `Open` names the
  first key that differs, and never a value, and changes nothing.
- **Complete.** `Complete` marks the file, commits and closes it. Nothing is added afterwards.

### How it is published and read

`PublishEvidence(work file, staging name, destination)` copies a complete work file to the staging name, syncs
the copy, renames it to the destination and syncs the directory. A destination that exists is replaced whole.
A work file that is not complete, that has a transaction left open beside it or that is no evidence is not
published, and nothing is written for it. A copy that cannot be written, synced or renamed is removed, the
destination is left as it was, and the status says which of the three failed. The work file stays; removing
it is its owner's.

`ReadEvidence` opens a file read-only and returns every table. It needs no write to the file or to its
directory and leaves nothing beside it. Before SQLite opens the file, the reader looks at its first hundred
bytes, so that a file in write-ahead mode is turned away before anything is created for it. It refuses, each
by name:

- a file that is not there, that is no SQLite database, or that has another application id;
- evidence of another version;
- a file in SQLite's write-ahead mode, and one with a journal beside it (a scan's work that was interrupted);
- a file its scan did not complete;
- a file that holds more than the reader takes (below);
- what the tables rule out: instants not numbered from 0 on, an instant that states another number of looks
  than it has, a look of an instant the file lacks, a read of a look the file lacks, a colour of another
  size, a stretch of play that is empty or begins before the one before it ends, periods not numbered from 1
  on.

`ReadEvidenceMeta` returns the meta rows alone, under the same refusals.

| at most | a writer puts in, a reader takes |
| --- | --- |
| instants | 131,072 |
| looks an instant | 1,024 |
| looks | 2,097,152 |
| reads | 8,388,608 |
| rows of the ten-a-second tracks | 8,388,608 |
| stretches of play | 4,096 |
| periods | 16 |
| meta rows, a key's bytes, a value's bytes | 4,096, 128, 65,536 |
| a reader's id and a band's name; a read's text | 32 bytes; 8 bytes |

A game of an hour and a half has about 11,000 instants, 160,000 looks and 750,000 rows of the ten-a-second
tracks. `EvidenceLimits` holds the numbers; a caller that names none gets these.

### What it costs

Measured with the looks, reads and tracks of two recorded games, written through the writer with a commit
every 512 instants and read back whole, on a local disk with the files in memory:

| | a game of an hour | a game of an hour and a half |
| --- | --- | --- |
| instants | 7,718 | 11,227 |
| looks | 98,602 | 156,795 |
| reads: two readers in two bands, a row for every look | 394,408 | 627,180 |
| rows of the ten-a-second tracks | 467,536 | 742,960 |
| the file | 98 MB | 156 MB |
| written | 1.0 s | 1.7 s |
| read | 0.4 s | 0.7 s |

With one reader, and a row only where a band had an input, the first game's file is 86 MB: the looks, with
276 bytes of colour each, and the track rows are most of it. The file is one entry under `_hockeymon`,
whatever its size.

### Tests

`//src/libs/shifts:shift_evidence_test`, on made-up numbers: what goes in comes out, tracker ids above 2^63
and a colour's NaN among it; a writer that is destroyed, and a process that is killed in the middle of a
transaction of several megabytes, each lose what was not committed and no more, and the scan that goes on
writes the file an uninterrupted one writes; a changed binding is refused by its key; a file is published
only when complete; a published file is read with the file and its directory made unwritable, and nothing
appears beside it; a file switched to write-ahead mode is refused with nothing created; and each refusal
above, of the reader and of the writer, by its words. The test keeps a list of the library's sentences, with
a `*` where a name, a number or SQLite's own words stand, and a refusal has to be one of them from its first
letter to its last.

Its corners are files changed by SQL behind the library's back and a disk that does less than it is asked: an
instant that states another number of looks than it has; a read of a look that is not in the file, where the
next look has the read's number in another instant, another number in the read's instant, or is not there; a
journal beside a finished file, empty and not; either byte of the header's journal mode by itself; a file cut
at its header's last byte and one byte before it; a work file that is no SQLite file, one without a table, one
whose binding names a row it lacks; a copy that a limit on a file's size cuts short, which is removed while
the destination stays as it was; a destination that is a directory; a directory that takes the file and cannot
be opened to be synced. A disk that refuses is made of a directory that takes no change and of a limit on a
file's size: an instant, the tracks, a meta row and the file's mark that SQLite cannot journal are not added
and the writer goes on afterwards; a commit whose journal cannot be removed, and an instant whose journal
cannot be written, leave a writer that takes nothing more, and the next writer finds what was committed
before. Those cases need a user other than root and are not run for root. Two writers of one file: the second
is told that the file is locked. A staging name that is a pipe with a slow reader, under a signal every
millisecond: the copy's writes are interrupted and go on with what is left, the reader gets the work file's
bytes, and the pipe, which cannot be synced, is removed and nothing is published. The test also counts the
descriptors the process holds before and after two rounds of writing, publishing, reading and being refused,
and the two counts are the same.

## Play and periods

`src/libs/shifts/PlayStretches.*`, target `//src/libs/shifts:play`. Pure: tracked boxes in, stretches and
periods out, no file and no database.

A **stretch of play** runs from a puck drop to the whistle after it. The **periods** are the game's blocks of
play. Both are estimated from the tracked boxes of a run alone: no scoreboard, no picture, no sound. A shift
list carries them so that a player's video can begin at a puck drop and end at a whistle, and so that a
chapter can say which period it is in. They are estimates, and everything that prints a period should say so.

### What they are estimated from

The detector looks at a run ten times a second (below: the grid). For each such sample it makes eight
numbers of the tracked boxes:

- the **speed** of each box, in body heights a second: how far its bottom centre moved in five samples
  (half a second) under one tracker id, over the mean of its two heights and the time between. Of those
  speeds the quartile, the median and the ninth decile; the share that is **still** (below 0.35) and the share
  that is **fast** (above 1.0); and the **polarization**, the length of the mean velocity over the mean speed,
  which is 1 when everybody moves the same way;
- the **number** of tracked boxes;
- the **mean x** of the boxes' bottom centres, in canvas widths.

Speeds over box heights need no calibration: nothing here is in pixels, and the count is taken against the
run's own median.

From those signals come the model's 48 inputs, all of them means and extremes over windows of 1 to 45
seconds that look both ways, so the detector is a pass over a finished run:

| group | inputs | what they are |
| --- | --- | --- |
| speed | 10 | the median speed over 1, 3, 7 and 15 s; its rise over 3 and 8 s; its largest 3 s value in the next and the last 10 and 25 s |
| spread | 15 | the quartile, the ninth decile, the still share, the fast share and the polarization, each over 1, 3 and 7 s |
| set-up | 17 | the lowest 2 s speed in the next and the last 6, 12, 25 and 45 s; the largest 2 s still share in the next and the last 12 and 25 s; the time to the next **set-up** and since the last one; the largest 3 s speed up to the next set-up and since the last; whether the sample is itself that quiet |
| count | 6 | the number of boxes against the run's usual number over 3 and 10 s, its rise over 8 s, against 20 s before and after, its largest value in the last 15 s |

A **set-up** is the still moment before a puck drop: at least 1.5 s in which the median speed, averaged over
a second, stays below 0.25 body heights a second and more than 0.6 of the people stand still. It carries most
of the estimate: what leads up to a set-up without play-level speed in between is the stoppage. That is why a
puck drop is placed well and a whistle is not.

Then:

1. **The fit.** The inputs, each less its mean and over its scale, times 48 coefficients, plus an intercept:
   the log-odds of play, held between those of 0.0001 and 0.9999.
2. **The path.** The sequence of play and stoppage with the largest sum of log-odds, where a change between
   the two costs 9.
3. **Short pieces.** A stoppage of under 8 s between two stretches of play becomes play; then a stretch of
   under 3 s becomes none.
4. **The count guard.** A stretch whose median number of boxes is below 0.6 of the median over all play is
   taken out: play needs people on the ice.
5. **The stretches.** From a stretch's first sample to one grid period after its last, each end rounded to a
   hundredth of a second.
6. **The periods.** A gap of the play of 45 s or more may be a break. For each of two windows, 22 to 45 % and
   55 to 80 % of the run's play before the gap, the longest such gap is taken, and one that ends with a
   faceoff at centre ice goes before a longer one that does not. Centre ice is where the mean x over the
   gap's last 3 s lies within 0.08 canvas widths of its median over the play. The periods run from the
   first puck drop to the last whistle, cut at the breaks.

### The model

Every number above except the inputs' own windows is the model's: `src/libs/shifts/models/play-v1.json`. It
holds the grid's period, the 48 input names, the fit (48 means, 48 scales, 48 coefficients, an intercept),
the decoding numbers, the set-up's three thresholds, the period picker's numbers, and a note of how it was
fitted. The file is embedded when the library is built; nothing is read from disk when it runs.
`LoadPlayModel("play-v1")` answers it, and an id the build does not hold is refused by name. No setting names
the model yet: `shifts.play.model` arrives in the baseline with the scan, which is its reader.

The inputs are code, not model: a model whose 48 names are not the library's, in the library's order, is
refused when it is read.

play-v1 was fitted on three recorded games, as a standardised logistic regression on every fifth sample,
against play lists made by hand; the decoding numbers were chosen on predictions made for each of the three by
a fit on the other two.

### The grid

The model was fitted on one sample every 1001/10000 s. `SelectPlayGrid` takes that grid by time, not by
count: after each sample taken, the sample nearest to one period later. In a run of 59.94 frames a second
that is every sixth sample, and in a run of 29.97 every third, each exactly on its place. In a run of any
other rate the nearest samples are taken, and the answer says so (`exact` is false, with how far the worst
sample is off): 60.00 frames a second miss by a tenth of a millisecond a period, 25 by 19.9 ms.

The model was fitted and measured on runs of 59.94 frames a second only. The answer's `step` is how many
samples lie between two of the grid, and the model's `fitted_step` is 6: a run whose grid is exact by that
step is of the rate that was measured. A run of 29.97 has the same instants and half the tracker's frames
between them, which nobody has scored; at a rate off the grid the play is an estimate of unknown quality. The
scan will warn for both.

### How good it was measured to be

Against play lists made by hand, on five recorded games the model was not fitted on, by the Python program
this library is a port of:

- 94.8 % of the time inside the periods is right. A detector that always says "play" would be right 57 to
  72 %.
- A puck drop is 0.5 s off at the median, and within 1.6 s nine times in ten.
- A whistle is 1.6 s off at the median, and within 4.3 s nine times in ten.
- Of a period's 17 stoppages 0.6 are missed and 0.2 are false, counted over twelve games.

On four more games, held to the scoreboard's running clock instead of a hand-made list, it was right 95.9,
95.4 and 92.8 % of the time in three and 89.4 % in the fourth, whose board was read badly.

The periods: over twelve games with 24 breaks, the windows alone find 23, and with the centre-ice cue all 24;
the cue was written after seeing the one that was missed, so that last figure is not a test. Where a break is
found, the period's end is within 1.2 s at the median and the next period's start within 0.7 s; one start of
the 24 was 44 s early.

### What it gets wrong

- **A whistle after a goal comes late**, by 3 to 16 s: the celebration looks like play.
- **A short play between two stoppages is lost**: about one piece of 4 to 12 s a period. A faceoff, a whistle
  and another faceoff within seconds are found as one stoppage.
- **A stoppage without a still set-up is missed**, and a long stoppage can hold a few seconds that look like
  play.
- **The picker is written for three periods.** It looks for two breaks and finds at most two. In a game of
  another shape (two halves, an overtime, a break to resurface the ice in the middle of a period) the period
  numbers are not the game's. Where it finds one break or none it answers two periods or one.
- **A period's boundary can sit a minute off**: a blip of "play" inside a break moves it.
- **The run has to be trimmed to the game.** No measured run held a warm-up, which has skating and no
  set-ups; what the detector makes of one is not known.
- **Other footage.** Every measured game was filmed from between the benches or from across the ice, had
  three stop-time periods and was tracked by the NVIDIA tracker at 59.94 frames a second. A running clock, a
  game without a faceoff after every whistle, another frame rate and another tracker are unmeasured.

### The port

The detector is a port of a Python program written with numpy, and it is held to that program, not to a
description of it:

- It keeps the program's arithmetic: numpy's pairwise sums, its quantiles, its interpolation, the running
  sums of the moving means, the single-precision rounding of the eight signals, Python's compensated `sum`,
  and Python's `round(x, 2)` for a stretch's two ends, which rounds the number the double really is (2.675 is
  2.67, 0.125 is 0.12).
- The target is compiled with `-ffp-contract=off`, as the number reader is: a product fused into the sum
  after it keeps digits the Python rounds away. On x86-64 the build has no such instruction to use; on the
  Jetson and on ARM64 the option is what keeps the numbers the same.
- So the eight signals and the 48 inputs are the program's **bit for bit**. The log-odds are not: numpy
  multiplies through a linear algebra library whose order of summing is its own, and has exponentials and
  logarithms of its own. They differed by at most 0.000000000002 on eight recorded games, and no stretch
  differed.

What the program would answer nonsense for is refused instead: a run in which no tracked box keeps its id for
half a second, so that nothing has a speed, a run in which nobody moves, and a model whose period is less
than a millisecond.

On one thread the detector takes under 0.2 s for a game of an hour and a half (53,000 samples, 743,000
boxes): 0.04 s for the signals and 0.14 s for the rest.

### Tests, and making the table again

`//src/libs/shifts:play_stretches_test`:

- **the model**: each number of play-v1 by its value, the fit by a digest of its 145 numbers, an id the
  build lacks, and each member a model's text can lack or hold wrongly, by its name;
- **the grid**: 59.94, 29.97, 60.00 and 25 frames a second, a tie, the run's last period, a hole;
- **the signals** of made-up boxes: the quantiles numpy gives for four speeds, what is still and what is
  fast, the five samples between the two boxes of a speed, the time they may lie apart;
- **the inputs** of made-up signals: on a ramp each input says which signal it is made from, how long its
  window is and which way it looks; the set-up's three thresholds and how far its inputs reach;
- **the decoding**: for each number of the model a pair of cases that come out otherwise on either side of
  it: evidence of 18.4 changes the path and 17.6 does not, a stoppage of 7.9 s is bridged and one of 8.008 s
  is not, a play of 2.9 s goes and one of 3.003 s stays, a stretch at 0.59 of the usual count goes and one
  at 0.61 stays; and each length exactly, on a grid of an eighth of a second, where lengths are exact;
- **the picker**: the gap of 45 s, both edges of both windows, the longer of two gaps, the centre-ice cue at
  0.079 and 0.081 and over 3 s, its own count guard;
- **the measured detector**: a made-up game of 13,340 samples and 158,417 boxes goes through the library and
  has to give the table the Python program wrote for it: 15 stretches and three periods to the hundredth of
  a second, and the digest of every signal and of every input of every sample;
- **the arithmetic**: numbers on which numpy's sum, numpy's interpolation and Python's `sum` answer otherwise
  than a simpler arithmetic, with their answers (below);
- **corners and boundaries**: a run's first sample in the path, in the usual number of boxes and in a break's
  last seconds; a mean over one sample; a set-up near the run's start; a comparison at its own number (a
  speed of exactly 0.35 and of exactly 1, a set-up at its two thresholds, a stretch at exactly the guard's
  share, a break exactly the limit from the centre, a sample exactly 3 s before a break's end); times below
  zero and times no clock has; and each refusal by its whole message.

The made-up game is twelve bodies on a canvas of 9600 by 2000 pixels: three periods of five plays, a still
set-up before each drop, a walk to the next faceoff in each stoppage, two breaks that end at centre ice and
one stoppage inside the second period that is longer than the first break and ends at a faceoff dot, which is
what makes the centre-ice cue decide. `src/libs/shifts/testdata/play_stretches_cases.py` makes it by formula;
`testdata/PlayStretchesCases.h` makes the same game in C++ with the same integers; and
`testdata/play_stretches_cases.inc` is what the Python program answered. `//src/libs/shifts:play_stretches_cases_test`
holds the table to the script: the script still makes the game the table was written from.

The Python program is not part of the repository, so the table cannot be made by a test. To make it again,
with that program at hand:

```
python3 src/libs/shifts/testdata/play_stretches_cases.py rows /tmp/run.db
# the program's feature pass on /tmp/run.db, its detector on the features, and the 48 inputs of its
# feature builder saved with numpy: features.npz, result.json, inputs.npy
python3 src/libs/shifts/testdata/play_stretches_cases.py table features.npz result.json inputs.npy \
  > src/libs/shifts/testdata/play_stretches_cases.inc
```

A changed game needs the same change in `PlayStretchesCases.h`; the digest of the rows says whether the two
agree.

The made-up game does not tell the program's arithmetic from a simpler one: its signals are rounded to single
precision, and a sum that is off in its last place rounds to the same number nearly always.
`testdata/play_arithmetic_cases.py` looks for the numbers that do tell, and writes them with what numpy and
Python answer into `testdata/play_arithmetic_cases.inc`: 22 lists of numbers whose mean depends on the order
numpy adds in (one after the other below eight, eight running sums up to 128, halves above), six pairs of
speeds whose quartile, median or ninth decile depends on which end numpy interpolates from, and three runs
whose number of periods depends on the last place of Python's compensated sum of the stretches' lengths. The
script names the simpler ways it tells apart and stops if one of them is told apart by no row. It needs numpy
and Python 3.12 or later, which is why no test runs it:

```
python3 src/libs/shifts/testdata/play_arithmetic_cases.py > src/libs/shifts/testdata/play_arithmetic_cases.inc
```

## The solver

`src/libs/shifts/Solver*.{h,cpp}`, targets `//src/libs/shifts:solver_ground`, `:solver_model`,
`:solver_settings`, `:solver_front`, `:solver_paths`, `:solver_presence` and `:solver_lineup`. No Qt and
no GPU.

The solver turns a run's evidence and a roster into shifts: for each skater, from when to when he was on the
ice. It is three decoders that look at the same evidence in three ways, over one front end, and a skater is
shown in a second when two of the three show him. No decoder refines another; their wrong seconds are
different seconds, which is why the majority is better than any one of them.

- **Decoder T, "paths"**, asks who each tracked body is. It is described below.
- **Decoder P, "presence"**, asks, for each skater and second, how probably he is on.
- **Decoder L, "lineup"**, asks which five skaters of a team are on.

What exists today is the ground all three stand on, the front end, decoder T with the two roster
repairs that rest on it, and decoders P and L. The vote and the command that writes a shift list arrive
after them. So nothing here writes a document yet, and decoder T alone is no answer: where a player's number
is not read, it has nothing to name him by.

### What it takes

- **The evidence**, as `ReadEvidence` returns it. `MakeSolverEvidence` turns it into the arrays the decoders
  walk: the instants' times, each look with its tracker id, its 69 colour numbers and whether its box lies in
  the picture, the reads by reader and band, the ten-a-second tracks, the play and the periods. Times become
  seconds. **A read the scan marked as meeting something the run drew into its own picture is left out**: a
  digit of a scoreboard is no number on a sweater.
- **A roster**: two teams, each with the numbers its skaters and its goalies wear, 0 to 99
  (`SolverRoster`). The teams are called A and B, and nothing says which sweater is which: the solver finds
  that out. A number named twice counts once, and a goalie's number is no skater's of the same team. Goalies
  are listed so that their numbers are not taken for a skater's; no decoder gives a goalie a shift. The
  document that holds a roster arrives later; the solver takes numbers.
- **Settings**: `shifts.solver` of the baseline (below).
- **A model**: the numbers that were fitted on games whose shifts somebody had written down (below).

A read's text keeps its characters: `07` is not `7`, and a roster's 7 is read only as `7`.

### The front end

The front end decides two things for all three decoders.

**What a read is.** A reader gives a text and a confidence for each band of a look. For each reader in use
(`front.readers`) and each look, the bands are taken in the order `front.rules` names them, and the surer
band's text is the reader's; of two equally sure, the first band's. A band without a text has no
confidence. The text is a **read** when its confidence reaches the reader's floor (`front.min_confidence`).
With the shipped settings that is the stock reader alone, its `torso` and `band` crops, from confidence
0.65.

**Whose sweater a look shows.** Nothing is configured about colours. The solver learns them inside each
game from the reads themselves: a look whose read is a two-digit number that one team lists and the other
does not is labelled with that team. From the labelled looks' 69 colour numbers it fits a linear
discriminant between the two teams, and a look whose colour is whole then gets one number, the log-odds
that its sweater is team A's, scaled by `front.colour_temper` and kept inside `front.colour_look_cap`. A
look read both ways by two readers labels nothing. A look whose colour is not whole labels nothing either,
and its number is 0: it says nothing.

A team needs `front.colour_min_labels` labelled looks, 20. Where one has fewer, or every number is on both
rosters, **no colour model is fitted** and colour says nothing: the teams are told apart by the roster
alone, and a number both teams wear cannot be placed. The front end reports how many looks labelled each
team, whether a model was fitted, and how many of the labelled looks the model puts on their own label's
side.

The colour's labels depend on who is listed, so the front end is made again whenever the list of players
changes.

### Decoder T: bodies and stays

A tracker id is not a person: when two players pass, the tracker may hand one's id to the other. Decoder T
therefore does not trust an id across a contact.

1. **Segments.** Two boxes of one ten-a-second sample that overlap by `paths.iou_cut` of their union, 0.3,
   are in contact. An id's contact samples that lie `paths.contact_merge_s` or less apart are one contact,
   with the samples between them. Every id is cut wherever it goes into or out of a contact. A piece is a
   **segment**: one body, as far as the tracks can say.
2. **Chains.** An id's next segment is probably the same body: at `paths.p_stay_into`, 0.95, going into a
   contact and at `paths.p_stay_out`, 0.9, coming out of one.
3. **Standing still.** A body whose centre and feet stay inside 0.6 of its height for ten seconds, most of
   them in play, is standing: a goalie, a player in the penalty box, a bench in view. A segment that stands
   through its play is no skater, whatever number is read on it (`paths.park_*`).
4. **Looks.** A look belongs to the segment of its id that holds its time.
5. **What a look says.** A read of a two-digit number other than 10 weighs for the player who wears it: more
   when the reader is sure (`paths.conf_hi`, 0.95), and, for the stock reader, a little even under its floor
   (`paths.conf_min_stock`, `paths.w2_stock_min`). All reads of one number on one segment weigh at most
   `paths.w_segment_cap`. A one-digit number and a 10 are weak: readers give them where only half a number
   shows. They are weighed by how often the reader gives them, in this game, on bodies that are surely
   somebody whose number shares no digit with them (`paths.hit_rate`, `paths.w1_*`, `paths.sure_body`).
6. **Colour.** The log-odds of a segment's looks are summed, kept inside `paths.colour_segment_cap`, and
   count for the players of that team and against the other's.
7. **Who each segment is.** Each segment is one of the listed players, or nobody of the roster (an official,
   a player the roster lacks), which is `paths.p_other`, 0.3, before anything is read. Reads, colour and
   standing still are weighed, and what is read on one segment counts for the segments chained to it. The
   result is a probability for each segment and player, exact for the chain model.
8. **Stays.** A skater's segments at probability `paths.node_min`, 0.5, or more are sightings of him. In
   time order they are joined into a stay when they overlap, when both lie in one stoppage, or when both lie
   in one play stretch and are probably one stay: the further apart, the less probably
   (`paths.same_stay_g50_s`, `paths.same_stay_slope_s`, `paths.bridge_min`).
9. **Where a stay begins and ends.** A stay first seen within `paths.snap_start_s`, 22 s, of a faceoff began
   at the faceoff; one first seen later in play began there, as a change on the fly. A stay last seen in
   play lasts to the whistle, unless a team-mate came on on the fly more than `paths.exit_entry_after_s`
   after it was last seen: then it ends `paths.exit_lag_s`, 3.5 s, after he came. A stay seen in a stoppage
   begins or ends where it was seen. A stay under probability `paths.extend_min`, 0.7, is not moved.
10. **Shifts.** Stays shorter than `paths.min_shift_s` are dropped; stays that touch, or that only a stoppage
    separates, are one shift.

### Numbers the roster lacks, and the numbers they replace

A scoresheet is typed before the game. It can print a number nobody wears where another is worn. Decoder
T's first result is used to repair that, before any decoder gives its answer:

- **A number is discovered** when the stock reader keeps giving a two-digit number that a team does not
  list, on bodies of that team's colour, and no listed number explains it: at least
  `paths.discover_min_looks` looks at confidence `paths.discover_confidence` or more, on at least
  `paths.discover_min_segments` bodies with two such looks each, each body's colour at
  `paths.discover_colour` for that team; at most `paths.discover_max_explained` of the looks on bodies that
  are already a listed player; no listed one-digit team-mate whose digit it holds read on those bodies too
  often; and, where the other team lists the number, enough looks beside those on the other team's colour.
  Numbers are added one at a time, the most read first, at most `paths.discover_rounds`; after each the
  front end and the decoder are run again, because the next candidate may have been this one misread. A
  discovered number is added at the end of the list, as a skater.
- **A listed number is replaced** for each number discovered on a team: among that team's listed two-digit
  skaters whose stays by decoder T last `paths.replace_max_stay_s`, 60 s, or less in all, the one seen
  least is taken off the roster (the shortest stays first, then the fewest instants that read him, then the
  smaller number).

Both are reported: the numbers discovered, with how many looks and bodies spoke for each, and the numbers
taken off. A person should confirm them. Setting `paths.discover_min_looks` to 0 switches discovery off, and
nothing is replaced then.

### The settings and the model

Each number that was tuned or fitted is in one of two places. Numbers that are part of the method itself
and were not tuned stand in the code: for example a look's 0.051 s of slack and 0.26 s of reach around a
segment, the 0.8 of a window that its rows have to span and the fifth row at which a window is tried, the
half second by which a stay is moved past a faceoff and a whistle, and the 0.1001 s between two samples of
the tracks.

**Set by hand or by a sweep: `shifts.solver` of `configs/baseline.yaml`.** The keys are named as the
measured program named its parameters, a block a part: `shifts.solver.front`, `shifts.solver.paths`,
`shifts.solver.presence` and `shifts.solver.lineup` today. `ResolveSolverFrontSettings`,
`ResolveSolverPathsSettings`, `ResolveSolverPresenceSettings` and
`ResolveSolverLineupSettings` read them, and
`ResolveSolverModelId` reads `shifts.solver.model`. Nothing has a value of its own in the code: a key that
is missing is refused by its name, and so is one that is not what it has to be, with what it has to be. A
number is written in digits, with a point where it has a fraction, and in no other way: no sign, no
exponent, no zero before another digit. Where a key's numbers may carry a minus sign, its decoder's section
below says so. The baseline says in a line or two what each key is.

| block | keys | what they are |
| --- | --- | --- |
| `front` | `readers`, `rules`, `min_confidence.<reader>` | which readers and bands are used, and from which confidence a text is a read |
| `front` | `colour_ridge`, `colour_min_labels`, `colour_temper`, `colour_look_cap` | the colour model: the ridge of its discriminant, the labels a team needs, the scale and the bound of a look's log-odds |
| `paths` | `iou_cut`, `contact_merge_s` | where an id is cut |
| `paths` | `p_stay_into`, `p_stay_out`, `p_other` | the chains, and how probably a body is nobody of the roster |
| `paths` | `park_window_s`, `park_range_bh`, `park_play_share`, `park_penalty` | what standing still is, and what it counts against a skater |
| `paths` | `conf_hi`, `w_segment_cap`, `conf_min_stock`, `w2_stock_min` | reads of two-digit numbers |
| `paths` | `hit_rate.<reader>`, `invented_floor`, `rate_prior_looks`, `w1_scale`, `w1_cap`, `w1_hi_bonus`, `sure_body` | reads of one-digit numbers and of 10 |
| `paths` | `colour_segment_cap` | a segment's colour |
| `paths` | `discover_confidence`, `discover_min_looks`, `discover_min_segments`, `discover_colour`, `discover_max_explained`, `discover_digit_ratio`, `discover_other_team_share`, `discover_rounds` | numbers the roster lacks |
| `paths` | `replace_max_stay_s` | listed numbers a discovered one replaces |
| `paths` | `node_min`, `same_stay_g50_s`, `same_stay_slope_s`, `bridge_min`, `extend_min`, `snap_start_s`, `exit_lag_s`, `exit_entry_after_s`, `min_shift_s` | from a player's segments to his stays and shifts |

The solver knows two readers by name, `stock` and `pinned`: the stock reader is the one the product scans
with, and the names are the ones the evidence's reads carry. A reader or a band in use that the evidence
neither declares in its meta rows (`reader.<name>`, `band.<name>`) nor has a read of is refused by name. The
second reader's keys and weights are there because the solver was measured with one reader and with two; the
shipped list of readers is the stock reader alone.

**Fitted on labelled games: the model, `src/libs/shifts/models/solver-v1.json`.** It holds, for all three
decoders, what was measured on games whose shifts had been written down by hand: decoder T's weights of a
two-digit read (`w2_stock`, `w2_pinned`, `w2_agree`), decoder P's table of sighting rates, decoder L's four
tables by age, and the weights of a shift's and a candidate's confidence. Each block says where its numbers
come from, and the file says which games by their role: three development games and three validation games,
with two more kept apart and scored once after every number was fixed. The file is embedded when the
library is built. `LoadSolverModel("solver-v1")` answers it, an id the build does not hold is refused by
name, and a member that is missing or is not what it has to be is refused by its name: a table by age that
does not ascend or holds no probability, a rate that is not above 0, a weight of a read that is below 0
(a read counts for its number, and is counted where it weighs more than nothing). The rate table and
the confidence weights are for about two looks a second of the stock reader: another look rate or another
reader needs them fitted again.

### What they get wrong

Decoder T is one of three, and these are its own limits; the vote exists because of them.

- **A player whose number is not read is not named by it.** A bare back, a number hidden by a fold, a
  one-digit number on a dark sweater: decoder T has no sighting of him, and the other two decoders have to
  place him from who else is on.
- **Two numbers read often on one body leave it unnamed.** The reads of one number on one segment count up
  to a cap; a body on which a second number is misread often reaches the cap for both, and neither player
  is probable enough to be a sighting.
- **A change on the fly is found late.** The leaving player is hardly read in his last seconds, and his
  stay is ended when the player who came for him is first seen, not when he left.
- **A roster line for somebody who is not there** stays, unless a discovered number takes its place. And a
  discovered number is a suggestion: a misread that passes every test above would be added.
- **A number worn on both teams** is placed by colour alone; the few looks of a body that get the other
  team's colour go to the other team's player.
- **Without a colour model**, where both teams list the same numbers, decoder T names nobody whose number
  both teams list.
- **A detector that boxes one body twice** makes contacts everywhere, so segments are short and reads are
  spread thin.
- **The play detector's mistakes are inherited**: a stay is moved to a faceoff and a whistle that the play
  detector found.
- **Five skaters a team are not assumed here**: decoder T is content with three or seven players of a team
  at once. The other two decoders know better.

### The port

The front end and decoder T are a port of a Python program written with numpy, and they are held to that
program, not to a description of it.

- The rules that order and round are the program's: halves go to the even number, a tie goes to the first
  of equals, a sort keeps the order of equals, an interval `[start, end)` covers second `s` when
  `start <= s + 0.5 < end`, a stretch of play is play from its rounded start up to its rounded end, a time
  in a stoppage belongs to the stretch before it. `SolverGround.h` holds the ones that are functions, each
  with its test.
- The targets are compiled with `-ffp-contract=off`, as the play detector is.
- So the segments and each look's segment are the program's **bit for bit**. The colour values and the
  probabilities are not: the program solves the discriminant's 69 equations and multiplies through a linear
  algebra library, and has exponentials and logarithms of its own; here the equations are solved by a
  Cholesky factor and sums are taken in order. A look's colour value differed by at most 0.0000000001 and
  a probability by at most 0.000000000003 on three recorded games, and no decision differed. The count of
  reads on a segment and a shift's two bounds have no such arithmetic in them (a bound is a sum or a
  difference of the tracks' times and the play's): they are the program's bit for bit wherever the
  probabilities fall on the same side of the method's thresholds, as they did in each comparison made.
- Three things are done otherwise than the program does them, on purpose. Tracker ids are ordered as the
  unsigned numbers they are, which is the program's order for every id below 2^63. A look is matched to a
  segment by comparing its id and its time, where the program compares one number made of both, which loses
  the time's last microsecond. And the seconds a listed skater's shifts last in all, which say who makes
  room for a discovered number, are added in the shifts' order. The program's own sum corrects the rounding
  of some of its additions and not of others, by a rule that is an accident of how it holds its numbers. The
  two totals differ in their last place at most, which decides something only where a total equals the
  limit, or another total, to that place.

Held against the program outside the repository, on three recorded games, each with the roster of numbers
worn and with a scoresheet's roster, with one reader and with two: twelve comparisons. Decoder T's seconds
for every skater were the program's in every one of them, 1,546,196 cells of skater and second in all, and
so were the numbers discovered and replaced, the labelled looks and the agreement of the colour model.

On one thread the front end and decoder T take between a tenth and half of a second for a game of an hour
to an hour and a half, with 27,000 to 47,000 segments; reading the evidence file and making the arrays
takes under a second, and the process holds up to 350 MB at its largest, most of it the evidence as it is
read.

### Tests, and making the table again

All on made-up numbers.

- `//src/libs/shifts:solver_ground_test`: the rounding, the first of equals, the seconds an interval
  covers, the play clock at a faceoff's and a whistle's own time, the roster's order, what is taken of an
  evidence and each thing it refuses.
- `//src/libs/shifts:solver_model_test`: each number of solver-v1 by its value, an id the build lacks, and
  each member a model's text can lack or hold wrongly, by its name; a weight of a read below 0, and at 0.
- `//src/libs/shifts:solver_settings_test`: the baseline resolves to the numbers the measured program ran
  with; each key missing, written as a list, a map, a signed number, an exponent, with a zero in front, and
  at and beyond both ends of what it may be, by its whole message.
- `//src/libs/shifts:solver_front_test`: which band's text is a read, a tie included; which looks label a
  team; a colour model of one colour number against its arithmetic done by hand; how many labels are
  enough; a colour number that never varies, the last of the 69 too, with a ridge and without; whose reads
  are a player's with and without a colour model.
- `//src/libs/shifts:solver_paths_test`: each rule of decoder T at the number where it turns, on tracks,
  looks and beliefs made by hand: a contact at exactly the cut and a little under it, contacts five and six
  steps apart, a body that drifts by exactly 0.6 of its height, a look 0.248 s and 0.258 s into a cut, a
  read at each confidence where its weight changes, the chain's probabilities against counting every
  assignment, chains of 400 and of 1,200 segments whose numbers would run out if what a segment says were
  not brought to a sum of 1, a weak number's weight against its formula, each test of a discovery at its
  number and one short of it, who makes room for a discovered number and who never does, sightings 36 and
  37 s apart, a stay first seen 22.0 and 22.1 s after a faceoff, an entry a second and just over a second
  after a stay was last seen, a stay of 3 s and of 2.999 s. Where a rule turns on two numbers being equal
  (a window's rows spanning exactly 0.8 of it, a look exactly between two segments, a posterior exactly at
  what is asked for) the case says so and checks that they are equal to the bit.

`solver_front_test` and `solver_paths_test` also hold the port to the program on made-up games.
`src/libs/shifts/testdata/solver_cases.py` makes 20 games by formula: two teams of ten skaters in two lines
that take turns, tracked ten times a second and looked at twice a second, read in bursts. Each game is one
thing the solver has to get right: a number worn by both teams, a change on the fly, a roster line nobody
wears, a number the roster lacks, two of them, a listed number that is read now and then and never worn, a
player who is never read, a goalie in his crease, a standing body that reads a skater's number, a
team-mate who is misread, a one-digit number and a 10, few reads, two teams with the same numbers, an empty
roster, no play, a short bench, a second reader that reads nothing and one that reads, sweaters that are
nearly alike. `testdata/SolverCases.h` makes the same games in C++ with the same integers, and
`testdata/solver_cases.inc` is what the Python program answered for 22 runs of them: the labelled looks,
the agreement and the summed colour values; the segments and each look's segment by digest; the counted
reads by digest and the probabilities by a weighted sum; the numbers discovered and replaced; and for every
skater the instants that read him and decoder T's shifts, their bounds by digest. `solver_paths_test` then
checks, on the same games, what each was made for: the claims of the Python program's own test, as far as
they are decoder T's. `//src/libs/shifts:solver_cases_test` holds the table to the script: the script still
makes the games the table was written from.

The Python program is not part of the repository, so the table cannot be made by a test. To make it again,
with that program at hand: `python3 src/libs/shifts/testdata/solver_cases.py games` prints the runs, their
games and their rosters; the program's front end and first decoder are run on each, with its discovery and
replacement; and `python3 src/libs/shifts/testdata/solver_cases.py table RESULTS.json` writes the table
from what it answered. A changed game needs the same change in `SolverCases.h`; the digest of each game
says whether the two agree.

### Decoder P: presence

`src/libs/shifts/SolverPresence.{h,cpp}`, target `//src/libs/shifts:solver_presence`. No Qt and no GPU.

Decoder P follows no body. It asks of each skater, second by second, how probably he is on the ice, from
four things it knows about hockey: a number read on a body is a sighting of its player; a stay on the ice and
a rest last about so long; five skaters of a team are on; and team-mates change together, in lines that
stay together. It starts from the front end and the list of skaters that decoder T's roster repairs left
(`SolvePaths`), so all three decoders speak of the same players.

1. **Sightings.** A read counts here whether its number is on the roster or not, as long as it reaches its
   reader's floor: a number nobody wears still says that the body shows another number. Reads of one number
   on one tracker id that lie `presence.chain_gap_s`, 5 s, or less apart are one **sighting**. It has its
   reads, how many of them the stock reader gave, and a colour: the colour values of its looks summed and
   kept inside `presence.colour_sighting_cap`. `07` and `7` are one number here: a sighting is of what the
   text is worth.
2. **A contested sighting is dropped.** Where another number is read on the same id from
   `presence.contest_margin_s`, 5 s, before the sighting to 5 s after it, and one such number has more reads
   there than the sighting has, the sighting is a misread and counts for nobody. Only the reads that can be
   trusted contest: those of a two-digit number other than 10, and those the stock reader gave.
3. **What a sighting says.** A skater's sightings are those of his number. Each weighs by how probably its
   sweater is his team's: the logistic of its colour; without a colour model, 1 for a number only his team
   lists and a half for a number both list. A sighting has a **mark**: its reads (1, 2, 3 or more) and how
   many of them were the stock reader's (0, 1, 2 or more). The model holds, for each mark and for three
   classes of number (two digits other than 10; 10; one digit), how many such sightings a second come of a
   player who is on, and of one who is off. A sighting speaks for its skater by the ratio of the two, spread
   over its seconds; a second of a period that no sighting covers speaks a little against him, by the
   difference of all the rates. A sighting of three reads or more of a two-digit number, two of them the
   stock reader's, comes a hundred times as often of a player who is on as of one who is off; a single read
   of a one-digit number by the stock reader 1.6 times as often, and one by the other reader as often of
   either.
4. **Periods.** A period counts from `presence.period_lead_s`, 30 s, before its detected start to
   `presence.period_tail_s`, 10 s, after its end. Outside the periods no absence counts against anybody,
   and nobody is shown. Where no period was detected every second counts.
5. **Stays and rests.** A skater is a chain that is on or off. A stay lasts `presence.shift_mean_s`, 82 s,
   on average, and a rest as much longer as he is more often off than on, which follows from how many
   skaters his team lists against the `presence.skaters_on`, five, it has on. A stay passes through
   `presence.shift_phases` phases and a rest through `presence.rest_phases`, so that neither ends as soon
   as it began. Changes are made cheap where they happen: `presence.boundary_at_stoppage`, four in five,
   fall into a stoppage. No change is more probable than `presence.switch_cap` in one second. The
   probabilities are exact for this chain.
6. **Five on the ice.** Each team has a price in each second of play. After each pass over the skaters it
   rises where the team's expected count is over five and falls where it is under (`presence.price_step`,
   `presence.price_step_halves_after`, inside `presence.price_bounds`), and a skater pays his team's price
   for being on in that second, divided by the seconds of the play stretch around it, so that the price is
   what a whole stretch costs; a stretch shorter than `presence.price_min_stretch_s` divides as one of that
   length. That is how a skater nobody reads gets ice time: his team is one short without him.
7. **Team-mates change together.** A skater's change is made more probable in the seconds in which
   changes of his team-mates are expected within `presence.sync_window_s`, 6 s, either way
   (`presence.sync_beta`, `presence.sync_damping`).
8. **A skater's own rates.** After the first round each skater's rates are scaled by what was seen of him:
   his sightings in play against what the model expected in the seconds without one
   (`presence.player_prior_sightings`, `presence.player_multiplier_bounds`). A player whose number the
   readers like is expected to be sighted more often, and his silence then says more.
9. **Lines.** In the last rounds the team-mates the readers know well tell about the others: a skater
   with a two-digit number other than 10 and sightings of two reads or more that weigh
   `presence.mate_source_min_sightings` in all. From the round before, the decoder measures how often such
   a team-mate is on while a skater is on and while he is off, and then counts the team-mate's being on,
   or off, for or against the skater (`presence.mate_weight`, `presence.mate_clip`,
   `presence.mate_smoothing_s`, `presence.mate_damping`).
10. **Rounds.** Two rounds, and `presence.mate_rounds` more in which team-mates count, of
    `presence.price_iterations` passes each: 120 passes with the shipped settings.
11. **Its answer.** A skater is shown in a second where his probability reaches `presence.on_threshold`,
    0.45, inside a period. The vote takes those seconds after its own clean-up (`CleanedMask`: a hole of a
    few seconds between two shown pieces is closed, then a piece of a few seconds is dropped; the two
    numbers are the vote's and arrive with it), and the probabilities themselves for a shift's confidence.

`SolvePresence` is the decoder; `PresenceMask` gives a skater's seconds as the vote takes them. Each step is
a function of its own with its test (`PresenceSightings`, `SkaterSightings`, `SkaterLogOdds`,
`PresencePosteriors`, `MovePresencePrice`, `PresenceSync`, `SkaterMultipliers`, `IsMateSource`, `MateSays`
and the smaller ones beside them). It can be stopped between two passes. It holds five numbers for each
skater and second, its answer among them: about 6 MB for thirty skaters and an hour and a half.

**Its settings** are `shifts.solver.presence` of the baseline, named as the measured program named them,
read by `ResolveSolverPresenceSettings` with the rules of the other blocks. Two keys hold a pair of bounds,
written as a list of two numbers, the lower first; `price_bounds` is the one key of `shifts.solver` whose
numbers may carry a minus sign. One parameter of the measured program is no key: its `support_min_lr` fed a
list that nothing read. **Its fitted numbers** are the model's `presence.rate_init`: the table of sighting
rates, 48 numbers.

| keys | what they are |
| --- | --- |
| `chain_gap_s`, `contest_margin_s`, `colour_sighting_cap` | what a sighting is, what contests one, the bound of its colour |
| `shift_mean_s`, `shift_phases`, `rest_phases`, `skaters_on` | how long a stay lasts, the phases of a stay and of a rest, the skaters a team has on |
| `boundary_at_stoppage`, `switch_cap` | where changes fall, and the most probable a change is in one second |
| `period_lead_s`, `period_tail_s` | the seconds before and after a detected period that belong to it |
| `price_iterations`, `price_step`, `price_step_halves_after`, `price_min_stretch_s`, `price_bounds` | the passes of a round, and the price that holds a team's count |
| `sync_beta`, `sync_window_s`, `sync_damping` | team-mates changing together |
| `player_prior_sightings`, `player_multiplier_bounds` | a skater's own rates |
| `mate_weight`, `mate_clip`, `mate_smoothing_s`, `mate_source_min_sightings`, `mate_rounds`, `mate_damping` | what well-read team-mates tell |
| `on_threshold` | the probability from which a skater is shown |

**What the decoder refuses**, by name: a model whose table holds a rate that is not above 0; settings with
no phase for a stay or a rest; and phases that would pass more than once a second, which is more phases of
a stay than its mean seconds, or more phases of a rest than a team's mean rest has seconds. The last depends
on the roster: a team that lists few skaters rests briefly.

**What it gets wrong.**

- **A change on the fly.** The chain prefers changes at stoppages, and a leaving player is hardly read in
  his last seconds. In the made-up game with one change on the fly, decoder P keeps the player who left
  on for 26 of the 27 s that are left of that play stretch, and shows the one who came for him in the
  last of them alone. Decoder T is the one that sees an entry on the fly.
- **It does not know standing from skating.** A goalie whose number is read as a skater's, a player in the
  penalty box: their sightings count like any other. Decoder T refuses them.
- **Five are always assumed.** In a penalty kill one of the shown skaters is wrong, and with a sixth
  skater on the ice one is missing.
- **A roster line for somebody who is not there** can be given ice time where his team is short, because
  the price fills the count with whoever is listed.
- **A sighting is of a tracker id.** Reads of a number on one id five seconds apart are one sighting, also
  where the id passed to another body in between.
- **A number worn on both teams** is placed by colour; without a colour model its sightings count half for
  each team's player, and both are shown alike.
- **A period found wrongly** moves what counts: a minute outside the detected periods has no absence and
  nobody shown.
- **The rate table is for one look rate and one reader**: about two looks a second of the stock reader.

**The port.** Decoder P is held to the Python program as the front end and decoder T are, with the same
rules of rounding and order and with `-ffp-contract=off`.

- The sightings are the program's **bit for bit**: which reads are one, their times, their counts and what
  contests them. So are the seconds a sighting covers.
- A sighting's colour is taken as the program takes it, as the difference of two running sums over all
  reads, and a skater's share of a sighting, where his own rates are scaled, likewise. The sums' rounding
  decides something there: a sighting whose looks' colours cancel is his team's or not by it.
- Every other sum is taken in order, where the program's are taken in pairs or by a linear algebra
  library, and the exponentials and logarithms are the platform's. The probabilities therefore differ in
  their last digits: by at most 1.2e-15 on the made-up games and by at most 3.2e-13 on three recorded
  games.
- Done otherwise than the program does, on purpose: tracker ids are ordered as the unsigned numbers they
  are; a text of nothing is no read whatever the floor, where the program stops with an error once a
  floor of 0 lets one through; a grid shorter than the window of the sync is solved, where the program
  stops; and the refusals above, where the program computes on with probabilities over 1.

Held against the program outside the repository, on three recorded games of 61 to 84 minutes, each with
the roster of numbers worn and with a scoresheet's roster, with one reader and with two: twelve
comparisons, of 26 to 31 skaters and of 109,920 to 144,043 cells of a skater and a second, 1,546,196 cells
in all. In each of the twelve the program was run beside the port. The sightings, 4,162 to 18,415 of them,
were the program's bit for bit; the seconds shown were the program's in every cell, before the vote's
clean-up and after it; and the nearest that a probability of the program came to the threshold was 4.5e-7,
over a million times what the two differ by. For the six comparisons with the roster of numbers worn the
program's answers are kept: the kept seconds were the port's in every cell, and so were the kept
probabilities, which are in single precision, with the port's rounded to it.

On one thread decoder P takes about a second for a game of an hour to an hour and a half with 26 to 31
skaters, where the program takes 11 to 16 s. The process's largest size is unchanged by it: the evidence
as it is read is larger than anything the decoder holds.

**Tests, and making the table again.** All on made-up numbers.

- `//src/libs/shifts:solver_presence_test`: each rule at the number where it turns, on looks, reads and
  probabilities made by hand: reads exactly 5 s apart and one step of a double more; a contesting read
  exactly at the window's ends and one step outside; which reads contest; the marks; a sighting's weight for
  each team, at exactly a half, and without a colour model; what a second with and without a sighting says,
  inside a period and outside; the chain's probabilities against counting every way a chain of up to eight
  phases can pass through its seconds, a chain of twenty thousand seconds, chains whose numbers run to the
  ends of what a double holds, and the bound of 40 at one step of a double either side; a team's share on
  the ice at both of its bounds; where changes fall at one second in a thousand and in a thousand and one;
  the price at and beyond its bounds; the sync's window at the grid's ends; who is a source at exactly ten
  sightings; what a team-mate tells at its bounds; a skater's own rates at both bounds; the clean-up of a
  mask hole by hole; the decoder stopped at a chosen pass; and each thing it cannot run with, by its whole
  message.
- The same test holds the port to the program on the made-up games of `solver_cases.py`.
  `src/libs/shifts/testdata/solver_presence_cases.py` names 31 runs: the 22 of `solver_cases.py` with the
  baseline's settings, one whose play begins in the grid's first second, and 8 that change decoder P's
  settings (no mates, no sync, no source, a chain of one phase each and of eleven, periods that leave
  seconds out, and two that move 26 of the 28 keys each, so that each of the 28 is at another value in
  one run at least). The decoder runs in 30 of them; the one with an empty roster has nobody to solve for.
  `testdata/solver_presence_cases.inc` is what the Python program's decoder P answered for each: the
  sightings by digest; for every skater his sightings, his covered seconds, his own multipliers, the sum of
  his probabilities, plain and weighted by the second, and the seconds he is shown, before and after the
  vote's clean-up, by digest. The table also says how near a probability came to the threshold, and the
  test refuses a table in which one came nearer than two programs may differ. It then checks what the
  cases were made for, as far as that is decoder P's: every skater of two lines shown exactly as he plays;
  a number worn by both teams shown for each in its own stretches; a listed number nobody wears shown in
  no second; a player who is never read shown all the same, from the count and his line; a second reader
  that reads nothing changing nothing.
- `//src/libs/shifts:solver_presence_cases_test` holds the table to the script: its runs and the settings
  each changes.
- `//src/libs/shifts:solver_settings_test` has the block's rows: each key against the number the measured
  program ran with, missing, malformed and at both ends of what it may be, and the two pairs of bounds.

To make the table again, with the Python program at hand: `python3
src/libs/shifts/testdata/solver_presence_cases.py runs` prints the runs with the settings each changes;
for each, the program's front end, first decoder, discovery and replacement are run on the game of
`solver_cases.py`, then its decoder P with those settings and its clean-up; and `python3
src/libs/shifts/testdata/solver_presence_cases.py table RESULTS.json` writes the table from what it
answered.

### Decoder L: the set of five

`src/libs/shifts/SolverLineup.{h,cpp}`, target `//src/libs/shifts:solver_lineup`. `SolveLineup` takes the
front end `SolvePaths` returns and answers, for each skater, his stays on the ice.

Decoder L does not ask who a body is or whether one player is on. It asks **which five skaters of a team
are on**, and answers for the five together. A state is a set of five of the team's skaters, and the
decoder finds the best sequence of sets through the game among all of them: 1,287 sets for a team of 13,
15,504 for a team of 20.

1. **Steps.** A period is taken from `lineup.pre_period_s`, 20 s, before its first faceoff, where the line
   that starts stands waiting, to its last whistle. It is cut into steps of `lineup.step_seconds`, 1.9 s:
   four instants at two looks a second. A step never crosses a faceoff or a whistle.
2. **What may change the set.** Inside a play stretch the set changes by one player leaving and one
   entering, on the fly, before any step but the stretch's first. In a stoppage it may change freely,
   once: before the first step that begins `lineup.stop_change_after_s`, 1 s, or more after the whistle.
   Free means up to five swaps in a row, which is any other set. What is read in the rest of the
   stoppage then counts for the line of the next faceoff. A period begins with any set, at no cost.
3. **What a change costs.** The model's four tables by age say how likely a player who has been on for so
   long leaves at a stoppage, how likely one who has rested for so long enters at one, and the same two
   for a second of play. A long shift makes leaving cheap and a long rest makes entering cheap. A step in
   which nobody changes counts for every player staying where he is. A swap on the fly costs
   `lineup.fly_extra_cost` more (it is below 0: less), and less still within `lineup.fly_burst_window_s`
   of the last one, because changes on the fly come in bursts (`lineup.fly_burst_bonus`). Leaving on the
   fly costs more for a player whose number was read a moment ago (`lineup.fly_exit_recent_s`,
   `lineup.fly_exit_recent_cost`): a player who leaves is hardly read in his last seconds.
4. **What speaks for a set.** An event is a look, inside a step, whose read is a skater's number of either
   team. It counts for a team by how probably the look's sweater is that team's. A player on the ice is
   read as his own number at a rate of his own, as a number that differs from his in one of two digits at
   a small share of it (`lineup.confuse_sub`), and as one digit of his two (`lineup.confuse_trunc`).
   Every number also has a background rate, whoever is on. A read of a number speaks for the sets that
   hold its wearer by how much more often it is read while he is on. As far as the look is the other
   team's, the read is explained by the other team's set instead.
5. **Silence.** A player on the ice who is not read costs his set a part of his rate, an instant
   (`lineup.silence_weight`), and less the longer he has gone unread (`lineup.silence_shape`), so that a
   player who is hard to read is not dropped for it.
6. **Three decodes.** The rates are not known beforehand. The first guess takes a fixed share of a
   number's reads for background (`lineup.bg_share_two_digit`, `lineup.bg_share_weak`, never under
   `lineup.bg_floor`) and gives the rest to its wearer. After a decode a number's background is its rate
   while its wearer is decoded off the ice, and his own rate is what it has more while he is decoded on,
   pulled to the first guess with the weight of `lineup.rate_prior_instants` instants. The decoder decodes,
   measures, decodes, measures and decodes; the third decode is its answer. Team A is decoded before team
   B each time, each with the other's latest sets; the first time, team A with nothing known of team B's.
   With two readers a reader's rates are measured on a
   decode made with the other reader alone, so that what a reader invents cannot confirm itself, and the
   third decode uses both. A reader that reads nothing in the game is left out.
7. **Lines.** From the second decode on, two players who were decoded on the ice together more often than
   chance count for each other: for each second of play, `lineup.line_weight` times the logarithm of how
   much more often, smoothed by `lineup.line_smooth_s` seconds and kept inside `lineup.line_clip`. Only
   stays whose own reads are worth `lineup.line_min_evidence` count for it. This is how a player whose
   number is never read is placed: with the line he is on with.
8. **The answer.** A player's stay runs from the start of the first step that has him in his team's set to
   the end of the last, inside one period.

A team with fewer than five skaters is filled with placeholders nobody can read; they are never part of
the answer. A team with more than `lineup.max_skaters`, 20, keeps those whose number is read at the most
instants on looks of its colour, the earlier in the roster of equals; the others are named in
`SolverLineup::left_out` and get no stay from this decoder. The decoder has an answer whenever there is a
skater and an instant (`SolverLineup::ran`); where it then finds no period with play, its answer is that
nobody is on, and that counts in the vote.

`shifts.solver.lineup` holds its 23 keys, read by `ResolveSolverLineupSettings` as the other blocks are.
One of them has a sign, `fly_extra_cost`, and is written with a minus where it is below 0; no other key
of the block takes one. Two are lists of two numbers, `fly_exit_recent_s` and `fly_exit_recent_cost`.
`max_skaters` is 5 to 25: a team of 25 has 53,130 sets, and the decoder keeps where each set came from
in sixteen bits. The four tables by age are fitted and are the model's (`lineup` of `solver-v1.json`), and
`SolveLineup` refuses by name a table or a setting it cannot run with: a table without a knot, with knots
that do not ascend or with a value that is no probability between 0 and 1, a divisor at 0
(`fly_enter_ref`, `line_smooth_s`, `bg_floor`, `rate_prior_instants`, `silence_shape`), a `max_skaters`
outside 5 to 25.

| keys | what they are |
| --- | --- |
| `step_seconds`, `pre_period_s`, `stop_change_after_s` | the steps, where a period begins, and when a stoppage's free change comes |
| `fly_enter_ref`, `fly_extra_cost`, `fly_burst_bonus`, `fly_burst_window_s`, `fly_exit_recent_s`, `fly_exit_recent_cost` | what a swap on the fly costs beside the tables |
| `rest_at_period_start_s` | the rest everybody is taken to have had when a period begins |
| `line_weight`, `line_smooth_s`, `line_clip`, `line_min_evidence` | the line prior |
| `confuse_sub.<reader>`, `confuse_trunc.<reader>` | how often a player is read as a number that looks like his |
| `bg_share_two_digit`, `bg_share_weak`, `bg_floor`, `rate_prior_instants` | the first guess of the rates, and how far a measured rate is pulled to it |
| `silence_weight`, `silence_shape` | what an instant without a read costs |
| `max_skaters` | the most skaters of a team the decoder takes |

### What decoder L gets wrong

- **It always shows five.** During a penalty one shown player is not on, and with an empty net one who is
  on is not shown. Team strength is not in the evidence.
- **A player who is never read is placed by his line.** That is right where lines are steady. Where two
  such players of a team could each fill a place, nothing that is read tells them apart: how long each
  has been on or off decides, and between two who are level in that too, the order of the sets.
- **A change on the fly is found late.** The set changes when the reads of the player who came on begin to
  outweigh the silence of the one who left, a burst of reads later.
- **It does not know standing from skating.** A body that stands still all game and reads a skater's number,
  a goalie whose 1 is read as 11, is that skater to this decoder for as long as it is read.
- **A roster line for somebody who is not there** can be given a place nobody else is read into. He is
  never read, so only this decoder and decoder P can show him, and the vote shows him where both do.
- **Too long a roster** loses the skaters read least: they get nothing from this decoder, and only the
  other two can show them.
- **It answers only inside periods**, from twenty seconds before a period's first faceoff to its last
  whistle, and its steps hang on the faceoffs and whistles the play detector found.
- **A look whose colour is wrong** hands its read to the other team's set. With a number both teams wear
  that is a read of the other team's player.
- **A few reads of a number can be taken for a team-mate's.** A player is read as a number one digit away
  from his at a small share of his own rate. Where a team-mate with such a number is read much, that share
  explains a few reads of the first number, and its wearer is not shown for them.

### Decoder L: the port

Decoder L is a port of the measured program's decoder, as the front end and decoder T are, and is held to
that program.

- **Ties.** A period begins with every set at the same score, and two sets that differ in players nobody
  reads stay level. The first of equals is then taken in fixed orders: the sets of five and of four in the
  order of their members, a set of four's supersets in the order the sets of five lose their first member
  to it, then their second, and so on, and a swap replaces a set's score only where it is larger.
  `SolverLineupLattice` holds these, each with its test.
- **A stoppage's swaps.** A swap can take a set's member out and put him back. The set is then its own
  source and has not moved, but its score is higher wherever, at his age, the chance of leaving and the
  chance of entering add up to more than 1: by the model's tables, for a player who has been on from 69
  to 347 s. The program lets that count, and ends a stoppage's five swaps at the first that gives no set
  another source, whatever that swap did to the scores. The port does both: without that end a team of
  one set would gain five times in a stoppage what the program lets it gain once.
- **Sums.** Which of two sets is better can hang on a sum's last place, so the decoder adds what that
  program adds in that program's order. A row of values is added the way its array library adds one
  (`LineupSum`: under eight values in order; up to 128 in eight interleaved partial sums that are added
  in pairs, then the rest in order; more by halves). A column, a count with weights and the affinities
  of a set's pairs are added one after the other. The seconds since a player came on are added step by
  step, because his age is their whole part; the instants since his last read are whole numbers and are
  kept as a count.
- **Two products** are done in a plain order: the rate of each number from each set, and the play time
  two players have together. The program multiplies them through a linear algebra library, whose order
  depends on the machine and on the sizes. Where it is another order, a value differs from the program's
  in its last place.
- **Exponentials and logarithms** are the C library's. The program's array library has vector versions
  of its own, which differ from the C library's in the last place for a few values in a hundred. Run both
  ways, the program gave the same sets for every step of the made-up games here, and the same seconds for
  every skater of the recorded games it was compared on.
- What the decoder reads from the front end, each look's colour value, is not the program's to the bit
  (above), so the rates it measures differ from the program's in their last places. No decoded set did.

Held against the program outside the repository, on three recorded games, each with the roster of numbers
worn and with a scoresheet's roster, with one reader and with two: twelve comparisons, each made against
the program run with the C library's exponentials and logarithms and again with its array library's own.
In every one the steps were the program's to the bit, the events were its events, and the set of every
step of each of the three decodes of both teams was its set: 166,848 sets in the twelve. So decoder L's
seconds for every skater were the program's, 1,546,196 cells of skater and second, and its 4,852 stays
the program's bound for bound. The scores each decoded period ends with, the best set's and all sets'
added, were the program's to within 3 parts in 10^15 in each of the 216 periods. With the rosters of
numbers worn, the seconds are also those the program stored when it was measured: 769,434 cells.

On one thread decoder L takes 2 to 7 s for a game of 61 to 84 minutes with 26 to 31 skaters; the
program's takes 5 to 16 s on the same machine. It holds, for the team it is decoding, about 60 bytes for
each set and player with one reader in use and 75 with two, and, for the period it is walking, two bytes
for each set and each step a change stands before: by those sizes about 16 MB for a team of 17 in a
period of 900 steps, and about 90 MB for a team of 20 whose whole game of 2,600 steps is one period. In
the comparisons above the process's peak, 220 to 340 MB while the evidence is read, was the same with
decoder L as without it.

`//src/libs/shifts:solver_lineup_test` holds, on games made by hand: how a period is cut into steps, each
rule at the number where it turns (a step of 2.5 instants and of 3.5, a stretch that starts a millionth
and two millionths outside its period, the free change before the step that begins exactly as late as
asked and a little later); the order of a sum against the array library's own answers; a table by age at
and between its knots; the sets of five and of four and a set of four's supersets against sets counted
out; a swap with ties in both of its stages; a whole line changing at a stoppage; periods of one step in
which every set scores alike, a period whose score does not reach the next, and a period inside another;
what an event is, at the floor and below it; what a player is read as beside his own number; the first
guess of the rates and each measured rate against its arithmetic, a player decoded off for one instant
among them; which decode reads which reader; the affinity of two players over half a second of play, at
the clip and under the evidence it asks for; who is left out of a roster too long, ties included; each
refusal by its whole message; and that a stop is asked for once a step of every decode.

It also holds the port to the program on the made-up games of `solver_cases.py`.
`testdata/solver_lineup_cases.inc` is what the program's decoder L answered for 39 runs: the 22 of
`solver_cases.py`, and 17 of them with settings of the decoder, its tables by age or the game's periods
set otherwise (room for seven and for eight of a roster of ten, no line prior, a step of one instant,
steps of 4.2 s and of a minute, two and three periods, periods that overlap, a rest of 880 s at a
period's start, a burst window of a minute and of a second and a half, the evidence a stay needs for the
line prior at 40 and at 0, a clip of 0.3, a silence weight of a hundredth, and tables that turn at 0, 1,
2 and 3 s where the model's are level, walked a second at a time). For each run it has the steps and the
events by digest, the set of every step of each decode by digest, who is left out, every skater's stays
bound for bound, the summed rates, backgrounds and affinities, and what the sets were chosen by: for each
decode, the score the best set ends each period with and the sum of every set's, which the test holds to
a billionth of themselves. A digest says that a choice is the program's; the scores say so of the
arithmetic behind choices these games do not turn on. And the test checks what each game was made for, as
far as that is this decoder's: the claims of the program's own test.

The table is made by a tool beside the program, as `solver_cases.inc` is: for each run the program's
front end and its first decoder's repairs of the roster, then its decoder L with its parts wrapped so that
what passes through them is written down. A period's last scores never leave the program's decode, so
the tool runs a copy of that one function in which the two lines that close a period also keep the
scores, and takes them only where the copy decodes as the function itself does. The table was made with
the C library's exponentials and logarithms (the program's array library takes a setting of its
environment for that); made with the library's own, it has the same digests and the same scores, and one
sum of rates differs in its sixteenth digit.
