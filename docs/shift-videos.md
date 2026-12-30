# Shift videos

A shift video shows one player's shifts of a game, one after the other. This
document describes what exists of that so far: `hstream-shifts cut`, which
copies time ranges out of a published archive into one new MP4. Finding the
shifts, listing them and correcting them are later commands of the same tool
and are not built yet.

## Cut ranges out of a video

```
hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt [--any-key-picture] [--follow-stdin]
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
range 1: 00:12:10.000 to 00:12:55.000 begins 2.286 s early, at 00:00:00.000 of the cut
range 2: 00:15:02.000 to 00:15:41.000 begins 4.010 s early, at 00:00:47.297 of the cut
range 3: 00:18:30.500 to 00:19:04.000 begins 1.463 s early, at 00:01:30.324 of the cut
HSTREAM_SHIFTS stage=cut done=56500600 total=438204992
HSTREAM_SHIFTS stage=cut done=438204992 total=438204992
HSTREAM_SHIFTS stage=publish done=438204992 total=438204992 seconds=0
cut 3 ranges into OUT.mp4: 00:02:05.287 of video, 438204992 bytes; the sound ends 0.002 s after the video
```

`done` and `total` are bytes of `OUT.mp4`. `stage=cut` is the copy.
`stage=publish` says that every byte is written and that the file is being
synchronized and given its name; where that takes time the line comes again
each second, with the seconds it has taken so far. "Progress lines" below has
what a program that reads these lines can rely on.

### What a cut is

Nothing is decoded and nothing is encoded. The cut copies the source's
pictures and its sound as they are and writes a new index for them. So the
pictures of the cut are the source's pictures bit for bit, no GPU is used, and
the time a cut takes is the time it takes to read the ranges and write them.
Twenty ranges of 8 to 12 seconds out of a 19 GB 4K archive on a network share,
249 seconds and 918 MB in all, were cut in 16 seconds with 26 MB of memory,
and in half a second when asked for again while the system still held those
ranges in memory. Each of the cut's 14,919 pictures decoded to the same
picture as the source's at that place. Another twenty ranges of that archive,
886 MB, took 28 seconds: the time is the share's.

Because nothing is encoded, a range can only begin on a picture a decoder can
start on. Each range begins on the IDR picture at or before the start you
asked for, so it begins early. How early depends on how the source was
encoded:

| Source | An IDR picture every | A range begins at most |
| --- | --- | --- |
| HEVC archive of an NVIDIA run (the master, the 4K copy, the stitched archive) | 256 frames | 4.3 s early at 59.94 frames a second |
| HEVC archive of an AMD run | 60 frames (`runtime.amd.output.keyframe_interval`) | 1 s early at 59.94 frames a second |
| The mobile copy (H.264) | `video_out.program_mobile.keyframe_interval_seconds`, 2 s | 2 s early |
| Another H.264 archive | 256 frames | 4.3 s early at 59.94 frames a second |

Where the table counts frames, the seconds follow the frame rate: at 29.97
frames a second 256 frames are 8.5 s and 60 frames 2 s. Twelve ranges of one
second out of an HEVC archive at 29.97 frames a second, with an IDR picture
every 256 frames, began 0.2 to 8.1 s early, 4.1 s on average. In the twenty
ranges above, of an archive at 59.94 frames a second, the lead-in was 2.44 s
on average and 4.25 s at most.

A range ends where you asked: its last picture is the last one that
begins before the end. (Not so in a master of the older pipeline, which has
its own section below.) The AMD row is the encoder's, not an archive's: no
archive of an AMD run was at hand, and the encoder of such a run, set as the
run sets it (`vah265enc b-frames=0 key-int-max=60` on a Radeon 780M), wrote an
IDR picture at every key picture, 60 frames apart. The tool's own lines say
how early each range of any source begins.

An IDR picture is the one place every decoder tried takes a join at. An HEVC
archive has other key pictures between its IDR pictures, in an NVIDIA run's
archives one every 30 frames, and by the codec's rules a range could begin on
any of them. FFmpeg 8 does not decode that at every join. Where the first
picture of such a range has the picture order count of one of the last
pictures of the range before, its decoder drops the range's first four
pictures and shows the 26 after them wrong: 30 pictures, half a second at
59.94 frames a second. In a file of one
player's 16 shifts that was one join of the 15; by that rule it is 2 of the
166 joins in the 13 videos of one team's skaters. FFmpeg 6.1, NVIDIA's
decoders and GStreamer's decoded the same file right. The same shifts cut
from IDR pictures (22 minutes, 4.9 GB, 80,214 pictures) decoded picture for
picture to the source's in FFmpeg 6.1 in software and in NVIDIA's hardware
decoders, through FFmpeg and through GStreamer, and FFmpeg 8 gave all 80,214
pictures without a message. On shorter cuts from IDR pictures FFmpeg 8, the
Jetson's decoder and VA-API on an AMD GPU gave the source's pictures too.

`--any-key-picture` begins HEVC ranges on the key picture at or before the
start, whatever its kind: at most 30 frames early in an NVIDIA run's archive,
which is 0.5 s at 59.94 frames a second, and
0.28 s on average over that team's 179 ranges, where IDR pictures gave 2.07 s
on average. It is for a source whose IDR pictures are too far apart, and for
a player that is known to take such joins; what it risks is the 30 pictures
above in a player built on FFmpeg 8. A stream whose only IDR picture is its
first is such a source: without the switch every range of it begins at the
start of the file, and the tool's lines say so.

H.264 has no such choice. A range of an H.264 source begins only on an IDR
picture, because a picture that follows another kind of I picture may still
refer to pictures before it. The 256 frames of the table are the distance
between IDR pictures that the hardware encoder keeps unless it is told
otherwise, as it is for the mobile copy. A file that lists its other I
pictures as key pictures, which a working file does before it is published,
is cut on IDR pictures all the same: the tool reads what each candidate is.
The switch does not change a cut of an H.264 source.

The tool writes an end-of-sequence unit (six bytes) after the last picture of
each HEVC range. FFmpeg 6.1 needs it at a join onto a key picture that is no
IDR picture: without it that decoder fails as FFmpeg 8 does. No decoder tried
was troubled by it.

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
after another repeats the lead-in before its start. Each range's chapter
stands in that range, also where its start is a time an earlier range of the
list shows too: the second of two ranges that overlap, a range listed twice, a
range whose start lies in the lead-in of one before it.

### The list of ranges

One range a line: a start and an end, with blanks or tabs between them. This
is the format of the players' lists, `PLAYER_video_times.txt`, and of the
highlight lists, `events_Highlights_PLAYER_video_times.txt`. The other event
lists of that suffix (`events_TYPE_PLAYER_video_times.txt`,
`events_TYPE_TEAM_video_times.txt`) are not in it: after the start and the end
a line of theirs carries the time of each event, and `cut` refuses a line with
a third field.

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

The tool is made for the published archives: one MP4 with one video track,
HEVC or H.264, and at most one sound track, AAC. These are refused, each by
what it is:

- a fragmented MP4;
- a file with no video track, with two, or with video of another codec;
- a second sound track, or sound in another sample entry than `mp4a`, the one
  AAC has. What else an `mp4a` entry can hold is not told from AAC: MP3 in
  one is cut as AAC is, frame by frame;
- video whose index presents its pictures in another order than it stores
  them, which is what B frames do where the index says so. The archives have
  none. A master whose index hides such an order is another matter: see
  "Masters of the older pipeline";
- two pictures presented at one time;
- a track with more than one sample description, with an edit after the one
  that plays its media, or with an edit that changes the speed. Empty edits
  before the one that plays the media are taken: they say that the track
  begins late;
- video whose parameter sets travel in the stream and not in its sample
  description, since a range from the middle of such a stream would not
  decode;
- a file whose index is larger than 1 GiB, whose file type box is larger than
  4 KiB, or that has more than 16,777,216 samples in a track;
- an HEVC range whose last picture is stated as so close to 4 GiB that, with
  the unit that closes the range, its size would not fit the 32 bits a size
  is stated in. No picture is that large; a file can say that one is.

Three more are about composition offsets, the differences between the order
of decoding and the times of presentation, which the archives do not have:
sound that has them; a cut whose first picture has one below zero; and a
range whose first picture would be presented before the last picture of the
range before it.

A track that is neither the video nor the sound, such as a camera's timecode
track, is left out of the cut, and the tool says how many were.

A file that is not what its own index says (it ends early, a table is
shorter than it claims, an HEVC parameter set ends before what the tool reads
of it) is not refused but failed: see the exit statuses.

`OUT.mp4` must not exist. The tool writes through a temporary file in the
same directory and gives it its name only when the cut is complete, every byte
written and synchronized. So a cut that is stopped leaves no `OUT.mp4`, and
neither does one that fails before that moment. The source can be on a share
or read-only; it is opened for reading and nothing else.

One kind of failure comes after that moment. The file gets its name by one
call, and the commit then still flushes the directory, which is what makes the
name itself last through a power cut. On a file system without unnamed
temporary files, which a network share is, it first opens the file again
under its name. Where the flush or the reopening fails, the cut is whole and
under its name, and the tool does not take it back. It says so, with what
failed, and ends with status 1:

```
hstream-shifts cut: OUT.mp4 holds the whole cut and has its name, but the commit failed after that: Program output is published but directory flush failed: Input/output error. The file is left as it is
```

The file is then yours to keep or to remove. The same command again is
refused while it is there, as for any `OUT.mp4` that exists. Should the name
lead to another file by then, because something replaced the cut in that
moment, the tool says what the commit found and removes nothing.

### Progress lines, and a cut onto a network share

Once the copy has begun the tool says a line every second until it ends,
whatever it is waiting for. A program that reads them can take a few seconds
without a line for a tool that hangs.

- `HSTREAM_SHIFTS stage=cut done=N total=M`: N of the cut's M bytes are
  written. The last byte is said when it is written and, where that write
  completes a piece that is handed to the file system (below), when the
  hand-over is through; while that waits, the count before the last write is
  said after each second.
- `HSTREAM_SHIFTS stage=publish done=M total=M seconds=S`: the file is being
  synchronized and given its name, for S seconds so far. It is said when that
  begins, with `seconds=0`, and after each second of it.
- `HSTREAM_SHIFTS stage=discard done=N total=M seconds=S`: the cut was stopped
  or has failed and what it wrote is being removed, for S seconds so far. It
  is said only when that takes a second.

The lines that are repeated come from a thread of their own, because the
waits they are for are single calls of the system. That thread writes a line
only when the output takes it at once: a program that has stopped reading
misses lines, and can still stop the tool.

The tool hands the cut to the file system while it writes it, 16 MiB at a
time, and waits for each piece when the next one is written. So `done` counts
bytes the disk or the share has, to within 40 MiB; the commit at the end has
little left to wait for; and a cut that is stopped gives up no more than
that. Without it the system keeps a cut in memory until something asks
for it to be written out, which on a network share is one call that lasts as
long as sending everything. Measured on a share, 4.9 GB, with the source in
memory: written that way, the copy was reported complete after 2 s, then the
commit said nothing for 39 to 94 s; and a cut stopped part of the way took 23
to 34 s to end, because closing its temporary sent what was written so far to
the share before the file was removed. Cutting the temporary short first would
not have helped: the share's client sends what is unwritten before it
truncates. Handed over as it is written, the same cut took 37 and 46 s with a
line every second, 0.05 s of them in the commit. On a local disk that other
work kept busy it took 5 to 30 s in six runs, 16 s on average, where six runs
written the other way took 13 to 35 s, 19 s on average, 10 to 32 s of them in
a commit that said nothing: the time is the disk's either way. How the cut is
written changes nothing of its bytes.

### Masters of the older pipeline

HEVC masters of an older pipeline (`tracking_output-with-audio-N.mp4`, most
at 29.97 frames a second with a key picture every 15 frames) have B pictures:
every second picture is stored after the picture that follows it on the
screen. Their indexes do not say so. The times in them rise with the stored
order, in some files with a composition offset on every picture and in others
with none at all, so nothing in the index tells such a file from one without
B pictures. A decoder shows the pictures in the stream's order whatever the
index says. A range cut after any picture could therefore end with a picture
whose neighbour, shown just before it, is stored after it: the cut then
skipped one picture before its last.

So for HEVC the tool asks the stream. The sequence parameter set in the
sample description states how many pictures a decoder may hold back to show
them later (`sps_max_num_reorder_pics`). Where that is not zero, a range is
cut in whole groups of pictures: it begins on an IDR picture, as every range
does, and runs on to the picture before the next key picture. The tool says
so, and how late each range ends:

```
hstream-shifts cut: the source may show its pictures in another order than it stores them, so each range ends with a whole group of pictures
range 1: 00:05:00.000 to 00:05:14.000 begins 0.200 s early and ends 0.315 s late, at 00:00:00.000 of the cut
range 2: 00:20:00.000 to 00:20:14.000 begins 0.301 s early and ends 0.214 s late, at 00:00:14.515 of the cut
```

With a key picture every 15 frames a range ends up to 15 frames late, half a
second at 29.97 frames a second.
Five ranges of 14 seconds out of such a master, 2,160 pictures of 7694 by
4328: every picture a decoder showed of the cut was the picture it showed of
the source at that place. Cut after any picture, the same five ranges had two
pictures out of place.

What this does not mend:

- The positions are the index's. In such a file a time can be one picture off
  the picture a player shows at it. A range's edges and its chapter are as
  exact as that.
- `--any-key-picture` changes nothing for such a source: where pictures are
  reordered, the ones stored after a key picture that is no IDR picture can be
  shown before it and need pictures the cut left out.
- For H.264 the tool reads no parameter set: it goes by the index alone. An
  H.264 file whose index hid B pictures in this way would be cut after any
  picture, with a picture out of place at the end of a range. No such file is
  known; the H.264 copies of that pipeline have indexes that show their order,
  and are refused.
- The archives of the current pipeline are not affected: their parameter sets
  state that no picture is held back, and they are cut after any picture. So
  does the parameter set the AMD encoder writes.

### Stopping it and what it returns

The cut stops on Ctrl-C (SIGINT) and on SIGTERM. Started with
`--follow-stdin`, it also stops when a line `q` or `quit` arrives on its
standard input and when that input ends, which is how a program that starts
the tool stops it and how the tool notices that the program is gone. Without
the flag the standard input is not read, so `nohup`, `ssh -n` or a closed
input do not stop a cut.

The tool can be started with its standard input, output or error closed.
Before a command opens a file, the tool opens `/dev/null` in the place of each
of the three that is closed: what it says there is dropped, and no file of the
cut gets such a descriptor's number, so no line of the tool is written into a
file. Where `/dev/null` cannot be opened, the tool ends with status 1 before
the command begins.

A stop is taken between two pieces of the copy, 4 MiB each, and after the
commit's synchronization where it arrives during that. The tool then closes
and removes its temporary file, says `stopped; no file was written` and ends.
On a local disk that takes no time. On a network share the close first sends
what the share does not have yet, less than 40 MiB: cuts of 4.9 GB stopped a
third and two thirds of the way ended 0.1 to 0.3 s after the signal, in four
tries. A program that stops the tool should still give it a few seconds, and
more on a slow share, before it sends SIGKILL.

A tool that is killed outright cannot clean up. Where the file system has
unnamed temporary files, as the disks of a Linux host do, nothing is left: the
temporary has no name, and the system frees it with the process. On a file
system without them, which a network share is, two hidden entries stay beside
`OUT.mp4`: the file `.hstream-program-output-XXXXXX`, which holds what was cut
so far and can be as large as the cut, and the empty directory
`.hstream-program-cleanup-XXXXXX`. The tool does not remove them later, also
not when it cuts into the same directory again. Remove them by hand when no
cut into that directory is running: `rm` the file, `rmdir` the directory.

| Exit status | Meaning |
| --- | --- |
| 0 | the cut is in `OUT.mp4` |
| 1 | it failed: a file could not be read or written, or the source is damaged. The tool leaves no `OUT.mp4`, unless its line says that the file holds the cut: a commit that failed after the file had its name ("What it takes and what it refuses") |
| 64 | the command line is not one the tool takes |
| 65 | an input was refused by name: a source of the list above, a line of the list of ranges, a range without a picture, an `OUT.mp4` that exists |
| 69 | `SOURCE.mp4` or `RANGES.txt` is not there |
| 130 | it was stopped; no file was written |

### What it cannot do

- Begin a range exactly where asked. It begins on the IDR picture before,
  seconds early where those are far apart.
- Draw anything: no title, no caption, no marker, no smaller size. Every
  picture is the source's.
- Join ranges of two files, or of two sources with different encodings.
- Leave silence where the source has no sound. The cut's sound has no gaps.
  Where the source has no sound under some of a range's pictures, because its
  sound begins late or ends early, the cut closes the gap with the sound that
  follows, and that sound is heard early, under the pictures that had none.
- Cut a source whose index shows B frames, such as the H.264 copies some older
  tools made.
- Promise that every player plays through the joins. The decoders named above
  took them. A phone, an Apple or a Windows player and a browser's HEVC
  decoder were not tried.
- Clean up after being killed outright (SIGKILL, a power cut) on a file
  system without unnamed temporary files, which a network share is: a hidden
  `.hstream-program-output-…` file and a `.hstream-program-cleanup-…`
  directory stay beside `OUT.mp4` until somebody removes them. "Stopping it
  and what it returns" says how.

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

The decoder is the host's, and that is part of the test. Two of its HEVC
cases exist for what a decoder does at a join: ranges that begin again at a
key picture the range before them has just left, which FFmpeg 8 only takes on
an IDR picture, and a stream with B pictures behind an index rewritten to hide
them, as the older masters have it. A host with FFmpeg 8, such as Ubuntu
26.04, runs them against the decoder that drops pictures; the hand-made half
holds the same rules on every host by where each range begins and ends.

`src/apps/hstream-shifts/` is the tool, one source a command.
`//src/apps/hstream-shifts:shifts_tool_test` runs it on hand-written MP4s and
needs no ffmpeg. A local disk answers at once where a share makes a cut wait,
so the test preloads `slow_file_shim.so` (`SlowFileShim.c`) into the tool for
those cases: it makes `fsync`, `close` and `sync_file_range` of the cut's
output wait, records the `sync_file_range` calls the cut hands its output over
with, and fails one of them where a case asks for a write the file system did
not take.
