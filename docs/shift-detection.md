# Shift detection

Shift detection finds when each player is on the ice from a finished run's published files. It reads jersey
numbers out of the run's Program archive and turns them, with a roster, into shifts; `docs/shift-videos.md` is
what is then cut from them.

This page describes what exists. Today that is the number reader, the part that looks at one picture of one
player and says which number it sees. No command runs it yet: the scan that hands it pictures, and the solver
that makes shifts of its reads, arrive after it and get their sections here.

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
