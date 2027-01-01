# Shift detection

Shift detection finds when each player is on the ice from a finished run's published files. It reads jersey
numbers out of the run's Program archive and turns them, with a roster, into shifts; `docs/shift-videos.md` is
what is then cut from them.

This page describes what exists. Today that is three parts of the detection that no command runs yet: the
number reader, which looks at one picture of one player and says which number it sees; the evidence file, which
is what a scan of a run will write and what the solver will read; and the play detector, which says when the
puck was in play and where the periods are. The scan and the solver arrive after them and get their sections
here.

## The number reader

`src/libs/shifts/NumberReader.*`. It is a library without Qt and without a GPU, the same code on a CUDA build, a
ROCm build and the Jetson.

### What it reads

A tracked player is a box in a picture. The reader does not read the whole box: it reads a **band** of it, a
part given as fractions of the box (from 20 % to 80 % of its width and 17 % to 42 % of its height is the band
where a sweater's number is). The caller names the bands; the library has none of its own.

1. **The band's pixels.** The band's left and top edge are rounded down to whole pixels and its right and
   bottom edge up, so the rectangle never loses a pixel of the band. Each edge is `left + fraction * width`,
   one product and then one sum in double precision. Where the rectangle leaves the picture the missing
   pixels are black; a rectangle that lies outside altogether, or holds no pixel, is not read at all.
2. **The resize.** The rectangle is resized to 128 x 32 pixels, to the byte as Pillow 13 does it with
   `Image.resize((128, 32), Image.BICUBIC)`: an antialiased bicubic filter in two passes, one along each axis,
   each rounding its result to eight bits. Pillow 13 runs the vertical pass first when the height shrinks by
   more than twice what the width shrinks by, `(height - 32) > 0 and (height - 32) > 2 * (width - 128)`, and
   the horizontal pass first otherwise. A band is mostly narrower than 128 pixels and higher than 32: of the
   40,188 bands of one recorded game, 38,005 took the vertical pass first.
3. **The scaling.** Each byte becomes `byte / 127.5 - 1` in single precision.
4. **The recogniser** answers for three positions, each over 94 characters and an end mark.
5. **The decode.** At each position the likeliest character is taken. A digit followed by the end mark is a
   one-digit number, two digits followed by the end mark a two-digit number, and anything else is no number:
   the end mark first, a letter, a third digit. A leading zero is kept, so `07`, `7` and `00` are three
   numbers. The **confidence** is the product of the chosen characters' probabilities, the end mark's among
   them, and is 0 where there is no number. The reader has no floor of its own: whether a read with
   confidence 0.6 counts is the decision of whoever uses the reads.

A read also keeps the two largest raw values of the first two positions, and says when the recogniser's
answer held a value that is not a finite number. Such an answer is no read, and it is a fault of the model or
its runtime, not a picture without a number.

**Why the pass order is written out.** Each pass rounds, so the two orders give other bytes. The other order
is the horizontal pass first, always: Pillow 10.2.0 runs it, and so does the live jersey analytics' own kernel
(`SemanticGpu.cu`). On the bands of that game it gives other bytes for 37,858 of the 40,188, and at a
confidence floor of 0.65 between two and three reads in a hundred appear or disappear. Neither order reads
better. The thresholds a solver is tuned with belong to one order, and the reader's is Pillow 13's because the
measurements behind shift detection were made with it. The live analytics keep their kernel; the two are not
interchangeable.

**No fused multiply-add.** The band's edges and the filter's coefficients are computed as separate IEEE
operations (`-ffp-contract=off` on the library). A compiler that fuses a product into the sum after it keeps
digits the separate operations round away, and a band edge that lies exactly on a pixel then lands on the
next one. `number_reader_test` has four such bands. On x86-64 the build has no such instruction to use; on
the Jetson and on ARM64 the option is what keeps the bytes the same.

### The model, and its licence

The recogniser is PARSeq, a scene text recogniser, with the weights its authors published
(`parseq-bb5792a6.pt` of release v1.0.0 of https://github.com/baudm/parseq). Nothing was trained for this: the
weights were made from pictures of text in scenes. It seldom reads a number that is not there, which is why
it is used: over 20,094 looks at tracked players it gave, with a confidence of 0.8 or more, 169 numbers that
are on neither team's roster, where the hockey reader of the player-model catalog gave 1,485. The weights are
converted, unchanged, into one ONNX file of 95.7 MB:

| | |
| --- | --- |
| file | `shift-number-reader-parseq-d7ecb708ab84f93b.onnx` |
| SHA-256 | `d7ecb708ab84f93b7c1227517b1aa15c9b7cfd153b4f01b24a50ea5e1548c62c` |
| input | `image`, float32, `[batch, 3, 32, 128]`: red, green and blue planes, rows from the top |
| output | `logits`, float32, `[batch, 3, 95]`: three positions over the end mark (0), the digits 0 to 9 (1 to 10), letters and marks |

The code is under the Apache License 2.0 and so are the weights, by their author's own statement on the model
card of the same file (https://huggingface.co/baudm/parseq-small). The authors name nine sets of training
data; the terms of four of them and of the pictures two of them use could be read and forbid nothing here,
and the terms of five could not be read (RCTW17, ArT, LSVT, MLT19, ReCTS). `docs/shift-number-reader.json`
records the file's origin, each set's terms as far as they could be read, and how the file was checked against
the original model; the notice is in `third_party/native_model_licenses/NOTICE.txt`.

`scripts/export_shift_number_reader.py` makes the file again from an upstream checkout and the checkpoint. It
writes the same bytes run after run, and did so under two versions of PyTorch. A developer runs it; nothing in
a package does.

The file is not one of the player-analytics models: it is in no model catalog, and the live jersey analytics
do not use it.

### How the model arrives

The reader looks for the file in `~/.hstream/models/`, where the product's other downloaded models are. If it
is not there, or a file of that name there has another SHA-256, the reader fetches it from the project's
release `pretrained-assets-v1` (95.7 MB, once) and checks it. A host without a network says that the download
failed.

`HSTREAM_SHIFT_READER_ONNX=/path/to/file.onnx` makes the reader load that file instead, for a host without a
network or for trying another export. Nothing compares that file's hash with anything: the reader hashes
whatever file it loads and returns the SHA-256 to its caller, so that what was read can be traced to the file
that read it. A file whose tensors are not the two above is refused when it is opened.

### What it costs

The reader runs on the CPU, on every host, through ONNX Runtime. That is on purpose: the CPU provider is the
one every build has, so a read means the same on an NVIDIA desktop, an AMD desktop and in a browser's job.
The reader uses no GPU, so it runs beside a GPU job.

Its caller names two numbers, and the library has no default for either:

- **threads**: how many threads the recogniser computes with. The reader has exactly that many, whatever CPUs
  the process may use.
- **batch**: how many pictures go through the recogniser in one run, from 1 to 64. A picture's answer does not
  depend on the batch it is in or on the batch's size.

Measured with the reader itself on a 16-core desktop whose cores are split over two last-level caches of
eight (32 logical CPUs). A run reads 1,024 stored bands again and again for eight seconds after a warm-up, the
resize included. The runs were made twice: during the first set other work kept three to four CPUs of the host
busy (hardly any during one run, the four threads at a batch of 64), during the second about one.

| threads | batch | kept to one cache's cores, first set | left free, first set | kept, second set | left free, second set |
| --- | --- | --- | --- | --- | --- |
| 1 | 8 | 21.8 | | 23.7 | |
| 2 | 8 | 42.4 | | 44.5 | |
| 4 | 8 | 80.8 to 81.0 | 78.2 to 79.0 | 78.7 to 81.7 | 81.3 to 81.8 |
| 8 | 8 | 141.2 to 142.1 | 87.9 to 91.8 | 137.3 to 137.7 | 98.0 to 130.8 |
| 16, every core of both caches | 8 | 112.5 | 107.1 | 117.0 | 113.4 |
| 4 | 64 | 72.4 | | 71.7 | |
| 8 | 64 | 122.0 | | 121.9 | |
| 4 | 1 | 59.7 | | 61.6 | |
| 8 | 1 | 79.3 | | 91.2 | |

Pictures a second; a range is three runs. A whole set of 40,188 bands read at 140 to 141 a second on eight
threads and at 81 on four. The process held 262 to 272 MB at a batch of 8, 569 to 577 MB at a batch of 64 and
231 to 233 MB at a batch of 1.

What follows:

- Of the three batches tried, 8 is the fastest.
- Eight threads kept to the cores of one cache read 137 to 142 pictures a second in each of their six runs.
  Left free they read 88 to 131, fewer in each of theirs, and more than a third fewer while the host was busy:
  nothing keeps free threads on cores that share a cache.
- Four threads read 78 to 82 a second kept or free. Where four threads run did not matter.
- Sixteen threads, on every core of both caches, read fewer than eight kept together.

`src/libs/shifts/ReaderCpus.*` chooses the CPUs for a number of threads:

- as many cores as threads out of one last-level cache domain, one logical CPU of each, and of the domains
  that hold that many cores the last one;
- where no domain holds that many cores, whole domains and then part of one;
- where there are fewer cores than threads, every core and then second threads;
- nothing, where the threads take every CPU the process may use or where the kernel does not describe them.

It answers with the CPUs and one line that says what it chose and why, for a log:
`8 reader threads on CPUs 8-15: 8 cores of one cache domain`. The choice is the caller's to apply
(`PinCallingThread`), before it opens the reader and before it starts threads of its own: the reader never
changes where a thread may run. Three things to know. The thread that asks for a read computes a share of it,
so it has to be kept to the same CPUs. Two readers on one host choose the same CPUs: a second scan beside the
first should be given the other half by hand, or left free. And a thread that is kept to CPUs stays on them
whatever else runs there.

Keeping threads together has paid on one host so far, which is why it is the caller's choice and not the
reader's habit:

- the desktop above, at eight threads, where threads left free may run on cores of both caches;
- on the Jetson (twelve cores in three caches of four, no second threads) kept threads read a little less
  than free ones in every run beside which other work used at most one and a half CPUs: 16.9 to 17.0 pictures
  a second against 17.5 to 17.7 on four threads, and 31.6 to 31.9 against 32.3 to 32.6 on eight, where eight
  threads span two caches either way. The process held 266 to 270 MB. The board's clocks were left to its
  governor: a first look, not a measurement;
- on an AMD host of eight cores under one cache, in a ROCm build, other work disturbed the runs too much to
  say: 40 to 72 pictures a second on four threads and 40 to 106 on eight, kept or free.

**The same reads everywhere.** The reader was held to the Python run its thresholds come from, on the 40,188
bands of one recorded game: cut and resized by the reader, each band is byte for byte the input that run was
given, and at the same thread count every text, every confidence and both kept values are the same to the bit.
Between four and eight threads the recogniser's raw values differ in their last digits, the confidences by
less than 0.000001, and no text differs. A ROCm build on another x86 processor, with the same ONNX Runtime
1.30.0, read the first 4,096 of those bands at four threads to the bit as the Python run had. On the Jetson,
whose ONNX Runtime is 1.32.0, the same 4,096 bands gave the same 4,096 texts, with confidences within 0.00001.
So two hosts give the same reads, and not always the same bits: reads are compared as texts, and confidences
to within 0.0001.

### Tests, and making their tables again

`//src/libs/shifts:number_reader_test` holds every step without a model and without a picture of anything:

- the band's rounding, with the four bands that tell a fused product;
- the resize against Pillow itself: 152 pictures made from four formulas at 38 sizes, each with the hash of
  what Pillow 13.0.0 made of it and of what Pillow 10.2.0 made of it; the reader has to give the first, and in
  the 55 cases where the two differ, not the second; each pass again by hand from the coefficients, with sums
  that leave 0 to 255 on both sides; the coefficients of every size up to 8192 added up, and hashed for the
  ranges the table holds; the 256 scaled values;
- the decode on 24 made-up answers, with the confidence to the bit;
- the session, batches, the thread count, stopping, a picture the reader cannot take, a graph with other
  tensors, the file and its hash from the cache and from the variable, and a cached file with another hash,
  through graphs of three nodes that stand in for the model.

The tables are `src/libs/shifts/testdata/shift_reader_*.inc`, and `scripts/shift_reader_fixtures.py` writes
them; it is the reader's arithmetic in Python and says in its head what each table needs.
`//scripts:shift_reader_fixtures_test` holds the tables in the repository to that script byte for byte, and
where a Pillow is installed it holds the column that Pillow makes to Pillow itself.

With the model's file at hand, `number_reader_smoke_test` draws eight numbers in a block font and reads them:

```
HSTREAM_SHIFT_READER_ONNX=/path/to/shift-number-reader-parseq-d7ecb708ab84f93b.onnx \
  HM_REQUIRE_ONNX_MODEL_TESTS=1 \
  bazelisk test --config=opt //src/libs/shifts:number_reader_smoke_test --test_output=all --nocache_test_results
```

Without the variable the test says that it has no file and passes; `HM_REQUIRE_ONNX_MODEL_TESTS=1` makes that a
failure. Each number is printed with what was read and how sure, so the same lines from two hosts can be laid
side by side.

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
  in which no journal can be made. A write that fails is another matter: with it SQLite can give up the
  whole transaction, whichever call the statement was of (an instant, the tracks, a meta row, the file's
  mark), and what was added since the last commit is then gone. Before it adds, sets, commits or completes
  anything, the writer asks SQLite whether the transaction it began still stands. Where it does not, or
  where a commit could not be finished, the writer no longer knows what is in the file: every later call
  that adds, sets, commits or completes says so and does nothing (`...; open the work file again`), and the
  next `Open` answers what SQLite kept.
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

`ReadEvidenceMeta` returns the meta rows alone, under those of these refusals that need no other table: a
file that is not there, its kind, its version, its journal mode, a journal beside it, a scan that did not
complete it, and the limits on meta rows.

| at most | a writer puts in, a reader takes |
| --- | --- |
| instants | 131,072 |
| looks an instant | 1,024 |
| looks | 2,097,152 |
| reads | 8,388,608 |
| rows of the ten-a-second tracks | 8,388,608 |
| stretches of play | 4,096 |
| periods | 16 |
| meta rows, the file's own three among them; a key's bytes; a value's bytes | 4,096; 128; 65,536 |
| a reader's id and a band's name; a read's text | 32 bytes; 8 bytes |

A game of an hour and a half has about 11,000 instants, 160,000 looks and 750,000 rows of the ten-a-second
tracks. `EvidenceLimits` holds the numbers; a caller that names none gets these.

The file's own three rows are meta rows like a scan's: a reader counts them and measures them. So a scan's
rows, the keys of its binding and what it sets with `SetMeta`, are at most 4,093, and the keys of a binding,
which the row `binding` lists a line each, are at most 65,536 bytes together. Before it makes a file, `Open`
refuses a binding that is more, and limits without room for the file's own rows (three rows, a key of 8
bytes, a value of 1 byte). `SetMeta` sets a row that is in again and refuses a new one past the scan's 4,093.
A work file that holds more rows of its scan than the limits it is opened under take is not continued.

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
before. So do a meta row and the file's mark whose journal cannot be written while two instants stand added
and not committed. After the row the writer takes no instant, no tracks, no row, no commit and no mark;
after the mark it does not complete the file when it is asked again, and the file is neither read nor
published. Either way the next writer finds the last commit. Those cases need a user other than root and
are not run for root. A writer under small limits fills a file to their counts of instants, looks, reads,
track rows, stretches, periods and meta rows, and the next writer and a reader under the same limits take
it. A binding of as many keys as the limits have room for beside the file's own three rows, whose keys are
together as long as a value may be, is taken, and one key or one byte more is not; limits without room for
those three rows make no file. Two writers of one file: the second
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

From those signals come the model's 48 inputs. 43 of them are means, differences of two means and extremes
over windows of 1 to 45 seconds. Four belong to the set-up and reach further: the time to the next set-up is
counted up to 90 s and the time since the last one up to 150 s, and the largest 3 s speed up to the next
set-up and since the last one is taken over no more than that, or over 60 s where no set-up is in reach. One
is a flag. The inputs look both ways, about a minute and a half ahead at the most, so the detector is a pass
over a finished run:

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

Of the numbers above, the model's are the grid's period, the fit, the set-up's three thresholds (1.5 s, 0.25
and 0.6) and every number of steps 2, 3, 4 and 6: `src/libs/shifts/models/play-v1.json`. What defines a
signal, an input or a stretch is code: the half second of a speed, 0.35 and 1.0, the inputs' windows and how
far the set-up's inputs reach, the second over which a set-up's speed and still share are averaged, the two
probabilities of step 1 and the hundredth of a second of step 5. The model's file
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
that is every sixth sample, and in a run of 29.97 every third, each exactly on its place. The same holds at
any rate of which a whole number of frames is one period: in a run of 119.88 it is every twelfth sample.
At a rate whose frames do not fall on the grid the nearest samples are taken, and the answer says so
(`exact` is false, with how far the worst sample is off): 60.00 frames a second miss by a tenth of a
millisecond a period, 25 by 19.9 ms.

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
  after it keeps digits the Python rounds away. On x86-64 this build has no such instruction to use. For
  ARM64, GCC 13.3 at `-O3` fuses eight products of the detector without the option, the gap's line and the
  quantiles' interpolations among them, and none with it. Four rows of the arithmetic table (below) come out
  otherwise where those products are fused: an x86-64 build of the target without the option and with
  `-mfma` fuses eight products in the same two functions, and the test fails on those four rows. No build
  without the option was run on ARM64.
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
- **the grid**: 59.94, 29.97, 119.88, 60.00 and 25 frames a second, a tie, the run's last period, a hole;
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
- **the arithmetic**: numbers with numpy's and Python's answers. On all but four of the rows a simpler sum,
  interpolation of a quantile, total or filling of a gap answers otherwise, and on four a product fused into
  the sum after it does (below);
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
Python answer into `testdata/play_arithmetic_cases.inc`, 35 rows:

- 22 lists of numbers with their mean. On 18 of them another way to add that the script names gives another
  mean than numpy's: one after the other, or numpy's eight running sums and its halves cut otherwise. The
  four lists of fewer than eight numbers tell none of those ways apart: each adds so few one after the
  other, as numpy does.
- Eight pairs of speeds with their quartile, median and ninth decile. In six a quantile depends on which end
  numpy interpolates from. In the last two the ninth decile is another single-precision number when the
  interpolation's product is fused into the difference after it.
- Three runs whose number of periods depends on the last place of Python's compensated sum of the stretches'
  lengths.
- Two gaps of a signal, each with one of the samples numpy's `interp` fills it with: the slope, then the slope
  times the place, then the value before the gap added. Four other forms of that line, and the same line
  with its product fused into the sum, give the sample another number in its last place.

The script names the simpler ways it tells apart and stops if one of them is told apart by no row. It needs
numpy and Python 3.12 or later, which is why no test runs it:

```
python3 src/libs/shifts/testdata/play_arithmetic_cases.py > src/libs/shifts/testdata/play_arithmetic_cases.inc
```
