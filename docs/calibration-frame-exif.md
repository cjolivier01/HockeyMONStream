# Calibration frame EXIF

Calibration input PNGs (`left.png`, `right.png`, and additional sampled pairs)
retain camera metadata when their source recording contains GoPro GPMF or
Insta360 metadata. This applies to both one-pass and configure-only calibration.
The selected calibration pair keeps its EXIF when published to the game directory.

Available fields include camera make/model/serial, firmware, lens identity,
focal length/aperture, exposure time, ISO, exposure compensation, white balance,
sharpness, GPS position/altitude/speed/course and capture time. Fields are written only
when the recording supplies a supported value. Lens focal length is not guessed
from a field-of-view setting; gyro readings and other vendor data without an EXIF
counterpart are not copied into unrelated tags.

Each decoded frame carries its physical chapter URI and original presentation
timestamp through conversion and muxing. Consequently chapter changes, initial
seeks and camera synchronization do not reset the timestamp used to select
metadata. GPMF packets are selected by their interval, and exposure/ISO arrays
and GPS fixes within each packet are sampled at the frame's time. Insta360
exposure timestamps use the first-frame clock origin and clock units from its
protobuf metadata. Insta360 GPS timestamps are aligned to the chapter's
QuickTime UTC creation time; each fix covers at most one second, ending earlier
if the next fix arrives. Missing or invalid UTC origins skip these GPS records.
Unknown clocks and telemetry gaps do not inherit stale values. Capture time
uses the same chapter UTC origin plus the frame's original presentation timestamp.

ExifTool 13.50 is downloaded with a pinned SHA-256 by Bazel. Debian packages
(including Jetson and the Windows WSL installer) carry that same runtime under
`share/exiftool` and depend on `perl`. This avoids depending on the older
ExifTool versions supplied by Ubuntu 22.04/24.04. No separate ExifTool install is
needed for a Bazel build; Perl must be available on PATH.

Metadata is read once per chapter per calibration operation, with a 90-second
subprocess timeout and a 64 MiB extracted-metadata limit. Only EXIF-related tags
and timing are retained. PNG writing changes metadata chunks without decoding
or recompressing the pixels, and adds no GPU readback. Live sources and ordinary
videos without recognized camera metadata are unchanged. Missing or malformed
metadata logs a warning and leaves the calibration PNG usable; cancellation
still cancels calibration.

Run the metadata and transport tests with:

```sh
bazelisk test --config=opt --cpu=k8 \
  //src/libs/stitching:calibration_frame_exif_test \
  //src/libs/common:decoded_frame_sequence_meta_test \
  //src/libs/common:decoded_frame_sequence_meta_validation_test \
  //src/libs/common:decoded_frame_sequence_meta_dso_test \
  //src/libs/stitching:gopro_frame_metadata_test
```

For a real-recording smoke check, first create a disposable PNG, then run:

```sh
bazel-bin/src/libs/stitching/calibration_frame_exif_test \
  /path/to/source.MP4 /path/to/disposable.png 10.5
exiftool -config '' -a -G1 -s -n -EXIF:all /path/to/disposable.png
```

The last argument is the original timestamp in seconds within that physical
source file, not the synchronized pipeline timestamp.

## Native GoPro reader

`frame_exif::ReadGoproRangeMetadata(video, first_seconds, last_seconds)` in
`GoproFrameMetadata.*` reads a GoPro chapter's camera fields, and the telemetry
of the frames from `first_seconds` to `last_seconds`, without ExifTool.
`CalibrationFrameExifWriter` does not call it yet: the ExifTool read above is
still the one in use.

Its result is a `GoproRangeMetadata`, on purpose not the `Metadata` the writer
keeps one of per chapter. ExifTool's `Metadata` covers its whole chapter; this
covers one range. For a frame time in the range, its `ForFrame` gives the same
map as `frame_exif::ForFrame` of what ExifTool gives for the whole file: the
same tags with the same characters. For any other frame it gives nothing, and
it hands out no `Metadata`, so a result does not fit the writer's per-chapter
cache, where it would tag a frame outside the range with the camera fields
alone. The two parts a `Metadata` is made of, the camera fields and the
samples of the range, are private: `gopro_frame_metadata_test` reaches them
through a friend type it defines, to compare them with ExifTool's, and no
other caller can build a `Metadata` from a range. A writer that keeps a result
reads again when `ForFrame` gives nothing. A read for one frame takes
milliseconds, so the simple use is one read per frame, or one for frames that
lie together. A range of minutes reads every packet in it.

The reader itself is `ReadGoproFrameDocument` in `GoproFrameDocument.*`. It
writes the part of ExifTool's JSON that `Parse` reads, with the keys ExifTool
gives a camera's file and the same printed numbers, and
`ReadGoproRangeMetadata` passes that to `Parse`, so there is still one mapping
from telemetry to EXIF. It is a library of its own, `:gopro_frame_document`,
below `:calibration_frame_exif`. The writer can therefore call the reader
without a dependency cycle, and the reader's arithmetic alone is compiled with
`-ffp-contract=off`: Perl multiplies and adds in two operations, and a fused
multiply-add gives a GPS time another millisecond for some day and second
scales.

It reads the top-level atom headers, the `moov` atom once (0.1 to 3.6 MiB), the
last 40 bytes of the file, and the `gpmd` samples a frame in the range can
fall into: one sample of 2 to 170 KiB for one frame, two when the frame is
within 10 us of a packet boundary. A HERO11 with GPS on also needs the first
sample of the track, see below. On an 11 GB chapter on NFS a read for one frame
takes 6 to 12 ms when the file's pages are not in the client's cache and 0.5 to
0.8 ms when they are, most of it the open and the close; without an NFS
delegation for the file those two cost about 1.4 ms each. The ExifTool read of
the same chapter takes 7 to 10 s when its pages are cached. Chapters that had
not been read recently took it a median of 40 s, three at a time on a busy
host.

Each call that reaches the file prints
`HSTREAM_TIMING scope=calibration step=frame-exif-native` with the file name,
followed by `left to ExifTool: <reason>` when the reader declines the file.
A file that cannot be opened, or is not a regular file, prints no record and
gives `NotFound` with the system's reason at the end of its message.

### What it takes, and the fallback rule

The reader returns nothing (`nullopt`) for a file it declines, and the caller
then uses ExifTool. An error status is not a decline: the reader has no answer,
and but for an invalid range that says nothing of what ExifTool would give, so
a writer that is not to tag less than today asks ExifTool then as well. The
test for declining is the file's layout, not a list of models: ExifTool decodes
GPMF by record type, so a layout gives the same output whichever camera wrote
it. The reader declines what it parses and finds outside this list:

- Top level: `ftyp` with the brand `mp41` first, and after it one `moov`, at
  least one `mdat` and empty `free` atoms, in any order, with nothing after the
  last atom, a 64-bit size on `mdat` only, and an end that does not read as an
  Insta360, LigoGPS or MIE trailer. ExifTool reads other atoms and trailers for
  tags of the same names, and treats other brands differently.
- `moov`: one `mvhd` (version 0, no flags), one `udta`, `iods` and tracks, in
  any order. In `udta`: one `GPMF`, `FIRM` and `LENS` at most once each, plus
  `CAME`, `SETT`, `MUID`, `HMMT`, `BCID`, `GUMI`, `©xyz` and `free`, which give
  no requested tag.
- Tracks: one HEVC (`hvc1`) video track whose one sample description holds the
  picture's fields and the decoder configuration `hvcC`, and no other atom;
  sound and time code tracks; and one `meta` track of `gpmd` samples with the
  sample description the cameras write.
  A track holds `tkhd`, `tref`, `edts` and one `mdia`, which holds `mdhd`
  (version 0, no flags), `hdlr` and `minf` in that order. `minf` holds `vmhd`,
  `smhd`, `gmhd`, `dinf` and one `stbl`, which holds one `stsd` with one entry
  and the tables `stts`, `stsc`, `stsz`, `stco` or `co64`, `stss`. The GPMF
  track's tables have to agree with each other: ExifTool reads tables that do
  not in ways of its own. The video track lists its sample sizes one by one:
  ExifTool expands one size and a count into a list of any length.
- Camera settings in `udta/GPMF`: `MINF`, `CASN`, `FMWR`, `PTEV`, `PTSH`,
  `PTWB` as one string each and `VFPS` as two 32-bit integers, each at most
  once. `VFPS` must be there.
- Telemetry in a `gpmd` sample: `SHUT` as floats, `ISOE` as 16-bit integers,
  `GPS9` with the structure `lllllllSS` and nine 32-bit scales, `GPS5` with
  five, `GPSF`, `GPSP` and `GPSU`. A GPS stream has to be the last record of
  its container, because that is the only record ExifTool scales.
- Every scale (`SCAL`) the reader comes to, in the camera settings and in the
  samples it reads, whatever the stream: stored as a number, and not zero.
  ExifTool divides the values of a container's last record by the container's
  scales when it has a tag for that record, and stops with an error when one it
  divides by is zero. The reader does not work out which ones those are, so it
  also declines files that ExifTool reads: those with a zero ExifTool does not
  divide by, or with a scale stored as the text of a number.
- Text is printable ASCII without `"` and `\`, not empty, and not `true` or
  `false` in any case: ExifTool's JSON escapes or rewrites anything else.
- GPS times from 1970 through 2099, and sizes within the limits below.

So a file goes to ExifTool when it is H.264, has an `fdsc` or other metadata
track, was remuxed (ffmpeg writes another brand and other atoms), is truncated,
carries a Karma `GLPI` stream, or stores one of these values in another type.
That includes GoPro models whose files are not laid out like this; none was
available to compare.

The reader does not parse everything, and what it does not parse it takes as
it is:

- `iods`, and `tkhd`, `tref`, `edts`, `vmhd`, `smhd`, `gmhd` and `dinf`, are
  accepted by name and never opened, like the `udta` atoms above that give no
  requested tag. ExifTool 13.50 has no requested tag in any of them.
- Of the atoms it opens it reads no more than the list above needs. Of the
  sound and time code tracks that leaves out the sample descriptions after the
  format code, of the video track's the fields of the picture and the contents
  of `hvcC`, and of all three the sample tables but for whether the video
  track's `stsz` gives one size. ExifTool takes a `VideoFrameRate` from the
  video track's `stts`; `Parse` prefers the one from GPMF, which is why `VFPS`
  must be there.
- Other GPMF records are passed over, whatever their type: besides the
  settings and telemetry above, the reader acts on `TYPE`, `SCAL`, `GLPI` and
  the containers `DEVC` and `STRM` only. ExifTool 13.50 has a tag for 122
  keys. Fifteen of them give a requested tag: the seven settings and the seven
  telemetry records above, and `GLPI`.
- The order of the atoms in `moov` and after `ftyp`, how many `mdat`, `free`
  and unopened atoms there are, and the version and flags of the GPMF track's
  sample tables are not checked.

So a file can differ from the compared recordings in these and still be taken.
One such difference changed what ExifTool prints, and is declined now. With a
`JPEG` atom in the video track's sample description, ExifTool makes a document
for each video sample too, with its time and duration, and numbers the GPMF
documents after them: the keys of the reader's document and the samples of
its result were then not ExifTool's, though the tags of every frame and range
compared on two such recordings were. The reader now takes a video sample
description only when `hvcC` is its one atom, as in all 594 camera files it
takes under the recordings directory. A survey of the 1169 camera files there
gives the same 594 taken, with the same tags for the frame at 0.5 s, before
and after that rule.

Three of these rules are ExifTool's own, restated: which `gpmd` samples it
hands to a dashcam's decoder, which file endings it takes for a trailer, and
how it turns GPS9 days and seconds into a time. The comment at the top of
`GoproFrameDocument.cpp` names where each comes from in ExifTool 13.50; they
have to be read again there when the pin moves.

Only what is read is checked. ExifTool reads every sample, and stops for the
whole file when it divides by a zero scale in any of them; today that leaves
the stills of the chapter without EXIF. The reader reads the samples a frame
in the range can fall into, none of which has no duration, and the first
sample of the track when one of those repeats a tag (see below), whatever
that sample's duration. A zero scale in a sample it does not read changes
nothing: the reader gives what ExifTool gives for the same recording without
the fault. The unit test pins two such cases, a sample of no duration and a
sample outside the range. A zero scale in a sample it does read declines the
read, also when that sample is the track's first and the frame lies in
another.

A HERO11 with GPS on writes every fix twice, as `GPS5` and as `GPS9`, so a
packet's document holds `GPSLatitude`, `GPSDateTime` and others more than once.
ExifTool's JSON keeps the first one found, except in the one document where the
tag was first found in the whole file, where it keeps the last. The reader
looks for that document in the first sample of the track: when a packet in the
range repeats a tag, it reads the first sample too, and it declines the file if
the tag is not in that sample's own document, because finding it would mean
reading every sample before the range.

### Limits

All are declined, not errors. Whatever the range: 32 MiB of `moov`, above
which ExifTool skips the atom, 4 MiB per sample, 2^20 samples in the track,
16 top-level atoms, 64 atoms in any other container, four levels of GPMF
nesting, 16384 tags in a GPMF block and 256 bytes in a string. Atom, table and
record sizes are checked against their containers before use.

What one call may read and print follows the range it asks for, not what the
file says:

| | For one frame | For each second of the range | At most |
| --- | ---: | ---: | ---: |
| Samples within a second of the range | 64 | 16 more | 2^20 |
| Bytes of the samples a frame in the range can fall into | 8 MiB | 1 MiB more | 64 MiB |
| Text of one GPMF block, and of the JSON handed to `Parse` | 256 KiB | 64 KiB more | 16 MiB |

The cameras write one sample a second, of 2 to 170 KiB, and ExifTool prints
0.9 to 4.0 kB for one, so a frame needs two samples and 8 kB at most. The
first sample of the track, when no frame of the range can fall into it and it
is read because a tag repeats, is not counted in the second row: it may be
4 MiB like any sample, and its text may fill a block's allowance. The ceilings
are for a whole chapter. One compared chapter, 48 minutes long, holds 88.7 MiB
of samples: a read of that whole chapter is declined, and its frames and
ranges are read.

This is what bounds a hostile file. A 10 MB file made with 20000 samples
inside the 10 us around one frame took a read of that frame 0.58 to 0.75 s and
270 to 280 MB of memory before these allowances; the read is now declined in
under 0.2 ms. The costliest one-frame read still accepted, of those tried
(60 samples around the frame, a document just under 256 KiB), takes 5 to 9 ms
and under 10 MB.

### How it was checked

`gopro_frame_metadata_test` builds small recordings laid out like the cameras'
(`TestGoproChapter.h`) and runs the pinned ExifTool on each with the arguments
the writer uses: `frame_exif::ChapterReadArguments` builds them for both. The
two must agree on every sample of the chapter, on every frame read alone at
both sides of each packet and GPS fix edge, and on twelve ranges between such
frames, which must also give nothing for a frame just outside them. This
covers what the available recordings do not: GPS5 alone, a first packet
without GPS, empty and zero-length packets, records without a value, several
samples in a chunk, `moov` before `mdat`, values at the ends of their ranges,
GPS scales that do not divide (among them fixes whose time is only right
without a fused multiply-add), and six randomly filled recordings. It also
checks that 105 other layouts and limits are declined, each for its own reason,
and that 1500 damaged copies of a recording are read or declined without a
read error; under AddressSanitizer and UBSan that run is clean. Of the reader's
85 reasons, 77 are each expected by a case, as are the seven places it names
an unexpected atom in; the other eight guard conversions and bounds that the
checks before them already ensure. Three of the declined recordings have a
scale the reader refuses, and ExifTool is asked about those too: it has to stop
on the two with a zero it divides by, and to read the one whose scale is the
text of a number. The test needs `perl` on PATH. It takes about 20 to 25 s on
a desktop, 70 to 90 s on the Jetson and four minutes under the sanitizers. A
busy desktop has taken 67 s and a busy Jetson 163 s, so its Bazel timeout is
`long`.

The same binary compares real chapters and runs the longer checks:

```sh
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --compare /path/to/GX010106.MP4 \
  --reference /tmp/GX010106.json --full 0 0.5 1.000999 1.001 270.5
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --time /path/to/GX010106.MP4 270.5 5 --evict
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --random 200 1
bazel-bin/src/libs/stitching/gopro_frame_metadata_test --damaged 400 1
```

`--compare` prints both tag maps for each time and exits 1 on a difference, 3
when the reader leaves the file to ExifTool. `--full` also compares every
sample of the chapter, then reads frames at packet and fix edges one at a
time, 20000 of them unless `--probes` says otherwise, and then 30 ranges of
0.05 to 120 s. `--reference` keeps ExifTool's output between runs, since
ExifTool takes from 3 s to more than a minute for a chapter. `--random N SEED`
compares N randomly filled recordings. `--damaged N SEED` changes a few bytes
at one place in N recordings and compares those the reader still takes: it
looks for a way to change ExifTool's answer, or to stop ExifTool, that the
reader does not notice. It found the rules on header flags, the sample
description, zero scales and video sample sizes. Both exit 1 on a difference
and 4 when ExifTool stopped on a recording the reader took: that is a fault in
a sample the reader had no reason to read, or a hole in what it checks, and
has to be looked at.

Compared this way on 2026-12-12, with no difference: 76 chapters, the fourteen
of one game and one from each of 62 other directories of recordings. Each was
compared at 20 frame times (its first and last second, frames next to packet
boundaries and a spread between), on every sample (636717 in all), on 4000
single-frame reads and on 30 ranges. They are HERO11 Black with firmware
H22.01.02.12.00 (1 chapter), H22.01.02.30.00 (6) and H22.01.02.32.00 (22):
15 with GPS off, 12 with GPS on and no fix, 2 with a fix, at 29.97 fps and one
at 59.94 fps; and MISSION 1 PRO with firmware H26.01.02.02.70 (47), 10 of them
with a fix, at 59.94 fps. The whole of the 48-minute chapter was left to
ExifTool, as said under Limits; its frames and ranges agree. A read of the
frame at 0.5 s takes 594 of the 1169 camera files under the recordings
directory and declines 572 for their file type (remuxed files and other
cameras) and 3 that are truncated. Of 1000 randomly filled recordings 986 were
compared, on 1331899 frames, and 14 declined. Of 3000 damaged ones the reader
still took 2121, which agreed on 4586265 frames, and declined 879. ExifTool
read every recording the reader took.

The same day, 34 further recordings were built with fixtures that are not kept
in the test, most of them to vary what the reader does not check: other orders
of `moov`'s children and of the GPS streams, several exposure, ISO and GPS
streams in a packet, telemetry outside a stream, several `mdat` atoms, a second
`tkhd` and an edit list in the GPMF track, flags on its sample tables, other
atoms in the video sample description. The reader took all 34 and agreed with
ExifTool on 40312 single-frame reads. The samples of one differ, the recording
with the `JPEG` atom described above.
