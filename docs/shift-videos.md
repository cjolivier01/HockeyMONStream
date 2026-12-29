# Shift videos

A shift video shows one player's shifts of a game, one after the other. This
document describes what exists of that so far: `hstream-shifts cut`, which
copies time ranges out of a published archive into one new MP4. Finding the
shifts, listing them and correcting them are later commands of the same tool
and are not built yet.

## Cut ranges out of a video

```
hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--idr-only] [--no-end-of-sequence] [--follow-stdin]
```

`RANGES.txt` lists the ranges, one a line, as positions in `SOURCE.mp4`:

```
00:12:10 00:12:55
00:15:02 00:15:41
# a line that begins with # is passed over, and so is an empty one
00:18:30.5 00:19:04
```

`OUT.mp4` then holds those ranges in that order. The tool prints where each
range begins and then one progress line a second:

```
range 1: 00:12:10.000 to 00:12:55.000 begins 0.370 s early, at 00:00:00.000 of the cut
range 2: 00:15:02.000 to 00:15:41.000 begins 0.093 s early, at 00:00:45.371 of the cut
range 3: 00:18:30.500 to 00:19:04.000 begins 0.049 s early, at 00:01:24.465 of the cut
HSTREAM_SHIFTS stage=cut done=56500600 total=412513832
HSTREAM_SHIFTS stage=cut done=412513832 total=412513832
cut 3 ranges into OUT.mp4: 00:01:58.015 of video, 412513832 bytes; the sound ends 0.002 s after the video
```

`done` and `total` are bytes of `OUT.mp4`.

### What a cut is

Nothing is decoded and nothing is encoded. The cut copies the source's
pictures and its sound as they are and writes a new index for them. So the
pictures of the cut are the source's pictures bit for bit, no GPU is used, and
the time a cut takes is the time it takes to read the ranges and write them.
Twenty ranges of 8 to 12 seconds out of a 19 GB 4K archive on a network share,
205 seconds and 759 MB in all, were cut in 13 seconds with 27 MB of memory,
and in half a second when asked for again while the system still held those
ranges in memory. Each of the cut's 12,292 pictures decoded to the same
picture as the source's at that place.

Because nothing is encoded, a range can only begin on a picture a decoder can
start on, a key picture. Each range begins on the key picture at or before
the start you asked for, so it begins a little early. How early depends on
how the source was encoded:

| Source | A key picture every | A range begins at most |
| --- | --- | --- |
| HEVC archive of an NVIDIA run (the master, the 4K copy, the stitched archive) | 30 frames | 0.5 s early at 59.94 frames a second |
| HEVC archive of an AMD run | 60 frames (`runtime.amd.output.keyframe_interval`) | 1 s early |
| The mobile copy (H.264) | `video_out.program_mobile.keyframe_interval_seconds`, 2 s | 2 s early |
| Another H.264 archive | 256 frames | 4.3 s early |

In the twenty ranges above the lead-in was 0.25 s on average and 0.47 s at
most. A range ends where you asked: its last picture is the last one that
begins before the end.

H.264 is the stricter of the two. A range of an H.264 source begins only on
an IDR picture, because a picture that follows another kind of I picture may
still refer to pictures before it. The 256 frames of the table are the
distance between IDR pictures that the hardware encoder keeps unless it is
told otherwise, as it is for the mobile copy. A file that lists its other I
pictures as key pictures, which a working file does before it is published,
is cut on IDR pictures all the same: the tool reads what each candidate is.

HEVC ranges begin on any key picture. The tool writes an end-of-sequence unit
(six bytes) after the last picture of each HEVC range, which is what the codec
asks for before a picture that follows a cut. Two switches change that, for a
player that turns out to need it:

- `--idr-only` begins HEVC ranges on IDR pictures alone. In an NVIDIA run's
  archives those are 256 frames apart, so a range begins up to 4.3 s early.
- `--no-end-of-sequence` writes no such unit.

Neither changes a cut of an H.264 source.

The sound is copied as whole AAC frames of 21 ms. For each range the tool
takes the frames that keep the sound's length within half a frame of the
video's, so the sound is never more than 11 ms from its picture and the
difference does not grow from range to range. That holds where the source has
sound under all of a range's pictures; "What it cannot do" has the other case.
The 4K archive this was measured on has sound from its first picture to 49 ms
past its last. The first frame after a join is decoded without the frame
that came before it in the source, which a decoder uses to smooth the start of
a frame: there can be a click at a join.

The cut has one chapter a range, "Range 3 of 20, from 00:18:30.500", placed
where the start you asked for lands. Players that show chapters step from
range to range with them; players that do not show them lose nothing. A list
of more than 255 ranges is cut without chapters, and the tool says so.

Ranges are cut in the order of the list and each as it stands. Two ranges
that overlap show the time they share twice, and a range that begins right
after another repeats the lead-in before its start.

### The list of ranges

One range a line: a start and an end, with blanks or tabs between them. This
is the format of the `…_video_times.txt` lists.

- A time is `[[H:]MM:]SS[.mmm]`: seconds alone (`75`, `75.5`), minutes and
  seconds (`1:15`), or hours, minutes and seconds (`0:01:15`, `00:01:15.250`).
  After a colon a field has two digits and is under 60. The first field has
  at most six digits, and a second's fraction at most three.
- The end has to be after the start.
- A line of blanks is passed over. So is a line whose first character, after
  any blanks, is `#`. A `#` after a range is not a comment.
- Anything else is refused: a third field, a time written another way. The
  tool names the line by its number and does not repeat its text.
- The list is at most 1 MiB, and the cut it asks for at most 16,777,216
  pictures, which is three days of video at 60 a second.

A range that reaches past the end of the video is cut at the end. A range
that holds no picture at all, because it begins at or after the end, is
refused with the video's length. In a file whose pictures begin some time
into it, a range from before them begins with the first picture, and its line
says `begins 0.500 s late`.

### What it takes and what it refuses

The source is one MP4 with one video track, HEVC or H.264, and at most one
sound track, AAC. The published archives are that. These are refused, each by
what it is:

- a fragmented MP4;
- a file with no video track, with two, or with video of another codec;
- a second sound track, or sound that is not AAC;
- video whose pictures are presented in another order than they are decoded,
  which is what B frames do: a cut after any picture is only right without
  them. The archives have none. An older master whose pictures are each
  presented one frame after they are decoded is in order and is taken;
- two pictures presented at one time;
- a track with more than one sample description, with more than one edit, or
  with an edit that changes the speed;
- video whose parameter sets travel in the stream and not in its sample
  description, since a range from the middle of such a stream would not
  decode;
- a file whose index is larger than 1 GiB, whose first box is larger than
  4 KiB, or that has more than 16,777,216 samples in a track.

Three more are about composition offsets, the differences between the order
of decoding and the times of presentation, which the archives do not have:
sound that has them; a cut whose first picture has one below zero; and a
range whose first picture would be presented before the last picture of the
range before it.

A track that is neither the video nor the sound, such as a camera's timecode
track, is left out of the cut, and the tool says how many were.

A file that is not what its own index says (it ends early, a table is
shorter than it claims) is not refused but failed: see the exit statuses.

`OUT.mp4` must not exist. The tool writes through a temporary file in the
same directory and gives it its name only when the cut is complete, so a cut
that is stopped or fails leaves no `OUT.mp4`. The source can be on a share or
read-only; it is opened for reading and nothing else.

### Stopping it and what it returns

The cut stops on Ctrl-C (SIGINT) and on SIGTERM. Started with
`--follow-stdin`, it also stops when a line `q` or `quit` arrives on its
standard input and when that input ends, which is how a program that starts
the tool stops it and how the tool notices that the program is gone. Without
the flag the standard input is not read, so `nohup`, `ssh -n` or a closed
input do not stop a cut.

| Exit status | Meaning |
| --- | --- |
| 0 | the cut is in `OUT.mp4` |
| 1 | it failed: a file could not be read or written, or the source is damaged |
| 64 | the command line is not one the tool takes |
| 65 | an input was refused by name: a source of the list above, a line of the list of ranges, a range without a picture, an `OUT.mp4` that exists |
| 69 | `SOURCE.mp4` or `RANGES.txt` is not there |
| 130 | it was stopped; no file was written |

### What it cannot do

- Begin a range exactly where asked. It begins on the key picture before.
- Draw anything: no title, no caption, no marker, no smaller size. Every
  picture is the source's.
- Join ranges of two files, or of two sources with different encodings.
- Leave silence where the source has no sound. The cut's sound has no gaps.
  Where the source has no sound under some of a range's pictures, because its
  sound begins late or ends early, the cut closes the gap with the sound that
  follows, and that sound is heard early, under the pictures that had none.
- Cut a source with B frames, such as the H.264 copies some older tools made.
- Promise that every player plays through the joins. A software decoder does,
  picture for picture; hardware decoders and phones have to be tried on a file
  cut from a real archive, and `--idr-only` and `--no-end-of-sequence` are
  there for the one that does not.
- Clean up after being killed outright (SIGKILL, a power cut) on a file
  system without unnamed temporary files, which a network share is: a hidden
  `.hstream-program-output-…` file and a `.hstream-program-cleanup-…`
  directory can stay beside `OUT.mp4` and can be removed.

### Building it

The tool needs neither a GPU nor Qt. It builds for both GPU backends and on
the Jetson:

```
make hstream-shifts
bazel-bin/src/apps/hstream-shifts/hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt
```

It is not in the packages yet. On an AMD host, for which no package is made,
`make perf-rocm` builds it with the rest.

## For developers

`src/libs/media/Mp4Splice.{h,cpp}` is the library: `ReadMp4Index` reads the
movie box, `PlanMp4Splice` decides what each range holds and where it lands
before a byte is written, `SpliceMp4` writes the file in one pass. It links no
media library.

`//src/libs/media:mp4_splice_test` holds every cut to its source twice. On an
MP4 it writes by hand (`SyntheticMp4.h`), whose samples no encoder made, each
sample of a cut has to be its source's sample byte for byte; that part runs on
every host. On files ffmpeg encodes, libavformat reads each cut and libavcodec
decodes it, and each picture has to be the source's picture at its place; that
part prints `SKIPPED` on a host whose ffmpeg cannot encode from a generated
source, which the Jetson's cannot, and for HEVC on a host without libx265.

`src/apps/hstream-shifts/` is the tool, one source a command.
`//src/apps/hstream-shifts:shifts_tool_test` runs it on hand-written MP4s and
needs no ffmpeg.
