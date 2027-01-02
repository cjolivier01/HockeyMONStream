# Shift videos

A shift video shows one player's shifts of a game, one after the other. This
document describes what exists of that, as eleven commands of one tool:

- `hstream-shifts cut` copies time ranges out of a published archive into one
  new MP4.
- `hstream-shifts import` makes a game's shift list from a table of shifts,
  from one player's list of times, from the document a detector writes or
  from the league's shift rows.
- `hstream-shifts list` prints a list with the game's corrections applied:
  each player's shifts, what to check, what to look at first.
- `hstream-shifts video` cuts a video for each player from a list, and a
  review file of the shifts and candidates that want a look.
- `hstream-shifts roster` keeps the numbers each side wore, and the number
  another source lists a player under.
- `hstream-shifts correct` says of a shift that it is the player's, that it is
  not, or whose it is, one command a word, and takes a word back.
- `hstream-shifts sheet` writes a list as a sheet for a spreadsheet program,
  and `correct --sheet` takes the sheet back with what a person changed in
  it: a second way to correct.
- `hstream-shifts scan` reads the sweater numbers of a finished run into the
  run's evidence file, which is what shifts are found from. The tool starts a
  program of its own for it, `hstream-shifts-scan`, which stands beside the
  tool.
- `hstream-shifts solve` finds each player's shifts from that evidence and the
  game's roster, and writes them as the run's list.
- `hstream-shifts detect` is the two in one: it scans a run, in that same
  program, and then solves it, in the tool.
  `docs/shift-detection.md` describes what a scan and a solve do, how well,
  and what they get wrong.
- `hstream-shifts stills` writes one picture of a player: a crop for each of
  his shifts where his number was read, side by side, so that the shift that
  shows somebody else stands out. It reads pictures as a scan does, and runs
  in the scan's program.

## From a finished run to a player's video

A finished run has left its Program archive and its telemetry database in the
game directory. This is the whole way from there, on a game called `game-a`.

**1. Find the shifts.**

```
$ hstream-shifts detect ~/Videos/game-a
```

`detect` scans the run and then solves it. The scan reads the sweater numbers
out of the archive's key pictures, about a quarter of an hour for a game on a
desktop, on the CPU. For a game nobody typed a roster for it then stops,
because shifts are found for the numbers a roster lists. After the scan's
own lines, the last of which is the numbers it read, it prints those that
show again and again on each of two sweater colours, as a roster to type, and
ends with status 69:

```
numbers read, with the looks that read each (24 numbers): 32:61 12:54 41:54 14:50 37:50 19:49 ...
the numbers shifts-3.evidence shows again and again, on each of two sweater colours:
  one side:  11,12,13,14,15,16,17,18,19,21
  the other: 31,32,33,34,35,36,37,38,39,41
nothing says which of the two is home. A goalie's number is among them as a skater's: type it as g and the number. As they stand:
  hstream-shifts roster /home/me/Videos/game-a --set home=11,12,13,14,15,16,17,18,19,21 --set away=31,32,33,34,35,36,37,38,39,41
hstream-shifts detect: the game has no roster, and shifts are found for the numbers of one: type it with `hstream-shifts roster /home/me/Videos/game-a --set SIDE=LIST`, a side at least, and run `hstream-shifts solve /home/me/Videos/game-a`
```

**2. Type the roster.** The owner's side as the owner knows it, with the
goalie marked; the other side from a scoresheet, from the suggestion, or not
at all ("A game's roster"):

```
$ hstream-shifts roster ~/Videos/game-a --set home=11,12,13,14,15,16,17,18,19,21,g30 --own home
saved the roster as revision 1: /home/me/Videos/game-a/_hockeymon/shifts/roster.json
```

A typed side is worth more than a suggested one: the suggestion finds about
nine of ten numbers that were worn, adds one in twenty that nobody wore, and
takes a goalie for a skater. A side nobody typed is solved with the suggested
numbers all the same, and the list says so.

**3. Solve.** `detect` again finds the scan done and solves; `solve` alone
does the same and takes seconds:

```
$ hstream-shifts solve ~/Videos/game-a
HSTREAM_SHIFTS stage=solve done=0 total=4
...
HSTREAM_SHIFTS stage=solve done=4 total=4
solved shifts-3.evidence with the roster of revision 1: 20 skaters, 80 shifts of which 0 without a read, 14 candidates: /home/me/Videos/game-a/_hockeymon/shifts/shifts-3.json
home: 10 skaters, 40 shifts; fewer than five named in 0.0% of the play
away: 10 skaters, 40 shifts; fewer than five named in 0.0% of the play; nobody on the roster, its numbers taken from the evidence: 31,32,33,34,35,36,37,38,39,41
warning: the roster lists no player of away: its 10 numbers are what the evidence shows on the other sweaters, a goalie's among them as a skater's. A solve with away on the roster takes the roster's numbers instead
`hstream-shifts roster /home/me/Videos/game-a --set away=LIST` says who played for away
reading the evidence took 0.0 s, the solve 0.2 s; peak memory 80.9 MB
```

**4. Look at the list**, and at what wants a look first ("Look at a list",
"What to look at first"):

```
$ hstream-shifts list ~/Videos/game-a
$ hstream-shifts list ~/Videos/game-a --review 20
$ hstream-shifts list ~/Videos/game-a --player home:17
$ hstream-shifts stills ~/Videos/game-a --player home:17
```

The last writes one picture of the player, a crop for each of his shifts
("A grid of stills"): whoever a shift shows instead of him is seen at a
glance.

**5. Say what is wrong.** A shift that is not his, a candidate that is, a
stretch he was on the ice ("Correct a list"). A number that did not play, or
one that is worn and not listed, is a change of the roster, and the run is
solved again: the solver then places everybody else with that knowledge, and
what a person said of single shifts still applies to the new list.

```
$ hstream-shifts correct ~/Videos/game-a --player home:17 --drop 3
$ hstream-shifts roster ~/Videos/game-a --set home=11,12,13,14,15,16,17,18,19,x21,g30
$ hstream-shifts solve ~/Videos/game-a
```

Somebody who would rather change a table than type a command a shift writes
the list as a sheet, changes it in a spreadsheet program and hands it back
("Correct with a spreadsheet").

**6. Cut the video** ("A player's video"):

```
$ hstream-shifts video ~/Videos/game-a --player home:17
$ hstream-shifts video ~/Videos/game-a --own
```

The videos are in `~/Videos/game-a/shifts/`. Nothing in these steps uses a
GPU. `solve` reads no video: the archive is read by the scan, and again when a
video is cut.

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
| 75 | try again: `SOURCE.mp4` changed its size after the cut had read its index; no file was written |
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

## A game's shift lists

A shift list says which player was on the ice from when to when. A game keeps
its lists in its private state, one JSON document a list:

```
GAME/_hockeymon/shifts/
  imported-scoresheet.json     a list somebody imported under the name "scoresheet"
  shifts-3.json                the list detected in the run of GAME_telemetry-3.db
  shifts--frame135-8.json      the same for a run with a label, GAME_telemetry--frame135-8.db
  corrections.json             what a person said of the game's shifts ("A game's corrections")
  roster.json                  the numbers each side wore ("A game's roster")
  shifts-3.evidence            what a scan of that run read: no list, and no JSON
  .lock, work/                 the commands' own
```

A scan writes a run's evidence, and `solve` makes the run's list of it
("Find a run's shifts"). The names are fixed: a detection's list is
`shifts` and then what its run's database has between `_telemetry` and its
extension, which is also what an older `hstream_telemetry-3.db` gives. An
import's is `imported-NAME`, where NAME is typed by the person who imports: a
small letter or a digit, then up to 31 small letters, digits, underscores and
hyphens. The name is never taken from the imported file's name, since such
files are often named for a player. One more thing is refused: a name by
which the game's inventory would take the list for another kind of file. The
inventory tells what a file is by parts of its name, and today a file whose
name holds `journal`, `recovery` or `hstream-finalize-` is listed as recovery
state. `import` asks the inventory about the name before it reads anything,
says which part of the name it was, and ends with status 64.

Three things hold for every list:

- **A player is a side and a number.** The side is `home` or `away`. The
  number is the one worn in this game: one or two digits, with a zero before
  it kept (`7`, `07` and `00` are three numbers), or `u1` to `u9` for a
  sweater that shows none. On a command line that is `home:17`.
- **No name.** A list has no member for a person's name, and none for a note
  or a title. "A game registered with the web service", below, says why.
- **Times are game time**, the position in the synchronized recording, in
  whole milliseconds. It is the clock of the scoreboard timeline too. It is
  not the position in an archive: an archive begins at the start its run was
  launched with, and a run launched at `00:02:51` puts game time `00:12:10`
  at `00:09:19` of its video.

A list is derived: nobody edits the file. Importing again under the same name
replaces it, and so does solving a run again. What a person corrects is kept
apart, in the game's corrections,
and applied whenever a list is read: by `list`, by `video`, by `correct` and
by `sheet`.

### Import a list

```
hstream-shifts import GAME --name NAME FILE --format table|times|list|rows [--player SIDE:NUMBER] [--side SIDE]
    (--clock game | --clock archive --archive FILE [--archive-start TIME]) [--bounds stay|clip]
    [--teams TEAM=SIDE,TEAM=SIDE] [--game-id ID] [--no-wait] [--follow-stdin]
```

`GAME` is the game directory, `NAME` the import's name and `FILE` what is
imported, 4 MiB at most; `/dev/stdin` reads it from a pipe. The game's id,
which its archives and databases are named for, is the directory's name;
`--game-id ID` states it for a directory that is named otherwise. The id is
written into the list, and a list is JSON, whose texts are UTF-8: a directory
whose name is in another encoding needs `--game-id` too.

```
$ hstream-shifts import ~/Videos/game-a --name scoresheet shifts.csv --format table --clock game
imported 4 shifts of 3 players as imported-scoresheet: /home/me/Videos/game-a/_hockeymon/shifts/imported-scoresheet.json
```

#### The four formats

**`--format table`** is a table of shifts of any number of players. Its first
line names the columns:

```
side,number,start,end,confidence
home,17,00:12:10,00:12:55,0.93
home,17,00:15:02,00:15:41,
home,4,00:12:31,00:13:20,1
away,9,00:12:10,00:13:02.5,0.8
```

| Column | Holds |
| --- | --- |
| `side` | `home` or `away` |
| `number` | the number worn, as above |
| `start`, `end` | a time, `[[H:]MM:]SS[.mmm]`, as in a list of ranges for `cut` |
| `confidence` (optional) | how sure the shift is, from 0 to 1; an empty cell is 1 |
| `inferred` (optional) | `true` or `1` where no read of the number supports the shift; an empty cell is `false` |
| `reads` (optional) | how many reads of the number support it |

The header's names are taken in small or capital letters and in any order. A
column of another name is not read and nothing of it is stored, which is how a
table with a column of players' names is imported without them. Cells are
separated by tabs where the header line holds a tab and by commas otherwise. A
cell can stand in double quotes, with two quotes for one inside it. A line of
blanks and a line that begins with `#` are passed over, and so is a byte
order mark before the header. A row with more cells than the header has
columns is refused; a row with fewer is read with empty cells at its end.

**`--format times`** is one player's list: a start and an end a line, the
format of a list of ranges for `cut`. `--player SIDE:NUMBER` says whose it is.

```
$ cat times.txt
00:09:19 00:10:04
00:12:11 00:12:50
# a line that begins with # is passed over
00:15:39.5 00:16:13
$ hstream-shifts import ~/Videos/game-a --name seventeen times.txt --format times --player home:17 \
      --clock archive --archive game-a-program_4k_output-with-audio-3.mp4
imported 3 shifts of 1 player as imported-seventeen: /home/me/Videos/game-a/_hockeymon/shifts/imported-seventeen.json
its times were positions in game-a-program_4k_output-with-audio-3.mp4, which begins at 00:02:51.000 of the game (sidecar)
```

**`--format list`** is the JSON document a shift detector writes. Its `clock`
member is `archive_seconds` or `game_seconds` and has to be the clock the
command line states. It names its players by a team and a number, and where
its teams are not called `home` and `away` the command line says which is
which: `--teams A=home,B=away`. Nothing guesses that. A team the command line
gives no side is refused where a player or a row names it.

What is taken from such a document: for each player the shifts (`start`,
`end`, `confidence`, `inferred`, `reads`, and the detector's `votes` and
`posterior`) and the `candidates`, which are intervals one of the detector's
decoders shows and its vote drops; the `unnamed` rows, time on the ice nobody
could be named for, with how many of a side's places stood empty (`slots`);
the stretches of `play` and the `periods`; and from `teams` what told the
sweaters apart, the numbers that were found and are on no roster, the listed
numbers a found one replaced, the listed numbers that were never read, and the
goalies, who are listed as players without a shift. A player without a shift
is listed too. Other members are not read.

A time in such a document is a number of seconds. It is taken where it is a
whole number of milliseconds (`604`, `611.5`, `58.125`) and refused otherwise,
so nothing is rounded.

**`--format rows`** is the league's file of shift rows, `stats/shift_rows.csv`:
one row a shift of one team's players, which the owner's statistics tool
writes from his sheets (HockeyMONWeb's `scripts/parse_stats_inputs.py`,
`_write_shift_rows_csv`). The file is one team's and does not say which, so
`--side SIDE` does; and its video seconds are positions in an archive, so it
takes `--clock archive --archive FILE`.

```
Jersey #,Player,Period,Game Seconds,Game Seconds End,Video Seconds,Video Seconds End,Source,Import Key
```

| Column | What is made of it |
| --- | --- |
| `Jersey #` | the number the scoresheet lists, one or two digits: the number worn, unless the roster says a scoresheet lists one of the side's players under it ("A game's roster", `--known-as`), who is then the player |
| `Video Seconds`, `Video Seconds End` | the shift, as positions in the archive: seconds, or `[[H:]MM:]SS[.mmm]`. A row with both cells empty has no place in an archive: it is counted and left out |
| `Player`, `Import Key` | not read. The first is a person's name and the second a hash over it: nothing of either is stored, printed or logged, and a row that is refused is named by its line |
| `Period`, `Game Seconds`, `Game Seconds End`, `Source` | not read: the scoreboard's clock at both ends says nothing of where a video shows the shift |

The three columns that are read are found by their names, wherever they
stand, so a file with its columns in another order is the same file. The
list records the format as `rows`.

```
$ hstream-shifts import ~/Videos/game-a --name league stats/shift_rows.csv --format rows --side home \
      --clock archive --archive game-a-program_4k_output-with-audio-3.mp4
imported 7 shifts of 4 players as imported-league: /home/me/Videos/game-a/_hockeymon/shifts/imported-league.json
its times were positions in game-a-program_4k_output-with-audio-3.mp4, which begins at 00:05:00.000 of the game (sidecar)
of the file's 9 rows, 7 are shifts of the list and 2 have no video times and are left out
the file's 52 is home:22, by what the roster says a scoresheet lists him as
```

The statistics tool writes a jersey without a zero before it, so a player who
wears `07` is `7` in the file: `roster --known-as scoresheet home:07=7` says
so, and the import's last lines say which numbers it read that way.

#### Which clock the times are on

No start is assumed. The command line says what the file's times are:

- `--clock game`: they are game time already.
- `--clock archive --archive FILE`: they are positions in that archive of the
  game, as a player shows them. The archive is named by its file name in the
  game directory. The import adds the game time at which the archive begins
  and says where it read that.

Where an archive begins is read from the first of these that states it:

1. a completed receipt of a managed run in the game's private state that
   names the archive;
2. for a file that is named as the game's archives are
   (`GAME-ROUTE_output[-with-audio][--LABEL][-N].mp4`,
   `docs/output-labels.md`), the run of the telemetry database that name
   pairs it with (`GAME_telemetry-3.db` for
   `GAME-program_4k_output-with-audio-3.mp4`, or the older
   `hstream_telemetry-3.db`), where that database is in the game directory.
   What the run's own launch record states comes first: the game time of the
   run's first sample where the run recorded it, which a run of the AMD
   application does, else the start the run was launched with, and in a
   database of an older desktop the launch's one `--start-time` argument
   where it is the playback start saved with it. Then a completed receipt
   that names the database, then the sidecars of that run's archives where
   they state one start between them;
3. the archive's own sidecar, `FILE.hstream-archive.json`;
4. `--archive-start TIME`.

A file of any other name is of no run by its name, whatever number the name
ends in, and no database is asked for it: a Highlights reel
`GAME-highlights-program-7-1.mp4` is not a video of run 1, and another game's
archive or a video named for a player that ends in a run's number is not that
run's either. A master of the older pipeline, which is named without the
game's id (`tracking_output-with-audio-3.mp4`), is such a file too. Such a
file begins where a receipt that names it, its own sidecar or
`--archive-start` says. `GAME` in an archive's name is the game's id as the
import has it: the directory's name, or `--game-id`.

The import's last line says which it was, and the list records it:
`(receipt)`, `(launch.first-sample-time-ns)`, `(launch.start-time-ns)`,
`(launch-arguments)`, `(sidecar)` or `(person)`. Where none of the four states
a start the import is refused and says that no start is assumed. A start given
with `--archive-start` that is not the recorded one is refused with both, and
one that agrees changes nothing. A start is a game time within 24 hours: what
a source states past that is not used, and the import says so. The archive
need not be in the game directory any more: the list then names it and its
start, and the import says that it is not there.

#### What an interval is

`--bounds stay` says that an interval is a player's stay on the ice, from
coming on to leaving, stoppages included. `--bounds clip` says that an
interval is what a video should show, as it stands. A table and a detector's
document are stays unless the command line says otherwise; a list of times is
clips, because that is what such lists have been, and so are the league's
rows.

#### What is refused, and what is not checked

A file that breaks a rule is refused by the place of the fault: `line 4: the
number is not a player's number: one or two digits, or u1 to u9`, or for a
detector's document `players[3].shifts[0].end is at or before its start`. A
team's report and its members are named with the team's name
(`teams.A.never_read[1]`), which is a name `--teams` gave a side, or `home` or
`away`. Nothing is written then.

Beside the place, a refusal repeats no text the import cannot read, since it
can be a name. Of what the import can read it repeats three things: the name
of a column that a table's header gives twice (`line 1 names the column side
twice`); the side and the number of a row that is one shift more than its
player may have (`line 258 is one shift more than a player may have (256):
home:17`); and the `clock` of a detector's document where it is one of the two
and not the command line's.

Refused by name: a shift that ends at or before its start; a time past
24 hours of game time; a file without any shift; a table without one of its
four columns, or with one twice; a detector's document that is not JSON, that
lists a player twice or that names a goalie it also gives shifts; more than
64 players a side, 256 shifts a player, 256 candidates a player, 4096 unnamed
rows, 4096 stretches of play or 16 periods.

Of a file of shift rows, by the line: a first line without one of the three
columns that are read, which is named beside the nine the writer writes, or
with one twice; a row with one of its two video cells and not the other, with
a video cell that is no time, or with a jersey that is not one or two digits;
a file none of whose rows has its video times; and a roster that knows two of
the side's players by one number of the file. The limits above are refused by
the file's own line.

A game's id and an archive's name are bytes of a directory and of a command
line, and either is refused where it is not UTF-8: `game_id must be UTF-8`,
`source.archive.name must be UTF-8`, by the names of the list's members they
would be. No command reads a list that holds a text in another encoding.

Not checked: whether a number is on the game's roster, and whether two
intervals of one player overlap. Both are kept as they are. `list` names a
player with a shift who is not on the roster among its checks, where the
roster lists his side's players ("Look at a list"), and counts the time two
intervals share once.

### Look at a list

```
hstream-shifts list GAME [--shifts NAME | --run N] [--player SIDE:NUMBER | --review N | --json]
    [--format times|chapters --player SIDE:NUMBER [--archive FILE] [--game-id ID]] [--follow-stdin]
```

`list` never prints a list as it was written: the game's corrections are
applied to it first ("A game's corrections"), as `video` applies them. What it
shows is what a video would be cut from.

```
$ hstream-shifts list ~/Videos/game-a --shifts imported-detected
imported-detected: game game-a, imported from a detector's list, made 2026-12-29T15:00:35Z
an interval is a stay on the ice
the archive game-a-program_4k_output-with-audio-3.mp4 begins at 00:02:51.000 of the game (sidecar)
corrections: 3 statements apply, 1 of them to what this list says already
home
  8   12 shifts, on ice 00:11:40.000, in play 00:08:02.000
  17  14 shifts, on ice 00:13:05.000, in play 00:09:11.000, read 86%, 2 without a read, video holds 11: 2 uncertain, 1 dropped, 3 to review, 4 candidates, video out of date
  30  goalie, no shifts
away
  9   13 shifts, on ice 00:12:30.000, in play 00:08:40.000, 1 to review
unnamed, home: 21 stretches over 00:04:10.000
periods estimated from the play (imported): 1 from 00:11:51.250 to 00:27:31.000
home, found and not on the roster: 71
home, on the roster and never read: 22
to check (times are positions in game-a-program_4k_output-with-audio-3.mp4)
  home:22 is on the roster and has no shift
  home: more than 5 skaters named in 3 stretches of play, 00:00:41.000 in all; the longest from 00:28:11.000 to 00:28:36.000; 6 at most
  home:17: shifts 4 and 5 are 12.000 s apart
  home:8: shift 9 lasts 00:05:31.000
```

A player's line says, each part only where it has something to say:

- how many shifts he has. A shift a person dropped is counted: it keeps its
  number ("The numbers a person sees").
- `on ice`, the length of his shifts that stand, with whatever two of them
  share counted once, and `in play`, how much of that lies in the list's
  stretches of play, in a list that carries them. The two are different
  lengths, because a stay holds the stoppages inside it. For a list of clips
  the first length is called `clips`.
- `read 86%`, the share of his time on the ice that lies in shifts a read of
  his number supports, where that is not all of it, and `2 without a read`,
  how many shifts no read supports. The share is rounded down, so a player
  with a guess never reads 100%. A player the reader cannot see is shown as
  that, with his guesses counted.
- `video holds 11: 2 uncertain, 1 dropped`, where a video of his would not
  hold every shift: how many it holds, and why not the others ("Which shifts a
  video holds").
- `3 to review` and `4 candidates`: what a person is shown to look at ("What to
  look at first").
- `video current` or `video out of date`, where he has a video under
  `GAME/shifts`: whether a cut made now would write the newest one that is no
  review file again as it is. That is `video`'s own test, the hash of the
  cut's plan against the one the video's sidecar records, so `list` plans the
  cut: it reads the index of the archive the video was cut from. For a game
  with an archive of 13.5 GB on a local disk and videos of three players,
  `list` took 0.05 s, against 0.01 s without a video. A video is held to each
  way it can have been cut: with `--include-uncertain` or without, with
  `--no-trim` or without. So a correction that changes no picture of a video
  leaves it current: a stay that grows where no play is, or past the
  archive's end. Where that archive cannot be opened the line says `video not
  checked`, and the reason is said once on the standard error. The game's id
  is its directory's name for this, as for `video` without `--game-id`.

The line `corrections:` says how many statements of the game's corrections
apply to this list, and how many of them say what the list says already, as a
confirmation does. A statement that was taken back is not counted, so a list
whose every statement was taken back prints what the list without corrections
prints. After the players come the time nobody was named for, the periods,
which are estimates from the play and never a game clock, a side's report,
the numbers read often that no roster holds, the checks and the list's
warnings, each where the list has any.

The checks are questions for a person, not faults. A goalie, by the list or
by the roster, is not counted among a side's skaters, is not asked for a
shift, and is not asked about a stay that is long or soon.

| Line | When |
| --- | --- |
| `home:22 is on the roster and has no shift` | a dressed skater of the game's roster has no shift that stands |
| `home:9 is on the roster as not dressed and has a shift` | a player the roster marks with `x` has one |
| `home:71 has a shift and is not on the roster` | a side whose roster lists players lacks a player with a shift. A side without players is not checked: its numbers are taken from what was read |
| `home: more than 5 skaters named in 3 stretches ...` | more skaters of a side are on the ice at once than a side has, in play where the list carries play: how many stretches, how long together, the longest, and the most at once |
| `home:17: shifts 4 and 5 are 12.000 s apart` | he is back sooner than `shifts.video.merge_gap_seconds`, 30: most often one stay that was found in two parts, which a video joins |
| `home:8: shift 9 lasts 00:05:31.000` | a stay of `shifts.review.long_shift_seconds`, 300, or more: several shifts found as one more often than one. Of 3,383 hand-recorded stays of skaters in eight games, 12 lasted that long |
| `the archive ... was paired with the run on a person's word, not by its name` | the list says so |
| `the roster's numbers changed since this list was made with them` | a detected list records the hash of the roster it was made with, and the game's roster has another now |

Which list is read:

- `--shifts NAME` reads the list of that name (`imported-scoresheet`,
  `shifts-3`);
- `--run N` reads the detection of the run with that number;
- with neither, the detection of the highest run number, and an import only
  where it is the game's only list. A game with more than one list to choose
  from is answered with their names.

`--player home:17` prints one player's shifts a line each, and below them his
candidates that nobody answered:

```
$ hstream-shifts list ~/Videos/game-a --player home:17
home:17 in imported-detected: 3 shifts, on ice 00:01:44.000, in play 00:01:20.000, video holds 2: 1 dropped, 1 to review, 1 candidate
     1  period 1  00:09:19.000  00:00:45.000  0.93  7 reads   imported
     2  period 1  00:13:32.000  00:00:59.000  0.61  2 reads   imported, for review
     3  period 2  00:31:02.000  00:00:56.000  0.44  no read   dropped
    c2  period 2  00:41:07.000  00:00:48.000  0.38  0 reads   shown by presence
times are positions in game-a-program_4k_output-with-audio-3.mp4
game-a-shifts-home-17-program_4k-3-v1.mp4: out of date
```

A line holds the shift's number, the period it begins in, in a list that has
periods, where it begins, how long it is, how sure the list is of it, how
many reads support it (`no read` for a guess), and its state: one of the six
of "A game's corrections", then `not in the video` where a player's video
leaves it out, and `for review`. A candidate's line begins with its number,
written `c2`, and ends with the decoder that shows it. The times are positions
in the list's own archive, which is what a player shows while that archive
plays; a list that names no archive prints game time, and the line under the
shifts says which. Last come his videos under `GAME/shifts`, each with whether
a cut made now would write it again as it is (`current`, `out of date`, or
`not checked` without its archive).

`--review N` prints what to look at first: "What to look at first" has it.

`--format times --player home:17` prints the clips a video of that player
would hold as `HH:MM:SS HH:MM:SS` lines, positions in the archive the video
would be cut from, or in the one `--archive FILE` names: the lines `cut`
takes, and the owner's own clipper. A start is rounded down and an end up to
the whole second, so a line holds its clip whole, and two lines that then
touch are one. This view opens that archive, for where its pictures end, and
reads it as `video` does, with the same refusals. `--game-id ID` states the
game's id for it where the directory is named otherwise.

`--format chapters --player home:17` prints the index of his newest video
that is no review file, from its sidecar, as a video host's description takes
chapters:

```
$ hstream-shifts list ~/Videos/game-a --format chapters --player home:17
0:00 Shift 1 of 14 · Period 1
0:56 Shift 2 of 14 · Period 1
```

The first line is written `0:00` wherever its clip begins: a host wants the
first chapter at the video's start, and a video's first seconds lead into its
first shift anyway. `--archive FILE` asks for the newest video that was cut
from that archive. Both formats print their lines and nothing else on the
standard output; what they read is said on the standard error.

`--json` prints the default view's players, the unnamed time and the warnings
as one JSON object, schema `hstream-shifts-summary-v1`: the list's name,
`game_id`, `created_utc`, `source`, `bounds`, and for each player `side`,
`number`, `role` where the list has one, `shifts`, `on_ice_ms` (or
`clips_ms`), `in_play_ms` where the list carries play, `read_ms`, `inferred`,
`in_video`, `uncertain`, `dropped`, `to_review` and `candidates`; then
`unnamed` (a `side` where the row has one, `stretches`, `length_ms`) and
`warnings`. That is less than the text has: what an import was made from or
which run a detection is of, where the archive or the run begins, how many
statements apply, a player's video, the periods, a side's report, the numbers
on no roster and what is to check are not in it.

`list` writes nothing into the game and takes no lock: a document is replaced
whole, so a reader finds the one from before a save or the one after it. It
reads the baseline's `shifts` section, since what a video holds and what is
for review are settings, and ends with status 78 where a key of it is missing.

### The document

A list is one JSON object, indented, of schema `hstream-shifts-v1`, 4 MiB at
most, and every text in it is UTF-8. A reader refuses another schema by its
name and passes over members it does not know.

| Member | Holds |
| --- | --- |
| `schema` | `hstream-shifts-v1` |
| `created_utc` | when the list was made, `YYYY-MM-DDTHH:MM:SSZ` |
| `game_id` | the game's id |
| `bounds` | `stay` or `clip` |
| `clock` | what ties the list's times to a video: `origin_ns`, the game time of the first picture of the list's archive (for a detected list, of the run's first sample), and `origin_source`, where that was read. A detected list also keeps the run's synchronization here (`frame_rate`, `left_offset_ns`, `right_offset_ns`, `input_start_times`, `first_chapters`). A list imported on game time without an archive has no `clock` |
| `source` | `kind`, `imported` or `detected`. An import: `format` and the `sha256` of the imported file's bytes. A detection: `database`, `run_id`, `started_utc`, `sample_count`, and what made it (`evidence`, `generator`). Either: `archive`, the list's archive by `name` with its `route`, `size` and `start_time_ms` where they were known |
| `teams` | for `home` and `away`, what a detector reports of a side: `decided_by` (what told its sweaters from the other side's), `matched_numbers`, `sweater_rgb`, `discovered` (numbers found that the roster lacks, each with `number`, `looks`, `segments`, `explained`), `replaced` (listed numbers a found one took the place of) and `never_read` (listed numbers no read shows) |
| `play_source`, `play`, `periods` | where the play came from; the stretches of play as `[start_ms, end_ms]`; the periods as `number`, `start_ms`, `end_ms` |
| `players` | for each player `side`, `number`, `role` (`goalie`; a skater has none), `shifts` and `candidates` |
| `players[].shifts[]` | `start_ms`, `end_ms`, `confidence`, `inferred`, and where a source gives them `reads`, `votes`, `posterior` and `best_look`, the surest read inside the shift |
| `players[].candidates[]` | `start_ms`, `end_ms`, `decoder`, `confidence`, `reads`, `posterior`, and `best_look` where the candidate has a read: the surest read inside it, as a shift has its own; at most 256 a player |
| `best_look` | of a shift or a candidate: `time_ms`, the game time of the read; `sample_id`, the run's sample, which is the picture before it in the list's archive counted from one; `box`, the player's box on the stitched canvas, and `archive_box`, the same box in the pixels of the list's own archive, each as left, top, width, height; `text`, the digits read; `confidence` |
| `unnamed` | time on the ice nobody was named for: a `side`, or a `number` both sides wear, with `start_ms`, `end_ms`, `reads` and `slots` |
| `off_roster` | numbers read often that no roster holds: `number`, `side`, `reads` |
| `warnings` | at most 64 lines a program wrote, 256 characters each |

Players stand home before away, and a player's shifts by their start. Within
a side an import orders the players by number; a detection lists a side's
skaters in the roster's order, a number it found beyond the roster after
them, then the side's goalies and its sweaters without a number. A shift runs
from `start_ms` up to and not including `end_ms`.

The real numbers of a list are `confidence`, `posterior`, `explained` and
`votes`: confidences and other shares from 0 to 1, and a mean from 0 to 16.
They are written to three decimals, and the JSON library then prints the
nearest double with seventeen digits, so `0.93` stands in the file as
`0.93000000000000005`. A reader takes `1` and `1.0` alike. A number in a
detected list's `input_start_times` is not rounded: that member stands as it
was given.

### What the commands do to a game

What `import` leaves in a game is under its `_hockeymon`: the list in
`_hockeymon/shifts/`, written whole through `_hockeymon/shifts/work/`, a
directory that stays; the shift lock beside the list,
`_hockeymon/shifts/.lock`; the game's inventory, `_hockeymon/manifest.json`,
where the list stands as saved state of the producer `shifts`, with the
inventory's lock, `_hockeymon/.manifest.lock`; and the game's admission lock,
`_hockeymon/.game-operation.lock`, which the look for an owner makes in a game
that has private state, so a game that had none gets it with its second
import. The game's root gains no file. A game that had no private state gets
its `_hockeymon` with the first list, and the desktop shows such a game as it
shows a game without settings.

`solve` leaves the run's list, saved as an import's is. `scan` leaves the
same and one file more, the run's evidence, published the
same way and under the same look and lock. While it scans it writes nothing
into the game: its work is a file on a local disk of the host, which it
removes when the evidence is published (`docs/shift-detection.md`, "Where the
work is written").

Before it writes, `import` looks whether an operation owns the game: a Play, a
calibration, an export. If one does, nothing is written and the import ends
with status 75 and the owner's record. An owner's record outlives a run that
died; the desktop's **Review ownership** releases such a game. The look takes
no claim of its own.

A list gets its name by one call, after every byte of it is written and
synchronized. The flush of `_hockeymon/shifts` comes after that, and it is
what makes the name itself last through a power cut. Where that flush fails,
the list is there, whole, and it stays, and the inventory is refreshed for it;
the import says so and ends with status 1:

```
hstream-shifts import: GAME/_hockeymon/shifts/imported-first.json holds the whole document and has its name, but a step after that failed: cannot synchronize GAME/_hockeymon/shifts: Input/output error. The file is left as it is
```

The same import again replaces the list. `roster` and `correct` say the same
line of their documents ("A game's roster", "Correct a list").

Two commands that change one game's shift documents take turns through
`_hockeymon/shifts/.lock`. The second waits and says once a second that it
does; with `--no-wait` it ends with status 75 instead. Every command takes
`--no-wait`; `cut` and `list` change no game and never wait for that lock, so
for them it changes nothing.

`import` reads one setting, `workflow.poll_interval_ms` of the baseline: for
that long it asks again while the game's admission is busy, which a save of
the game's settings makes it for a moment.

`sheet` writes one file, under `GAME/shifts/` beside the players' videos
("Where a sheet is written"), and nothing under `_hockeymon` but the admission
lock its look for an owner makes. It takes no shift lock: it reads the list
and the corrections as two whole files, and the sheet says which they were.

### A game registered with the web service

The web service keeps the set of files under a registered game's `_hockeymon`
and asks for a new registration when that set changes. Until the service's
change that passes over `_hockeymon/shifts/` is deployed, a registered game's
first shift list is such a change, as a saved `highlights.json` is today: the
service asks for the game to be registered again before it stages it, and the
new registration pins the shift documents, offers them to the owning account
for download and copies them into the workspace of each operation that copies
the game's state. That is why a list names a player by a side and a number and
has no member for a person's name: the tool cannot know whether a game is or
will be registered. Of what an import leaves in a game, the list is the one
file the service takes for new: it passes over the inventory and its lock, a
file named `.lock` and the game's admission lock already.

### Stopping them and what they return

`import` and `list` stop as `cut` does: on Ctrl-C and SIGTERM, and under
`--follow-stdin` on a line `q` or `quit` and at the end of the standard input.
A stopped import has written no list. `list` looks for a stop before it prints
and while its output is not ready for more, as the pipe to a pager is that
nobody scrolls: there a signal is seen at once, and a line or the end of the
input within a tenth of a second. A stopped `list` says so, and has printed
the beginning of its text or none of it.

What `list` prints is its result, so it ends with status 0 only when all of
it is written. Where a write fails, on a full disk or because whoever read
the output is gone, it says what the system said and ends with status 1.

| Exit status | Meaning |
| --- | --- |
| 0 | the list is written; the list is printed |
| 1 | it failed: a file could not be read or written, `list` could not write its output, or a document in the game is not JSON. The list is not written, unless the import's line says that it is: a step that failed after the list had its name ("What the commands do to a game") |
| 64 | the command line is not one the tool takes |
| 65 | refused by name: a line or a member of the imported file, a game id or an archive name that is not UTF-8, an archive start that is neither recorded nor given, a given start that is not the recorded one, a document of another schema, more than one list to choose from; for `list` also corrections that were made on another clock, and a player whose clips are asked for and who has none |
| 69 | the game directory, the file to import or the list asked for is not there; for `list` also a player the list does not hold, and a video whose chapters are asked for |
| 75 | try again later: an operation owns the game, its admission stayed busy, or `--no-wait` met another shift command. `list` writes nothing and never returns it |
| 78 | `import`: the baseline's `workflow.poll_interval_ms` is missing or is not a whole number of milliseconds from 1 to 60000. `list`: a key of the baseline's `shifts` section is missing or malformed, said by its name |
| 130 | it was stopped |

`cut` writes into no game and reads no baseline: it never returns 78, and its
one 75 is its own, a source that changed after its index was read. `video`,
`roster`, `correct`, `solve` and `sheet` have their own tables below. `scan`
returns each of the eight; `docs/shift-detection.md` says what each means for
a scan.

### What was measured

A detector's document of a whole game, 136 KB with 340 shifts of 32 players,
411 candidates and 74 unnamed rows, was imported beside a copy of its run's
telemetry database, 1.8 GB on a local disk, in 0.03 to 0.06 seconds, the start
of its archive read from that database in that time, and listed in under
0.01 seconds. The list is 193 KB. Each of the 340 intervals stands in it at
the document's seconds plus the archive's start, to the millisecond.

Where the import found an archive's start was held to five real runs of
different ages: for each, the start it read from the run's database is the one
the archive's sidecar states where the archive has one, and the one the run's
own launch record states. Two of the five are runs of an older desktop, whose
database is named `hstream_telemetry-N.db` and whose start is read from the
launch's arguments.

### What they cannot do

- Find shifts: `scan` reads the numbers and `solve` finds the shifts ("Find a
  run's shifts"). An import takes a table, a player's times, a detector's
  document that something else made or the league's shift rows.
- Change a list's file. What a person corrects stands in the game's
  corrections ("Correct a list"), and a list is replaced by importing it again.
- Tell which of two teams of a detector's document is at home.

## A player's video

```
hstream-shifts video GAME (--player SIDE:NUMBER ... | --own | --team SIDE) [--shifts NAME | --run N]
    [--route KIND | --archive FILE] [--include-uncertain | --only-uncertain] [--no-trim] [--dry-run]
    [--game-id ID] [--no-wait] [--follow-stdin]
```

`video` cuts one MP4 a player: the clips of his shifts in a list of the game,
one after the other, copied out of one archive of the game as `cut` copies
ranges. `--player home:17` names a player and can be given once for each
player wanted. `--team home` is every player of that side who has a shift,
but its goalies. `--own` is every dressed skater of the side the game's roster
calls the owner's ("A game's roster"): a roster's player whom the list does
not hold, or who has nothing to cut, is one line, as with `--team`. A call
without one of the three is refused.

```
$ hstream-shifts video ~/Videos/game-a --player home:17
list imported-scoresheet, archive game-a-program_4k_output-with-audio-3.mp4, which begins at 00:02:51.000 of the game (sidecar)
home:17: 2 of 4 shifts: 2 left out as uncertain
HSTREAM_SHIFTS stage=video player=home:17 done=214958080 total=382644318
HSTREAM_SHIFTS stage=video player=home:17 done=382644318 total=382644318
HSTREAM_SHIFTS stage=publish player=home:17 done=382644318 total=382644318 seconds=0
home:17: wrote /home/me/Videos/game-a/shifts/game-a-shifts-home-17-program_4k-3-v1.mp4: 00:01:43.749 of video in 2 ranges, 382644318 bytes; its ranges begin 1.874 s early on average and 2.286 s at most
```

The first line says which list is read, which archive is cut and where that
archive begins in game time, with where that was read. The second says how
many of the player's shifts the video holds. Then comes one progress line a
second, `done` and `total` in bytes of the video ("Progress lines of a
video", below), and the file that was written. After the last of several
players one line sums up:
`2 videos written, 1 current, 0 players with nothing to cut`.

`--dry-run` prints the plan and writes nothing: each clip with the stay it is
of, where it is shown from, for how long and where it lands in the video; then
the name the video would get, its length, its bytes and the free space of the
game's disk.

```
$ hstream-shifts video ~/Videos/game-a --player home:17 --dry-run
list imported-scoresheet, archive game-a-program_4k_output-with-audio-3.mp4, which begins at 00:02:51.000 of the game (sidecar)
home:17: 2 of 4 shifts: 2 left out as uncertain
  shift 1: on the ice 00:12:10.000 to 00:12:55.000, shown from 00:12:07.000 for 00:00:53.000, at 00:00:02.286 of the video, imported
  shift 2: on the ice 00:15:02.000 to 00:15:41.000, shown from 00:14:59.000 for 00:00:47.000, at 00:00:56.749 of the video, imported
home:17: would write /home/me/Videos/game-a/shifts/game-a-shifts-home-17-program_4k-3-v1.mp4: 00:01:43.749 of video in 2 ranges, 382644318 bytes; its ranges begin 1.874 s early on average and 2.286 s at most; 1200000000000 bytes are free
```

A dry run refuses what the cut refuses before it stages a video, in the cut's
words and with its status, and prints no plan for such a video: a sidecar
that would not keep a sidecar's rules, as an archive whose name is not UTF-8
gives one; a `GAME/shifts` that is a symbolic link or no directory of the
game, or that lies on another filesystem than the game's private state; a
video larger than the free space. It does not ask who owns the game and takes
no lock, since both are about writing: a dry run of a game that an operation
owns prints its plan.

What a dry run prints is its result, as what `list` prints is. It ends with
status 0 only when all of it is written; where a write fails, on a full disk
or because whoever read the output is gone, it says what the system said and
ends with status 1. A cut prints the same lines for whoever reads them and
goes on where nobody does: its result is the video. The synopsis that
`--help` prints, of the tool or of one command, is a result in the same
sense: it ends with status 1 where it cannot be written.

### Which shifts a video holds

`video` never reads a list as it stands: the game's corrections are applied
to it first ("A game's corrections", below). Of the shifts that leaves, a
player's video takes:

- every shift a person spoke for: one he added, one he confirmed, one he made
  longer;
- of the others, those a read of the number supports
  (`shifts.video.include_inferred: false` leaves the rest out) and that are at
  least as sure as `shifts.video.minimum_confidence`, 0.5.

A shift a person dropped is in no video. `--include-uncertain` takes the
shifts the second rule leaves out as well. `--only-uncertain` cuts a review
file instead, a file of its own with `review` in its name: the shifts that
are for review and the candidates nobody answered, a short file to look at
before saying of each whether it is his ("What to look at first"). The line
after the list's says how many shifts the video holds and why the others are
not in it:

```
home:17: 2 of 4 shifts: 2 left out as uncertain
```

An import without a `confidence` column has every shift at 1, and without an
`inferred` column none is a guess: such a list's shifts are all taken.

### What is cut for a shift

The list says what its intervals are. In a list of clips (`--bounds clip`,
which a list of times is) each interval is cut as it stands. In a list of
stays a shift becomes a clip by these rules, each with its key under
`shifts.video` in `configs/baseline.yaml`:

1. **Trim to play** (`trim_to_play: true`). In a list that carries stretches
   of play, an edge of the stay that lies in a stoppage moves to the play: the
   start to the first puck drop inside the stay, the end to the last whistle
   inside it. An edge that lies in play stays where it is, and so does a stay
   with no play inside it. `--no-trim` leaves every stay as the list has it.
2. **Lead-in and tail** (`lead_in_seconds: 3`, `tail_seconds: 5`). The clip
   runs from three seconds before that start to five seconds after that end.
3. **A long stoppage** (`maximum_stoppage_seconds: 60`). A stoppage inside the
   clip that is longer than a minute, with play of the stay on both sides, is
   cut down to the tail after its whistle and the lead-in before the next puck
   drop.
4. **Two stays close together** (`merge_gap_seconds: 30`). Two shifts of the
   video whose stays lie less than 30 seconds apart are cut as one range, with
   the time between their clips, unless a whole stretch of play lies between
   the stays. A player is back on the ice that soon so rarely that two such
   stays are one stay that was found in two parts. Clips that touch or overlap
   are one range in any list.
5. **Nothing a person removed.** No range enters the player's off-time, which
   is the time a correction took from him. A lead-in and a tail stop at its
   edge, and nothing is joined across it.
6. **The archive's ends.** A range is cut off where the archive's pictures
   begin and end. A shift with no picture in the archive is left out and
   counted (`outside the archive`).

Rule 3 applies to the stay as rule 1 left it, and holds under `--no-trim` too.

The video has one chapter a shift, placed where the clip begins, "Shift 5 of
14 · Period 2": the shift's number among all of the player's shifts in game
order, where a dropped shift keeps its place, and the period its play begins
in where the list has periods. A review file's chapters also say where the
clip begins in the archive and how sure the shift is: "Shift 10 of 14 ·
00:40:36 · 0.59". A video of more than 255 shifts has no chapters; its sidecar
is the index all the same.

### Where a range really begins

A cut copies pictures, so a range begins on the IDR picture at or before its
start ("What a cut is", above): up to 256 frames early in an NVIDIA run's
archive, 4.3 seconds at 59.94 frames a second. Over the 329 ranges of one
game's 30 skaters, of an archive at that rate, it was 2.35 seconds on
average and 4.26 at most. That is on top of the lead-in. The line that names
a video says by how much its ranges begin early, so an archive whose IDR
pictures are far apart shows there: a file with one IDR picture, its first,
gives a video that runs from the start of the archive to the last shift. A
video is always cut from IDR pictures; `cut`'s `--any-key-picture` has no
counterpart here.

Three things follow, and `video` does them before it asks for the cut:

- A range whose cut would begin at or before the end of the range before it is
  one range with it, so nothing is shown twice.
- Where the IDR picture before a range lies in the player's off-time, the
  range begins on the first IDR picture after that off-time instead. A range
  that holds no such picture cannot be cut without showing what a person
  removed: its shifts are left out and counted (`with no picture in the
  archive that a cut can begin on`). So is a shift that lies before an
  archive's first IDR picture, in a file that begins with another kind of key
  picture.
- A master of the older pipeline is cut in whole groups of pictures, which
  ends a range late. Before off-time such a range ends with the last whole
  group instead, and a short shift that lay in the group that goes is left
  out with it.

So no picture that begins in a player's off-time is in his video. A picture
is on the screen for one frame, a sixtieth of a second at 59.94 frames a
second: the last one before off-time begins is shown for as long as any other.

### Which archive it is cut from

- With neither option: the first kind of `shifts.video.routes`
  (`program_4k`, `program`, `program_mobile`, `stitched`) of which the list's
  own run has an archive in the game directory. A detected list's run is the
  one its name carries; an imported list's is the run of the archive it was
  imported against. Where that run has none of those kinds there, the list's
  own archive is taken, whatever it is.
- `--route KIND` takes the archive of that kind of the list's run.
- `--archive FILE` takes that file of the game directory.

An archive of the list's own run begins where the list's clock begins. The
list's own archive also has to be the file the list knew: the same size and
the same number of pictures, or the video is refused. Any other archive is
cut only where its start is recorded, in a receipt, a database of its run or
its sidecar, as an import reads it; `video` then says that the archive is
taken to be on the list's clock. So is an archive of the list's own run
where the list states no origin of its clock, without that sentence. No start
is assumed, and `video` takes no `--archive-start`.

A list imported with `--clock game` names no archive, so `--archive` says
which one to cut.

What the archive may be is what `cut` takes; a file `cut` refuses is refused
here by the same words.

### Where a video is written and what it is called

```
GAME/shifts/
  game-a-shifts-home-17-program_4k-3-v1.mp4
  game-a-shifts-home-17-program_4k-3-v1.mp4.hstream-shift-video.json
  game-a-shifts-home-17-program_4k-3-review-v1.mp4
  game-a-shifts-home-17-program_4k-3-review-v1.mp4.hstream-shift-video.json
```

The name is `GAME-shifts-SIDE-NUMBER-KIND-N[-review]-vK.mp4`:

- `GAME` is the name of the game directory, cleaned as the Highlights export
  cleans a name: every run of characters other than letters, digits, `_` and
  `-` becomes one `_`, the `_` at both ends go, and the rest is cut at 64
  characters.
- `KIND` and `N` are the archive's: the kind as its name spells it between
  the game's id and `_output` (`program_4k`, `stitched`, `tracking` for an
  older master), and its number. An archive without a number gives no `N`,
  and a file whose name is no archive's gives `archive`. A run's label is not
  in the name: a game's numbers are one series whatever the labels.
- `review` stands in the name of a review file.
- `vK` is the version: one more than the highest that any entry of
  `GAME/shifts` has under that name.

No name holds a person's name: it is made of the directory's name, a side and
a number.

**A video is published once and never replaced.** Cutting the same player from
the same archive again writes the next version, and the highest version is the
current one. `video` first looks whether the newest version is already what it
would cut, by a hash of the plan that its sidecar keeps, and then writes
nothing and says so:

```
home:17: current: /home/me/Videos/game-a/shifts/game-a-shifts-home-17-program_4k-3-v1.mp4
```

So a batch that was stopped is simply run again, and after a correction only
the players whose plan changed get a new version. The plan is the archive, the
ranges and the chapters. A video asked for with other switches is another
plan: `--include-uncertain` after a plain video writes version 2, and the
plain video asked for after that is written again as version 3, because the
newest version is what counts. Earlier versions stay until their owner removes
them.

How a video gets there:

1. The command looks whether an operation owns the game, as `import` does, and
   takes the shift lock. It looks again once it has the lock, since the wait
   can be as long as another player's cut. With several players it does both
   for each.
2. `GAME/shifts` is made if it is not there. It has to be a directory of the
   game itself: a symbolic link, a file or a directory on another disk is
   refused by name, and nothing is written through it.
3. The plan's bytes have to fit the free space of the game's disk, or nothing
   is cut.
4. The video is cut into `GAME/_hockeymon/shifts/work/export-XXXXXX/`, handed
   to the file system while it is written, and synchronized. Then it is
   linked into `GAME/shifts` under its version without replacing a file, its
   sidecar after it, and `GAME/shifts` is flushed. A video that is stopped, or
   that fails before it has its name, leaves nothing in `GAME/shifts`. What a
   killed command leaves under `work/`, which can be as large as the video,
   is removed by the next shift command that writes into the game.

The game's root gains the directory `shifts` and no file.

One kind of failure comes after a video has its name, as for a cut ("What it
takes and what it refuses", above). The video gets its name by one call, its
sidecar by another, and the flush of `GAME/shifts` after both is what makes
the names themselves last through a power cut. A video that has its name is
not taken back:

- Where the sidecar cannot be written or linked, the video stays without one.
  The command says `the video is published as FILE, but its sidecar is not`,
  with what failed, and ends with status 1. A video without a sidecar is no
  plan's, so the same command again cuts the next version.
- Where both have their names and the flush fails, both stay, whole. The
  command says so and ends with status 1, and the same command again finds
  the video current:

```
hstream-shifts video: the video is published as GAME/shifts/NAME.mp4, and its sidecar beside it, but a step after that failed: cannot synchronize GAME/shifts: Input/output error. The two files are left as they are
```

### Progress lines of a video

Once a video's copy has begun, the command says a line every second until
that video is published or given up, whatever it is waiting for, as `cut`
does ("Progress lines, and a cut onto a network share"). Each line names the
player:

- `HSTREAM_SHIFTS stage=video player=SIDE:NUMBER done=N total=M`: N of the
  video's M bytes are written. The last byte is said when it is written and,
  where that write completes a piece that is handed to the file system, when
  the hand-over is through; while that waits, the count before the last write
  is said after each second.
- `HSTREAM_SHIFTS stage=publish player=SIDE:NUMBER done=M total=M seconds=S`:
  the video is being synchronized and given its name, and its sidecar after
  it, for S seconds so far. It is said when that begins, with `seconds=0`,
  and after each second of it.
- `HSTREAM_SHIFTS stage=discard player=SIDE:NUMBER done=N total=M seconds=S`:
  the video was stopped or has failed while it was copied or synchronized,
  and what was staged is being closed and removed, for S seconds so far. It
  is said only when that takes a second.

Before a copy begins there is no progress line: while the command waits for
another shift command that changes the game, it says that on its standard
error once a second.

The staged file is handed to the file system while it is written, 16 MiB at
a time, as a cut's output is. So `done` counts bytes the disk or the share
has, to within 40 MiB; the synchronization at the end has little left to
wait for; and a video that is stopped gives up no more than that.

### What leaves the videos alone

- **The game's inventory** does not list them. A video's record is the sidecar
  beside it. So `GAME/shifts` can be moved to another disk without anything in
  the game depending on it; the next `video` then refuses a `shifts` that is
  a link, and says so.
- **A run's number.** The next run of the game is numbered from the files of
  the game directory itself. Nothing under `GAME/shifts` is read for it, and a
  video's name ends in `-vK`, which is no run's number.
- **Archive and camera discovery.** The desktop's archive lists read the game
  directory's own files, and camera discovery enters only `cam1`, `cam2` and
  so on.
- **`scripts/find_obsolete_mp4s.py`**, the sweep of superseded exports, takes
  a file only by an export's, a telemetry file's, a configuration's or a
  mask's name. It lists no video, no sidecar and no shift document, removes
  none with `--clean`, and links none into a media library. It does not sweep
  an earlier version of a player's video either: nothing does.
- **The web service's registration** pins the video files that lie directly in
  the game directory. A file under `GAME/shifts` is not one.

One thing to keep out of `GAME/shifts`: a PNG named exactly as a video beside
it, with `.png` for `.mp4`. A cleaning step of the Python stitcher removes
such a picture. `video` writes none, and it counts any entry that carries a
version, a picture too, when it picks the next one. `stills` writes its
grids there under a name no video has, and refuses a name of a person's own
that is a video's beside it ("A grid of stills").

### The sidecar

`NAME.mp4.hstream-shift-video.json` is one JSON object, schema
`hstream-shift-video-v1`, 1 MiB at most:

| Member | Holds |
| --- | --- |
| `side`, `number` | whose video it is |
| `form` | `copy`, or `review` for a review file |
| `created_utc` | when it was cut |
| `duration_ms` | the video's length |
| `plan_sha256` | the hash of the plan, by which a later `video` knows the file is current |
| `archive` | the archive it was cut from: `name`, `size`, `frames` and `start_time_ms`, the game time of its first picture |
| `list` | the list's file `name` and the `sha256` of its bytes |
| `corrections_revision` | the revision of the game's corrections that were applied; 0 where the game had none |
| `ranges[]` | what was copied: `start_ms` and `end_ms` in game time, as the cut really began it, on its IDR picture, and `at_ms`, where the range begins in the video |
| `clips[]` | one a shift: `shift`, its number in the player's list when the video was cut; `id`; `period` where it has one; `stay_ms`, the stay's start and end; `range`, the range it lies in; `at_ms`, where its clip begins in the video; `title`, its chapter's |
| `candidates[]` | in a review file that shows candidates, one a candidate, as a clip: `candidate`, its number among the player's candidates in the list; `id`, `candidate:SIDE:NUMBER:SECOND`; `period`; `span_ms`, the candidate's start and end; `range`; `at_ms`; `title`. A player's video has no such member |

The ranges tile the video: the first begins at 0, each next one where the one
before ends, and the last ends with the video. So a position `p` of the video
lies in the one range with `at_ms <= p < at_ms + (end_ms - start_ms)`, and its
game time is `start_ms + (p - at_ms)`. That is how a moment somebody saw in a
player's video is turned back into game time.

### A game's corrections

`GAME/_hockeymon/shifts/corrections.json` holds what a person said of the
game's shifts. `correct` writes it ("Correct a list"), and `list`, `video`,
`correct` and `sheet` read every list through it. It is one JSON object,
schema `hstream-shift-corrections-v1`, 1 MiB and 4096 statements at most:

```json
{
  "schema": "hstream-shift-corrections-v1",
  "revision": 3,
  "clock": {"right_offset_ns": 12345678, "frame_rate": [60000, 1001]},
  "redo": [],
  "statements": [
    {"action": 1, "kind": "off", "scope": "shift", "side": "home", "number": "17",
     "start_ms": 2817000, "end_ms": 2889000, "created_utc": "2026-12-29T18:04:11Z"},
    {"action": 1, "kind": "on", "side": "home", "number": "71",
     "start_ms": 2817000, "end_ms": 2889000, "created_utc": "2026-12-29T18:04:11Z"},
    {"action": 2, "kind": "off", "scope": "span", "side": "home", "number": "8",
     "start_ms": 912000, "end_ms": 925000, "created_utc": "2026-12-29T18:09:40Z", "void": true}
  ]
}
```

A statement is a span of game time for one player. It names no shift, no run
and no list, so it holds for every list of the game, also for one detected
later.

| Statement | Says | Does to the player's shifts |
| --- | --- | --- |
| `on` | he was on the ice for the whole span | The span is joined into one shift with every shift it touches or overlaps. A dropped shift of which it covers at least `shifts.correct.drop_share`, one half, is taken back whole and joined too |
| `off`, scope `span` | he was not on the ice anywhere in the span | The span is cut out of every shift, exactly. A piece that is left shorter than `shifts.correct.minimum_piece_seconds`, 6, goes with it, unless `on` statements speak for at least half of that piece |
| `off`, scope `shift` | the shift that was found here is not his | Every shift of which the span covers at least one half is dropped whole: it stays in the list, with its number, as dropped. From any other shift the span is cut as above |

The statements of a player are applied in the order of the file, so a later
one wins where two speak of the same time. A statement with `"void": true` was
taken back and is passed over. Then each shift has a state, which `list
--player` and `video --dry-run` print at the end of its line:

| State | When | In a video |
| --- | --- | --- |
| `dropped` | an `off` of scope `shift` took it | never |
| `added` | it overlaps no shift of the list: a person said so | always |
| `confirmed` | it overlaps a shift of the list, and `on` statements speak for at least half of it | always |
| `edited` | it overlaps a shift of the list, is not confirmed, and a statement moved one of its ends | always where an `on` lies in it; otherwise by the confidence and the reads of the list's shifts it overlaps |
| `detected`, `imported` | no statement changed it | by the rule of "Which shifts a video holds" |

The player's off-time is every moment an `off` covers, with the whole of each
shift one dropped, less what a later `on` took back.

Two shapes of these rules are worth knowing. A span-scoped `off` over a whole
shift takes the shift out of the list, and the shifts after it move up by one;
only a shift-scoped `off` leaves a dropped shift in its place, so that the
numbers a person saw stay. And both scopes look at the list as it is when it
is read: an `off` of scope `shift` over 0 to 60 s still drops that shift when
a later detection finds it from -1 to 61 s.

What a reader refuses:

- A statement whose `kind` or `scope` this build does not know refuses the
  whole file by that word. A statement that is passed over could put a shift
  back into the video of a player it was taken from.
- Corrections made on another clock. `clock` holds what defined game time when
  the first statement was made: the stitcher's two offsets, the source starts,
  each camera's first chapter and the frame rate, each there or not. Where the
  list states the same member, the chapters and the starts have to be equal
  and an offset within one frame period; otherwise `video` says which member
  differs and by how much, and cuts nothing. Where the two share no member,
  it says that the clock is taken on trust.

`revision` rises with every save. A save reads the file again under the shift
lock and is refused where somebody else saved meanwhile ("Another editor saved
these corrections. Reopen before saving."). `correct` reads, changes and saves
under the lock, so no other command's save lies between; the rule is for an
editor that holds the document open. `redo` lists the actions that were taken
back, in that order, and `action` numbers what one command said: its
statements are taken back together.

### Sizes and times to expect

A video's size is the archive's bit rate times the video's length, and its
length is the player's clips. Planned from a detector's shifts of three whole
games, 84 skaters: a skater's video is 6 to 42 minutes, 19 at the median, in
5 to 26 ranges. One team's skaters are together 3.3 to 5.5 hours of video for
a game of an hour. From a 4K copy of 29.5 Mbit/s that is 1.3 to 9.2 GB a
skater and 43 to 73 GB a team: three to five times the game's own 4K archive.
The trim to play makes these videos a fifth shorter than the stays are.

The time is the time to read the clips and write them. Two players' videos, 15
minutes 50 seconds in 12 ranges (3.5 GB) and 24 minutes 38 seconds in 16
ranges (5.4 GB), were cut from a 13.5 GB archive of 61 minutes in 19 seconds
on a local disk. Planning copies and decodes nothing: of the archive it reads
the index and a few bytes of the pictures a range may begin on or ends with. A
dry run of one player took 0.04 seconds, measured before a dry run also looked
at `GAME/shifts` and at the free space.

On a network share the time is the share's. Measured on one, with the game a
private copy on the share, its 13.5 GB archive too: one player's video of
5.4 GB in 16 ranges took 131 s where its ranges had to be read from the share,
and 39 to 41 s in three runs where the host still held them in memory. In
each of the four the command said a line every second (the longest time
without one was 1.00 s), and 0.11 to 0.12 s of the run were the publication.
Stopped a third and two thirds of the way, it ended 0.17 to 0.23 s after the
signal in four tries, with nothing in `GAME/shifts` and nothing under `work/`.
Killed half way, it left 2.8 GB under `work/`, which the next `video` removed
before it began. Staged whole and synchronized in one call, as `video` wrote
before it handed its file over in pieces, the same video took 42 s with its
ranges in memory: the last progress line came after 1.7 s and 40 s without a
line followed it, and stopped a second into the run, the command ended 23 and
24 s after the signal, because closing the staged file sent what was written
so far to the share before the file was removed.

### What was measured

- **The trim to play.** On three games with hand-recorded shifts, the trim
  costs 0.67 % of the play the players were on for that the same clips show
  without it, 446 of 66,697 player-seconds; for one of 85 players it is over
  5 % (5.1 %, 16 seconds of 310), and the median is 0.59 %. That is on a
  detector's own stays, trimmed to detected play. On the hand-recorded stays
  themselves it is 0.55 %, 2.4 % for the worst player.
- **The join.** Of 1,296 hand-recorded shifts, the 30 seconds join two pairs
  that are two shifts, and show 32 seconds on the bench for it. Of the
  detector's 1,293 stays, 20 pairs are shown as one range, 15 of them by the
  merge gap alone and 5 because their clips overlap anyway: in six the player
  was on the ice throughout, one shift found in two parts; in fourteen he was
  off for some of the gap, and the joins show 230 seconds of that in all.
- **The mapping of the sidecar.** At five positions of two real videos, among
  them the first pictures after a join and the last two seconds, the picture
  at the position in the video and the picture at the game time the sidecar
  gives for it, looked up in the archive, were the same picture, and the
  archive's pictures before and after it were others.
- **Names.** In a copy of a real game that holds two players' videos, a
  second version of one and a review file, each with its sidecar: the
  finalizer published a stand-in run's three archives into it under the number
  after the game's last run, and then ended with status 1 at the stand-in's
  telemetry database, whose game was not the publication's; the archive list
  and camera discovery gave the same answers with `GAME/shifts` there and
  moved aside; none of the eight names reads as an archive's or a camera
  file's; and the sweep listed the export that run superseded and no file of
  `GAME/shifts`.
- **The other settings.** The baseline's comments give these beside the keys
  of `shifts.video`. The lead-in is three seconds because a detected puck drop
  is within 1.3 to 1.6 s nine times in ten, and a change on the fly is known
  to about three seconds; the tail is five because a detected whistle is
  within 3.7 to 5.2 s nine times in ten, and late after goals. A stoppage of
  more than 60 s is cut down, where the median stoppage is 26 s. A player is
  back on the ice within 30 s in 0.1 % of 6,331 hand-recorded rests, which is
  why two stays that close are joined. A shift no read of the number supports
  is left out because in eight games such shifts were right 72 to 80 % of the
  time, where all shifts were right 90.5 to 94.5 %; and under a confidence of
  0.5 a detected shift is right about half the time, 20 of 36 in eight games.
  The two values of `shifts.correct` were reasoned, not measured: half of a
  shift, and six seconds, twice the three a boundary is known to.

### Stopping it and what it returns

`video` stops as `cut` and `import` do, and looks for a stop before each
player's plan as well. A dry run is stopped where it prints, as `list` is:
before every piece of its plan, and within a tenth of a second while its
output is not ready for more; it then says that it was stopped before the plan
was printed to its end. A cut that is stopped has published
nothing; players cut before it keep their videos. Within a video a stop is
taken between two pieces of the copy, 4 MiB each, and after the video's
synchronization where it arrives during that. What was staged is then closed
and removed: on a local disk that takes no time, and on a network share the
close first sends what the share does not have yet, less than 40 MiB. As for
`cut`, the command can be started with its standard input, output or error
closed: no file of the game gets such a descriptor's number.

| Exit status | Meaning |
| --- | --- |
| 0 | every video asked for is written or was current; with `--dry-run`, every plan is printed |
| 1 | it failed: a file could not be read or written, a document of the game is not JSON, a dry run could not write its plan to the standard output, or the game's inventory could not be refreshed after the videos were written. The video it failed at is not in `GAME/shifts`, unless the command's line says that it is published: a step that failed after the video had its name ("Where a video is written and what it is called") |
| 64 | the command line is not one the tool takes |
| 65 | refused by name: an archive that is not the file the list knew, or whose start is recorded nowhere; two archives of the kind asked for; corrections of a kind this build does not know, or made on another clock; a `GAME/shifts` that is no directory of the game; a video larger than the free space; an archive whose name is not UTF-8, which a video's sidecar cannot name; a player who was named and has no shift to cut |
| 69 | not there: the game directory, the list, an archive to cut from, a player the list does not hold, a side without a shift; with `--own` the game's roster, its own side, or a dressed skater of that side |
| 75 | try again later: an operation owns the game, its admission stayed busy, `--no-wait` met another shift command, the game's shift documents kept changing while a video was planned, or the archive changed after the command had read its index |
| 78 | a key of `shifts.video`, `shifts.correct` or `shifts.review` in the baseline is missing or malformed, said by its name; or `workflow.poll_interval_ms` is |
| 130 | it was stopped |

With several players, one who is not in the list or has nothing to cut does
not stop the others: the rest are cut, and the status is the first such
finding's. It stays that where the inventory cannot be refreshed after the
videos are written, which is said. With `--team` a player with nothing to cut
is one line and no finding. That line is on standard output for a player who
was named too: it is his line among the players' lines, which the line that
sums up counts, and the status says that he was refused. Anything else ends
the command at that player.

The 75 for an archive that changed is `cut`'s: the archive's size is compared
with the size its index was read at, when a video is planned and when its
copy begins, and nothing else of a change is looked for.

Every value comes from the baseline alone: no user overlay and no game setting
is read, and none has a fallback in the program.

### What it cannot do

- Begin a clip exactly at its lead-in. A range begins on an IDR picture, up to
  256 frames earlier in today's archives: 4.3 seconds at 59.94 frames a
  second.
- Draw anything: no name, no title card, no marker on the player. Every
  picture is the archive's. Chapters are the only labels, and phones and video
  hosts do not show a file's chapters.
- Make a smaller file. A video has the archive's resolution and bit rate; the
  mobile copy is H.264 at the same size.
- Cut one video from two archives.
- Find shifts: a list comes from an import.
- Tell whether a list's times are right. A video shows what the list says.
- Remove an earlier version, or anything else it published.
- Clean up after being killed outright (SIGKILL, a power cut): what was
  staged by then, as large as the video at most, stays under
  `GAME/_hockeymon/shifts/work/` until the next shift command that writes
  into the game removes it.

## A game's roster

```
hstream-shifts roster GAME [--set SIDE=LIST ...] [--own SIDE] [--copy-from OTHER_GAME]
    [--known-as SOURCE SIDE:NUMBER=OTHER ...] [--show] [--no-wait] [--follow-stdin]
hstream-shifts roster GAME --suggest [--run N] [--follow-stdin]
```

`GAME/_hockeymon/shifts/roster.json` says which numbers each side wore in the
game, and which side is the owner's. It is the game's and not a run's: who
wore what does not change between two runs of one recording. It is an input a
person types, not a truth: `list` says which of its numbers have no shift and
which players with a shift it lacks.

```
$ hstream-shifts roster ~/Videos/game-a --set home=4,8,17,22,g31,u1,x9 --own home
saved the roster as revision 1: /home/me/Videos/game-a/_hockeymon/shifts/roster.json
$ hstream-shifts roster ~/Videos/game-a
roster revision 1, own side home
home: 4,8,17,22,g31,u1,x9
away:
```

- `--set SIDE=LIST` types a side: numbers with commas between them, each one
  or two digits or `u1` to `u9` for a sweater that shows none, each once, 64 at
  most. `g` before a number marks a goalie and `x` a player who is on the
  roster and is not dressed tonight, so that a season's roster is kept and a
  scratch is marked, not removed. The list replaces the side, in the order it
  is typed. `--set away=` types a side without players, which is allowed: its
  numbers are then taken from what was read. `--set` is given once a side.
- `--own SIDE` says which side is the owner's: the side `video --own` cuts,
  and the side `--copy-from` copies from in the other game and to in this one.
- `--copy-from OTHER_GAME` takes the owner's players of another game's roster,
  as that roster has them, to this game's own side: the owner's team is at
  home in one game and away in the next, and the opponent is another. So the
  other roster has to say its own side, and this one too, with `--own` in the
  same command where it does not yet. A side typed in the same command is
  typed last.
- `--known-as SOURCE SIDE:NUMBER=OTHER` says under which number another
  source lists a player: `--known-as scoresheet home:22=52` for a player who
  wears 22 and stands on the scoresheet as 52. `SOURCE` is `scoresheet`, which
  `import --format rows` reads, or `analyst`, an analyst's table, which is
  kept and which nothing reads yet. `OTHER` is one or two digits. The player
  has to be on the roster, and a side cannot have two players under one
  number of one source. **An entry is taken away** with nothing after the
  `=` (`home:22=`), or with the number he wears (`home:22=22`): both say that
  the source lists him as he is worn, which is what a roster says of a player
  without the entry. The option is given once for each entry, and is applied
  after a side that the same command types.
- `--show` prints the roster after a change; `roster GAME` alone prints it,
  and after the two sides what each source calls a player:
  `home, known as: 22 is 52 on the scoresheet, 31 is 1 in the analyst's table`.
- `--suggest` prints a roster the evidence of a scan suggests, and writes
  nothing: the numbers each of two sweater colours shows again and again, as
  the `--set` words to type them with, and after them every number the scan
  read with the looks that read it, the most read first. Where the roster
  lists one side's players, the side that holds more of their numbers is said
  to be that side and the other is the one to type; where it lists neither,
  nothing says which of the two is home. A goalie's number is among them as a
  skater's. `--run N` names the run where the game has the evidence of more
  than one; no other option goes with `--suggest`. `docs/shift-detection.md`,
  "Without a roster", has the rules and how good they were measured to be.

What `roster GAME` alone prints is its result, as what `list` prints is, and
so is what `--suggest` prints (and what `detect` prints of it for a game
without a roster): it
ends with status 0 only when all of it is written, says what the system said
and ends with status 1 where a write fails, and is stopped where it prints. A
command that changes the roster says its lines, the roster `--show` asks for
among them, for whoever reads them and goes on where nobody does: its result
is the document.

What the roster says already is not written again, and the revision stays. A
side that is typed for the first time is written, also where it is typed
without players: the document gains the side and its next revision, and
`roster GAME` shows the sides it showed.

The document is one JSON object, schema `hstream-shift-roster-v1`, 64 KiB at
most:

```json
{
  "schema": "hstream-shift-roster-v1",
  "revision": 3,
  "own": "home",
  "teams": {
    "home": {"players": [
      {"number": "4"}, {"number": "17"},
      {"number": "22", "known_as": {"scoresheet": "52"}},
      {"number": "31", "role": "goalie", "known_as": {"analyst": "1"}},
      {"number": "u1"},
      {"number": "9", "dressed": false}
    ]},
    "away": {"players": [{"number": "12"}, {"number": "35", "role": "goalie"}]}
  }
}
```

| Member | Holds |
| --- | --- |
| `revision` | rises with every save |
| `own` | `home` or `away`; left out until somebody says |
| `teams.home`, `teams.away` | a side's `players`, 64 at most; a side that is left out has none |
| `players[].number` | the number worn in this game, the key, once on its side; the same number on the other side is another player |
| `players[].role` | `goalie`; a skater has none |
| `players[].dressed` | `false` for a player who did not play; left out otherwise |
| `players[].known_as` | the number another source has the same player under, where it is not the number worn: `scoresheet` and `analyst`, each one or two digits. `roster --known-as` writes it; `roster` shows it, keeps it where a side is typed again, and copies it with its player under `--copy-from` |

It holds no name and no note about a player. A sweater without a number is
told from another by looking, not by a description. A member a later build
wrote stays where a side is typed again, and so does what the document says
of a player whose number stays.

`roster` reads, changes and saves the roster under the game's shift lock, and
a save is refused where the file is no longer what the edit began from
("Another editor saved this roster. Reopen before saving."), the rule the
corrections have. Before it takes the lock, which makes a game's private
state, it tries the edit once on the roster as it stands: a command that is
refused, as a copy into a game that says no own side is, or a `--known-as`
for a player the roster does not hold, leaves a game without private state as
it was.

A roster that has its name is saved, also where a step after that fails: the
flush of its directory ("What the commands do to a game"), or the refresh of
the inventory. The command then says which step failed, prints what it prints
after a save, and ends with status 1. The same words again find that the
roster says them already.

A detected list records the roster it was made with as a hash over each side's
numbers with their roles and whether they are dressed, home before away and a
side's players by number as text, and over nothing else. The order the numbers
were typed in, the own side and what another source calls a player leave it
as it is.

| Exit status | Meaning |
| --- | --- |
| 0 | the roster is saved, or shown, or says that already |
| 1 | it failed: a file could not be read or written, a roster is not JSON, the roster or the suggestion that was asked for could not be written to the standard output, or a step failed after the save, where the line says that the roster is saved: its directory could not be flushed, or the inventory could not be refreshed |
| 64 | the command line is not one the tool takes: a side that is not written as one among it, and a `--known-as` that is not `SOURCE SIDE:NUMBER=OTHER` |
| 65 | refused by name: a roster of another schema or one that breaks a rule, a copy from a roster that says no own side, a copy into a game that says none, a number of a source that another player of the side is known by already |
| 69 | not there: the game directory, the game's roster where it is to be shown, the other game or its roster, the evidence a suggestion is read from, the player a `--known-as` names |
| 75 | try again later: an operation owns the game, its admission stayed busy, or `--no-wait` met another shift command |
| 78 | the baseline's `workflow.poll_interval_ms` is missing or malformed, which only a command that changes the roster reads; for `--suggest`, a key of `shifts.solver` or `shifts.scan` |
| 130 | it was stopped, and the roster was not changed |

## Find a run's shifts

```
hstream-shifts solve GAME [--run N] [--from TIME] [--to TIME] [--no-wait] [--follow-stdin]
hstream-shifts solve --evidence FILE --roster FILE --out FILE [--game-start TIME] [--from TIME] [--to TIME]
    [--follow-stdin]
hstream-shifts detect GAME [--run N] [--work-dir DIR] [--game-id ID] [--no-wait] [--follow-stdin]
```

`solve` reads the evidence a scan left of a run and the game's roster, finds
the shifts of each player the roster lists, and writes them as the run's
list, `GAME/_hockeymon/shifts/shifts[--label]-N.json`. It reads no video and
uses no GPU: a few seconds and a few hundred megabytes for a game.
`docs/shift-detection.md`, "The solver", says how it works, how good it was
measured to be and what it gets wrong.

```
$ hstream-shifts solve ~/Videos/game-a
HSTREAM_SHIFTS stage=solve done=0 total=4
HSTREAM_SHIFTS stage=solve done=1 total=4
HSTREAM_SHIFTS stage=solve done=2 total=4
HSTREAM_SHIFTS stage=solve done=3 total=4
HSTREAM_SHIFTS stage=solve done=4 total=4
solved shifts-3.evidence with the roster of revision 2: 20 skaters, 80 shifts of which 0 without a read, 14 candidates: /home/me/Videos/game-a/_hockeymon/shifts/shifts-3.json
home: 10 skaters, 40 shifts; fewer than five named in 0.0% of the play
away: 10 skaters, 40 shifts; fewer than five named in 0.0% of the play
reading the evidence took 0.0 s, the solve 0.1 s; peak memory 80.9 MB
```

What it says:

- First the evidence and the roster's revision, how many skaters were solved,
  their shifts and how many of those no read of the number supports, the
  candidates, and the list's file.
- Then a line a side: its skaters and their shifts, and in how much of the
  play fewer than five of them are named. Where they apply, the line goes on
  with the numbers the side was solved with because the roster lists nobody
  of it; the numbers found worn that the roster does not list
  (`worn and not on the roster: 21`) and the listed numbers taken off for
  them (`on the roster, hardly seen and taken off for it: 75`), both for a
  person to confirm; and the listed numbers no look read (`never read: 66`).
- Then the list's warnings, a line each, which `list` prints again: a side
  nobody typed, sweaters that could not be told apart by colour, players
  whose sweaters show no number, fewer than three decoders with a say, a run
  that drew into its own picture, a frame rate the play was not measured at,
  a detector that boxes bodies twice, a solve between two game times.
  A warning is a sentence of the list, which a window and a page show as
  well: it says what is so and names no command. Under the warnings `solve`
  says how a command answers two of them, a line each: `roster GAME --set
  SIDE=LIST` for a side nobody typed, `correct` with `--same-as` or `--on`
  for a player whose sweater shows no number.
- Last, how long reading the evidence and the solve took, and the most memory
  the process held.

`HSTREAM_SHIFTS stage=solve done=N total=4` comes before each of the solver's
four steps, `done` from 0 to 3, and once more when the last is through.

**Which evidence.** The game's, where it has the evidence of one run. Where
it has more, `--run N` says which, and the game is answered with their names
without it. Two runs that share a number under two labels are solved by
their files.

**Which players.** The dressed players of the game's roster. A skater gets
shifts; a goalie is listed without any, because no shift is found for a
goalie; a sweater that shows no number (`u1` to `u9`) is listed without any
too, and `correct --on` or `--same-as` gives him his. A player marked `x`,
not dressed, is left out. Two dressed players of one side whose numbers are
one value, `7` and `07`, are refused: a read cannot tell them apart. A side
the roster lists nobody of is solved with the numbers the evidence suggests
for it, and the list warns of it. A game without a roster is not solved: it
ends with status 69 and the two commands that make one.

**`--from TIME` and `--to TIME`** are game times. Nothing before the one and
after the other is solved, and no shift reaches outside them. Two times with
nothing of the run between them are refused, with where the run lies. They
are for
an archive that begins before the game does or ends after it: a warm-up and
the handshakes are skating bodies with numbers on them, and what the solver
makes of them was not measured.

**Solving again** writes the run's list anew: after the roster changed, after
a scan with `--restart`, with another baseline. The game's corrections are
kept apart and apply to the new list as they did to the old one, because a
correction holds a stretch of game time and not a shift's number. A video cut
from the older list is `out of date` in `list` where its shifts changed.

**Without a game.** `solve --evidence FILE --roster FILE --out FILE` solves
an evidence file with a roster file and writes the list to `FILE`, replacing
a file of that name; it takes no lock, asks for no owner and refreshes no
inventory. The list names the evidence by its file's name. An evidence a
scan wrote states the game time at which its run begins; for one that does
not, `--game-start TIME` says it.

**`detect`** is `scan GAME` and then `solve GAME`, with `--run`, `--work-dir`
and `--game-id` as `scan` takes them. A game that holds the run's evidence
already is not scanned again, so `detect` after a roster was typed solves
and no more. For a game whose roster lists nobody it prints the two sides
`roster --suggest` prints, says how to type a roster, and ends with status
69; the numbers that were read are the scan's own last line.

The two halves are two processes. The scan is the program `scan` starts,
`hstream-shifts-scan` beside the tool (`docs/shift-detection.md`, "A program
of its own"): `detect` starts it with the scan's words and with its own
standard input, output and error, and waits for it. The solve runs in the
tool itself, and only after a scan that ended with status 0. Any other end
of the scan is the end of `detect`: it ends as `scan` ends there, with the
same lines and the same status, and nothing is suggested or solved. That
holds where the program is not there, too: status 69, by the program's
name. `solve` and `roster --suggest` start no program and work without it.

A stop is one stop for the two. SIGINT or SIGTERM sent to the tool goes on
to the scan, which says what it kept and ends, and `detect` ends with the
scan's status; a `detect` after that goes on from what the scan kept. A stop
that finds the scan through ends `detect` there, before anything is
suggested or solved, with status 130 and the line `stopped after the scan,
whose evidence is in the game; no list was written`. Under `--follow-stdin`
the scan reads the standard input while it runs and the tool reads it from
then on, so the end of that input, or a line `q`, stops whichever of the two
is at work. A stop during the solve is the solve's, which writes nothing. A
stop that reaches the tool before it has started the scan starts none:
`stopped; nothing was written`, status 130.

What `solve` leaves in a game is the list, saved as an import's is: whole
through `work/`, under the shift lock, with the inventory refreshed ("What
the commands do to a game"). It looks whether an operation owns the game
twice, before it solves and before it writes. A solve that is stopped, on
Ctrl-C, SIGTERM or under `--follow-stdin`, writes nothing and says
`stopped; nothing was written`. Where a scan publishes the evidence anew
while a solve reads it, the solve ends with status 75: the list would name
one file's hash and hold another's shifts.

| Exit status | Meaning |
| --- | --- |
| 0 | the list is written |
| 1 | it failed: a file could not be read or written, an evidence file is damaged, a roster is not JSON, or a step failed after the save, where the line says that the list has its name: its directory could not be flushed, or the inventory could not be refreshed |
| 64 | the command line is not one the tool takes: a game beside the three files, `--game-start` with a game, a `--to` that is not after `--from` |
| 65 | refused by name: a file that is no evidence, one of another version or one its scan did not complete; an evidence whose game's id or files' names a list cannot state, as names that are not UTF-8 (`a shift list cannot state this run: ...`), which a scan refuses today and an earlier one did not; a roster of another schema, one that breaks a rule, or one with two dressed players of a side under one number; the evidence of more than one run and no `--run`; an evidence that states no start and no `--game-start`, or another start than the one given; a `--from` and a `--to` with nothing of the run between them; a reader or a band of the baseline that the evidence does not know |
| 69 | not there: the game directory, the run's evidence, the game's roster or a player on it, the solver's model of the baseline's name; for `detect`, also what `scan` lacks |
| 75 | try again later: an operation owns the game, `--no-wait` met another shift command, or the evidence changed while it was read |
| 78 | a key of the baseline's `shifts.solver` is missing or malformed, or `workflow.poll_interval_ms`, which a solve without a game does not read |
| 130 | it was stopped, and no list was written |

`detect` ends with its scan's status where the scan does not end with 0, so
for `detect` each status also means what it means for a scan
(`docs/shift-detection.md`, "What a scan says"): a scan that was stopped
says what it kept, and one that failed after its evidence had its name has
published it.

## Correct a list

```
hstream-shifts correct GAME (--video FILE | --player SIDE:NUMBER) (--confirm K | --drop K | --give K --to SIDE:NUMBER |
    --on A-B | --off A-B | --same-as SIDE:NUMBER) [--clock game] [--shifts NAME | --run N] [--no-wait] [--follow-stdin]
hstream-shifts correct GAME (--undo | --redo) [--shifts NAME | --run N] [--no-wait] [--follow-stdin]
hstream-shifts correct GAME --sheet FILE [--apply] [--shifts NAME | --run N] [--no-wait] [--follow-stdin]
```

One command says one thing of a game's shifts. It appends statements to the
game's corrections ("A game's corrections"), and from then on every list of
the game is read with them. The third form says in one command what a person
changed in a sheet of the list ("Correct with a spreadsheet").

| The person says | Command | Statements |
| --- | --- | --- |
| it is him | `--confirm 4` | `on` over the shift |
| it is not him | `--drop 5` | `off`, scope `shift`, over the shift: it stays in the list, dropped, with its number |
| it is number 71 | `--give 5 --to home:71` | that for the one, `on` for the other |
| he was on the ice from here to there | `--on 15:12-16:18` | `on`: a shift nobody found, or a shift that began earlier or ended later |
| he was not on the ice from here to there | `--off 4:07-4:20` | `off`, scope `span`: he left earlier than that, or came later |
| he was on with number 17 | `--same-as home:17` | one `on` for each shift a video of 17 holds: for a line-mate the reader cannot see |

```
$ hstream-shifts correct ~/Videos/game-a --video game-a-shifts-home-17-program_4k-3-review-v1.mp4 --drop 5
shift 5 of game-a-shifts-home-17-program_4k-3-review-v1.mp4: home:17 from 00:13:32.000 to 00:14:31.000 of the game, 59.000 s, confidence 0.41: dropped
home:17: 14 shifts, on ice 00:12:06.000, in play 00:08:30.000, video holds 12: 1 uncertain, 1 dropped, 1 to review
out of date: game-a-shifts-home-17-program_4k-3-review-v1.mp4
```

A command prints what it resolved, then what is left of each player it spoke
of, in the words of `list`, then each video of theirs under `GAME/shifts` that
was the cut of the list before the command and is not the cut of the list
after it (`out of date:`; `current again:` for the other way round, which an
undo can bring). It is `list`'s test, made before and after, so a video that
was out of date already is not named again, and nothing is named where the
video's archive cannot be opened, which is said instead. `video` cuts a
player's newest video again where that one is out of date. A word that
changes nothing in the list, such as a second confirmation of one shift, is
not written, and the command says so.

### The numbers a person sees

A shift's number is its place among all of the player's shifts in game order:
the ones a video holds, the ones left out, and the ones a person dropped,
which stay in the list as dropped. `list --player`, a video's chapters
("Shift 5 of 14") and its sidecar all use it. So dropping, confirming and
giving away renumber nothing: a person who watched one video and dropped
shift 5 can drop shift 9 next. Adding a shift before others, cutting one in
two, a span-scoped `off` over a whole shift, and a new detection renumber.

That is why a number is taken through what the person looked at:

- `--video FILE` takes shift 5 of that video from the video's sidecar, where
  the stay's span stands, so it is right whatever happened to the list since.
  `FILE` is the name of a video under `GAME/shifts`, or a path, also of a video
  that was moved away with its sidecar; the sidecar's own name does as well.
  The player is the video's. The list is the one the video was cut from, where
  none is named and the game still has it.
- `--player home:17` takes shift 5 of the list as it stands now. If the newest
  video of that player that holds a shift 5, a review file or not, has another
  span for it, the command is refused with both spans: the list changed under
  the number. Name the video, or cut it again.

Either way the span of game time is what is stored, never the number, so a
later detection that numbers the shifts otherwise cannot turn a correction to
another shift.

A candidate is named `c3`: its place among the player's candidates in the
list, which no statement moves. `--confirm c3` is an `on` over it, after which
a shift of his holds it: a shift of its own, or, as most candidates begin
where a shift ends or end where one begins, that shift made longer, which
then counts as a shift a person spoke for. `--drop c3` is an `off` of scope
`span` over it, since a candidate is no shift; `--give c3 --to home:71` is
both. Either answers it: `list` and the next review file show it no more.

### Times

`--on A-B` and `--off A-B` take two times written `[[H:]MM:]SS[.mmm]`, the
second after the first.

- With `--video FILE` they are positions in that video, turned into game time
  through the sidecar's ranges. Both have to lie in one range: the video shows
  other time between two, and a span over a join would speak of time nobody
  saw. A position the video does not have is refused.
- With `--player` they are positions in the list's own archive, which is what
  a player shows while that archive plays. A list that names no archive takes
  game time only.
- With `--clock game` they are game time, whatever else is named.

### Undo and redo

`--undo` takes back the newest command whose statements still apply, all of
its statements together, and prints them. `--redo` brings back what was taken
back last. Nothing is removed from the file: a statement that is taken back
stays, marked `void`. A new command after an undo ends what a redo can bring
back.

```
$ hstream-shifts correct ~/Videos/game-a --undo
took back action 3, 2 statements:
  home:22: the shift found from 00:05:20.000 to 00:05:28.000 is not his
  home:4 on the ice from 00:05:20.000 to 00:05:28.000
home:22: 1 shift, on ice 00:00:08.000, video holds 0: 1 uncertain, 1 to review
home:4: 1 shift, on ice 00:00:18.000
```

With every command taken back, `list` prints what it printed before the
first, but for the state of a video that was cut in between, which is out of
date now. A video that is cut then is the first video's bytes again, under the
next version, and `list` prints its first bytes.

### What it does to a game, and what it refuses

`correct` writes `_hockeymon/shifts/corrections.json` as `import` writes a
list: it looks for an owner of the game first, takes the shift lock, reads,
changes and saves under it, and refreshes the inventory once. Which list it
reads is asked before the lock as well: the lock makes a game's private state,
and a command that is refused for the list leaves a game without that state as
it was. The first command takes the document's `clock` from the list in use,
without the list's origin, which is a run's; a later one adds what the list in
use states and the document lacks. Where the two share no member, the command
says that the clock is taken on trust. Corrections that were made on another
clock than the list's are not applied, and nothing is written: the command
says which member differs and by how much.

Corrections that have their name are saved, also where a step after that
fails: the flush of their directory ("What the commands do to a game"), or the
refresh of the inventory. The command then says which step failed, prints what
it prints after a save, and ends with status 1. Its word is written: the same
command again finds that the list says that already, and a second `--undo`
takes back the command before.

| Exit status | Meaning |
| --- | --- |
| 0 | the statements are written, or the list said that already; for `--sheet` without `--apply`, what the sheet says is printed |
| 1 | it failed: a file could not be read or written, a document is not JSON, what a sheet says could not be written to the standard output, or a step failed after the save, where the line says that the corrections are saved: their directory could not be flushed, or the inventory could not be refreshed |
| 64 | the command line is not one the tool takes |
| 65 | refused by name: a number the video or the player does not have, with what it has; a number that is another span in the newest video; a time that is no position, or lies over a join; a list without an archive that is given no `--clock game`; a shift given to the player who has it; a line-mate with no shift a video holds; a list on another clock; a document of another schema; for `--sheet`, a file that is no sheet, a row of it by its line and column, a sheet whose list or corrections are no longer the ones it was written for, and statements the game's corrections cannot hold |
| 69 | not there: the game directory, a list, the video's sidecar, a player the list does not hold, anything to undo or to redo, the sheet |
| 75 | try again later: an operation owns the game, its admission stayed busy, or `--no-wait` met another shift command |
| 78 | a key of the baseline's `shifts` section is missing or malformed, said by its name; or `workflow.poll_interval_ms` is |
| 130 | it was stopped, and nothing was written |

## Correct with a spreadsheet

```
hstream-shifts sheet GAME [--shifts NAME | --run N] [--route KIND | --archive FILE] [--out FILE] [--game-id ID]
    [--no-wait] [--follow-stdin]
hstream-shifts correct GAME --sheet FILE [--apply] [--shifts NAME | --run N] [--no-wait] [--follow-stdin]
```

A second way to correct, for somebody who would rather change a table than
type a command a shift. `sheet` writes a list with the game's corrections
applied as comma-separated values, one row a shift. A person opens the file
in a spreadsheet program, changes rows and saves it as CSV again.
`correct --sheet` reads it, compares each row with the row that was written
and says which statements the changes are; with `--apply` it appends them, as
one command, which one `--undo` takes back.

```
$ hstream-shifts sheet ~/Videos/game-a
wrote /home/me/Videos/game-a/shifts/game-a-sheet-imported-first-v1.csv: 6 shifts of 5 players in the list imported-first, of a game without corrections
its times are whole seconds of game-a-program_4k_output-with-audio-3.mp4, which begins at 00:05:00.000 of the game (sidecar)
```

The list is chosen as `list` and `video` choose it (`--shifts NAME`,
`--run N`), and the archive as `video` chooses it (`--route KIND`,
`--archive FILE`, "Which archive it is cut from"): a sheet's times are
positions in that archive, which is what a player shows while the person
looks for a shift.

### The file

```
hstream-shift-sheet-v1,list=imported-first,list_sha256=4df0…3279,corrections=0,archive=game-a-program_4k_output-with-audio-3.mp4,start_ms=300000,length_ms=60000,rows=08b9…1233
id,side,number,start,end,at,shift,period,state
1,home,07,12,30,0:00:12,1,,imported
2,home,17,10,26,0:00:10,1,,imported
3,home,17,40,46,0:00:40,2,,imported
4,home,22,20,29,0:00:20,1,,imported
5,away,9,5,51,0:00:05,1,,imported
6,away,u1,31,36,0:00:31,1,,imported
```

The first line says what the sheet was written for: the list by its name and
by the SHA-256 of its file, the revision of the game's corrections (0 for a
game without any), the archive, the game time of the archive's first picture
and the archive's length in milliseconds, and a hash of the rows. Each of its
cells is `NAME=VALUE`, because a spreadsheet takes a hash or a revision that
stands alone in a cell for a number, and gives a long one back in scientific
notation.

The second line names the columns. Each line after it is one shift that
stands, the players in the list's order. A shift a person dropped has no row,
and neither has one that lies wholly outside the archive; `sheet` says how
many lie outside it.

| Column | Holds | Read back |
| --- | --- | --- |
| `id` | the row's number as it was written | yes: it says which row this is |
| `side` | `home` or `away` | yes |
| `number` | the number worn, or `u1` to `u9` | yes |
| `start`, `end` | where the shift begins and ends: positions in the archive, in whole seconds | yes |
| `at` | the start as a player shows it, `H:MM:SS` | no |
| `shift` | the shift's number among the player's shifts ("The numbers a person sees") | no |
| `period` | its period, in a list that has periods | no |
| `state` | what became of the shift, in `list`'s words: `detected`, `imported`, `added`, `confirmed`, `edited` | no |

A list holds milliseconds and a sheet whole seconds. A start is written as
the second it lies in and an end as the second that holds it, so the two
cells hold the shift whole; at the archive's two ends they stop. Read back,
**a cell that still shows what was written for its row is untouched**, and
the time it stands for stays the list's own, to the millisecond. A cell that
shows anything else is the whole second it shows. So a sheet that comes back
as it was written gives no statement, whatever a spreadsheet made of its
text, and a start moved from 10 to 8 begins at 8.000.

### What a person may change

- A `start` or an `end`: he came on earlier or later, or left earlier or
  later.
- A row's `number`, or its `side` and `number`: the shift is that player's.
- Delete a row: it is not his shift.
- Add a row, with `side`, `number`, `start` and `end` and no `id`: he was on
  the ice from here to there.
- The order of the rows and of the columns, columns of the person's own
  between them, and empty rows: none of that is read.

A time is written as seconds (`754`), as minutes and seconds (`12:34`) or as
hours, minutes and seconds (`0:12:34`), with a fraction of zeros or without.
A time of day is read too, since that is what a spreadsheet saves where a
time is typed: `12:12:34 AM` is `0:12:34`.

Leave as they are: the first line, the names of the five columns that are
read back, and the `id` of a row that was written.

| What changed | Statements |
| --- | --- |
| a row is gone | `off`, scope `shift`, over the shift: it stays in the list, dropped |
| a row names another player | that for the one, `on` over it for the other |
| a start is later, or an end earlier | `off`, scope `span`, over what he loses |
| a start is earlier, or an end later | `on` over what he gains |
| a row was added | `on` over it |
| nothing | none |

Every `off` stands before the first `on`. The statements are then held to the
rules a list is read by ("A game's corrections"): where those rules would show
something else than the sheet (a cut that leaves a piece shorter than
`shifts.correct.minimum_piece_seconds`, which they let go; an `on` that takes
back a shift a person dropped earlier), the statements that put it right
follow, until the list shows each player the time his rows give him. Two rows
of one player that overlap or touch are one shift in the list, and the
command says which lines they are.

### What a spreadsheet does to a sheet

LibreOffice Calc 24.2.7 was given a sheet of these six shifts, and what it
saved is kept as test data (`src/libs/shifts/testdata/sheets/`, whose
`README.md` says how each file was made):

| What was done | What came back | Read as |
| --- | --- | --- |
| opened with the defaults, saved as `.ods` or `.xlsx`, that saved as CSV | every row as wide as the widest, so the first line one cell longer; `07` as `7`; times and the first line's cells as they were | no statement |
| saved as CSV with **Quote all text cells**, or with a byte order mark | the text cells in quotes; three bytes before the first line | no statement |
| saved with `;` or a tab as the field separator, or in UTF-16 | another file | refused by what it is: `save the sheet as comma-separated values` |
| `0:00:08` typed into a start | `12:00:08 AM` under English (USA), `00:00:08` under English (UK) | eight seconds |
| `0:50` typed into an end, for fifty seconds | `12:50:00 AM`, `00:50:00`: fifty minutes | fifty minutes, with a note |

The last row is the one to know. A spreadsheet takes a typed `0:50` for ten
to one at night, and the sheet says fifty minutes from then on; nothing in
the file tells it from a typed fifty minutes. It is read as it stands, and
for each changed time that shows hours and minutes and no seconds the command
names the line, the column and the other reading:

```
hstream-shifts correct: line 5, column end: shows hours and minutes without seconds and is read as 3000 seconds. A spreadsheet writes minutes and seconds that way where it takes them for a time of day: if that is what was typed, the time is 50 seconds
```

So type a time as a whole number of seconds, or with its hours (`0:00:50`),
and read what `correct --sheet` prints before `--apply`.

A spreadsheet also shows `07` as `7`. A `7` in a changed or an added row is
the side's `07` where the side has no `7`; on a side that has both it is `7`.
A row that was written for `07` and shows `7` is untouched and stays his, and
on a side that has a `7` as well the command says so, because a person who
typed that 7 to give the shift away gets nothing of it: `correct --give`
does that.

### What is refused

A sheet is held to the list and the corrections it was written for. Against
others, every shift a new detection moved and every word said since would
come back as a correction.

- The list was imported or solved again since, or the game's corrections
  changed, by any `correct`, an undo too. The command says which, and to
  write the sheet again. So a sheet is written, changed and applied before
  anything else is corrected, and the next round begins with a new sheet.

  ```
  hstream-shifts correct: edited.csv: the game's corrections changed since the sheet was written, from revision 0 to 1: write the sheet again with `hstream-shifts sheet`
  ```
- The command names another list than the sheet's.
- The rows are not the rows this build writes for the list and the
  corrections as they stand, as after a change of a `shifts.correct` setting.
- A row cannot be read, said by its line and its column and without any text
  of the file: a time that is none, a position past the archive's end, an end
  at or before its start, a side that is neither, a number that is none or
  that neither the roster nor the list has on that side, an `id` the sheet
  was not written with or has twice. Nothing is appended for a sheet with one
  such row.
- The file is larger than 4 MiB, or holds more than 65536 rows.

### Say what it says, then apply it

```
$ hstream-shifts correct ~/Videos/game-a --sheet edited.csv
hstream-shifts correct: lines 4 and 6 overlap or touch: the list shows them as one shift of home:17
sheet edited.csv of the list imported-first, positions in game-a-program_4k_output-with-audio-3.mp4: 6 rows, 2 as written, 2 moved, 1 given away, 1 added; 1 removed
  home:22: the shift found from 00:05:20.000 to 00:05:28.400 is not his
  away:u1: the shift found from 00:05:31.500 to 00:05:36.000 is not his
  home:17 on the ice from 00:05:08.000 to 00:05:10.500
  home:17 on the ice from 00:05:25.250 to 00:05:28.400
  home:07 on the ice from 00:05:41.000 to 00:05:55.000
  home:17 on the ice from 00:05:45.750 to 00:05:50.000
6 statements
nothing is written without --apply
```

That sheet had the start of row 2 moved from 10 to 8, the end of row 3 from
46 to `0:50`, row 4 given to `home:17`, row 6 deleted and a row added for
home's `7`, which is the side's `07`, from 41 to 55. The first line counts
the rows by what became of them; the notes go to the standard error. Without
`--apply` nothing is written. With it the statements are appended through the
save every correction goes through, under one action, and the command then
prints what `correct` prints after any word: what is left of each player it
spoke of, and the videos that are out of date.

```
$ hstream-shifts correct ~/Videos/game-a --sheet edited.csv --apply
...
6 statements
home:22: 1 shift, on ice 00:00:00.000, video holds 0: 1 dropped
away:u1: 1 shift, on ice 00:00:00.000, video holds 0: 1 dropped
home:17: 2 shifts, on ice 00:00:30.400
home:07: 2 shifts, on ice 00:00:31.800
$ hstream-shifts correct ~/Videos/game-a --undo
took back action 1, 6 statements:
...
```

A sheet that says what the list says already writes nothing, with `--apply`
and without. Beside `--apply`, `--sheet` goes with `--shifts` and `--run` and
with no other word of `correct`: it names every player and every time itself.
Where neither `--shifts` nor `--run` is given, the list is the one the sheet
names.

What the command prints where it writes nothing is its result, as what `list`
prints is: it ends with 0 only when all of it is written. A write that fails
is status 1 (`cannot write what the sheet says to the standard output: ...`),
and a stop while nobody takes a line is 130. The command has given the game's
shift lock back before it prints, so a reader that takes its time holds no
other command that changes the game.

Without `--apply` the command says what `--apply` would do, and refuses what
`--apply` would refuse before it writes. A game's corrections hold 4096
statements and 1 MiB at most ("A game's corrections"): statements that do not
fit are refused with status 65 either way, and nothing is printed of them.

### Where a sheet is written

```
GAME/shifts/
  game-a-sheet-imported-first-v1.csv
  game-a-sheet-shifts-3-v1.csv
  game-a-sheet-shifts-3-v2.csv
```

The name is `GAME-sheet-LIST-vK.csv`: the game directory's name, cleaned as
a video's is ("Where a video is written and what it is called"), the list's
name, and a version that is one more than the highest any entry of
`GAME/shifts` has under that name. A sheet is never replaced: writing one
again writes the next version. It is written whole into a temporary and given
its name only then, so a `sheet` that is stopped before that leaves no sheet.
A sheet that has its name stays: where a step after that fails, the flush of
its directory, the command says that the file holds the whole sheet and is
left as it is, and ends with status 1.

`--out FILE` writes the sheet there instead, where no file is replaced
either. Two places are refused: directly in the game directory, and anywhere
under `GAME/_hockeymon`. The web service pins a `.csv` that lies directly in
a registered game's directory as one of the game's results, and refuses the
game once such a file is changed, which is what a sheet is for; and
`_hockeymon` holds what the game keeps. `GAME/shifts` is neither, and what
"What leaves the videos alone" says of a video there holds for a sheet: the
inventory does not list it, no run's number is read from it, and the sweep of
superseded exports takes no file of that name.

A sheet is no document of the game. `correct --sheet` reads one and no other
command does, and it can be removed when it has been applied. Before `sheet`
writes into
`GAME/shifts` it looks whether an operation owns the game, as `video` does;
for a sheet that goes elsewhere it does not.

| Exit status | Meaning, for `sheet` |
| --- | --- |
| 0 | the sheet is written, and the command said where |
| 1 | it failed: a file could not be read or written; a step failed after the sheet had its name, and the line says that the file is left as it is; or the sheet is written and what the command prints of it could not be, which its last line then says |
| 64 | the command line is not one the tool takes |
| 65 | refused by name: an `--out` directly in the game directory or under its `_hockeymon`, an `--out` that exists, a `GAME/shifts` that is a link or no directory, more than one list to choose from, corrections that were made on another clock than the list's |
| 69 | not there: the game directory, a list, an archive of the kind or of the name asked for, the directory of `--out` |
| 75 | try again later: an operation owns the game, or its admission stayed busy; only for a sheet that is written into the game |
| 78 | a key of the baseline's `shifts` section is missing or malformed, said by its name; or, for a sheet that is written into the game, `workflow.poll_interval_ms` is |
| 130 | it was stopped: no sheet was written, unless the stop came while the command said where the sheet is, and its line then says that the sheet was written |

## What to look at first

A detector names most shifts rightly and says of each how sure it is. What a
person is shown to look at is, of the shifts nobody spoke for:

- every shift a player's video leaves out ("Which shifts a video holds");
- every shift that is less sure than `shifts.review.below`, 0.8, which a video
  holds from 0.5 on;
- every shift no read of the player's number supports.

In eight games a detector's study measured that as about one shift in eight,
with 55 to 62% of the wrong shifts among them. It also measured the limit of
correcting shifts one by one: at most about 60% of what is wrong is a wrong
shift. The rest is time on the ice that nobody is named for, and most of that
lies in the detector's **candidates**: what exactly one of its decoders shows
and its vote therefore drops, about 300 a game, a third of them right. So a
person is shown the candidates beside the shifts, and taking one is an `on`
statement.

A candidate is open until somebody answers it: until half of it or more lies
in a shift of the player that stands, which `--confirm c3` or an `--on` over
it makes, or in his off-time, which `--drop c3` or an `--off` makes.

```
$ hstream-shifts list ~/Videos/game-a --review 20
imported-detected: 20 of 47 shifts for review, the least sure first
  home:22     3  period 1  00:20:41.000  00:00:52.000  0.31  no read   imported, not in the video, for review
  home:17     5  period 2  00:31:02.000  00:00:59.000  0.41  2 reads   imported, not in the video, for review
  ...
20 of 212 candidates, the surest first: what one decoder shows and the vote drops
  away:9     c4  period 2  00:41:07.000  00:00:48.000  0.71  3 reads   shown by presence
  ...
times are positions in game-a-program_4k_output-with-audio-3.mp4
```

`list --review N` prints the N least sure shifts of the game that are for
review, and the N surest open candidates; of two that are as sure the earlier
stands first. In a list that carries play, the candidates with no play in
them come after all the others, and the line above them says how many they
are (`20 of 411 candidates, the surest first, the 125 with no play in them
last`): they lie in an intermission or after the last whistle, where a
decoder is as sure as anywhere and nobody gains time on the ice. In one game
they were the 20 surest of 411. Such a candidate's line ends with `no play in
it`. `list --player` marks the same shifts and lists the same candidates for
one player, in the order of their numbers.

`video --player home:17 --only-uncertain` cuts the same for one player as a
review file: his shifts for review and his open candidates, a chapter each, in
the order they begin. A candidate is cut as a stay is, with the rules of "What
is cut for a shift" but the join, and its chapter says what a correction
names it by:

```
Shift 5 of 14 · Period 2 · 00:31:02 · 0.41
Candidate c3 · Period 2 · 00:41:07 · 0.38
```

After the number come the period, where the clip begins in the archive, and
the confidence. The file's sidecar lists the shifts under `clips` and the
candidates under `candidates`, so `correct --video FILE --confirm c3` finds
either. A review file is its own series of versions, apart from the player's
video.

What a review cannot find is a shift that is wrong and sure: a confident
wrong name. The checks of `list` find some of those (six skaters at once, a
roster number without a shift).

The rule was held to hand-recorded shifts on one game, with a detector's list
imported: a shift counts as right where the record has the player on the ice
for more than half of the shift's seconds of play. Of the list's 340 shifts,
76 were for review, 22%, and 32 of its 47 wrong shifts were among them. Of the
twenty that `--review 20` showed first, ten were wrong, six right, and four
held no play; twenty drawn at random held three wrong ones. Of its 411
candidates 92 were right, 193 wrong, and 126 held no play; of the twenty shown
first, eight were right, against four or five in twenty drawn at random.

## A grid of stills

```
hstream-shifts stills GAME --player SIDE:NUMBER [--shifts NAME | --run N]
    [--out FILE.png] [--game-id ID] [--no-wait] [--follow-stdin]
```

`stills` writes one picture of one player: a crop for each of his shifts,
cut out of the archive where his number was read, side by side and numbered
as `list` numbers them. A shift that shows somebody else stands out on it.

That is the one way a confident wrong name is found. A review of the unsure
shifts ("What to look at first") does not show a shift that is wrong and
sure: another player's number misread, one digit of two, a number both sides
wear. On a grid it is the one crop whose number, or whose sweater, is not
the others'. The grid is also how two players without a readable number
are told apart: each shows as himself.

```
$ hstream-shifts stills ~/Videos/game-a --player home:17
HSTREAM_SHIFTS stage=stills player=home:17 done=0 total=24
HSTREAM_SHIFTS stage=stills player=home:17 done=24 total=24
wrote /home/me/Videos/game-a/shifts/game-a-shifts-home-17-program_4k-3-stills-v1.png: home:17 in the list shifts-3: 18 shifts and 19 candidates; 24 reads; without a look: 13 no read of the number
the grid is 1482x2486 pixels, 2442481 bytes, cut out of game-a-program_4k_output-with-audio-3.mp4
```

**The picture shows players, and the players of most games here are
children.** Where a grid goes is for the person who makes it to say: by
default beside the player's videos. On its way there it is staged under the
game's private state, and has left when it has its name ("Where a grid is
written" says what a command that is killed leaves). It is never put into a
repository, a pull request, an issue or a test: every picture in this
repository's tests is drawn by the test that uses it.

### What a cell shows

The grid's first line says whose it is and of which list, `home:17
shifts-3`. Under it the grid has a cell for each of the player's shifts, in
the list's order and under the list's numbers, the shifts a person dropped
among them; then a cell for each of his candidates that nobody has answered,
`c1`, `c2` and so on as `list --player` names them.

A detection keeps, for each shift and each candidate that a read of the
player's number supports, the surest of those reads (`best_look`, "The
document"): a picture of the archive and the player's box in it. A cell
shows that box with a quarter of its larger side around it, so the stick,
the skates and who stands beside him are in the picture, and the box itself
outlined. Under the picture stand the cell's name, what became of the shift
where it is not as it was found (`dropped`, `confirmed`, `added`, `edited`),
the read's position in the archive, which is what a player shows while the
archive plays, the digits that were read, and how sure the reader was:
`5  12:34  17 .99`.

What the corrections made of the list is what the grid shows, as everywhere
("A game's corrections"):

- A shift shows the surest read the list holds of the player at a time
  inside the shift as it stands now, whichever of the list's shifts or
  candidates it was found for. Two shifts a person joined show the surer of
  their two reads; a candidate a person confirmed is a shift, and shows the
  candidate's read.
- A shift a person dropped keeps its cell and its picture, in a red frame:
  it is what he looked at.
- **A place.** A shift that was given to the player (`correct --give`) was
  found for somebody else, and the read the list kept there is of the other's
  number. The cell shows that picture all the same: it is who the person said
  this player is. It is marked as no read of his: the box and a frame around
  the picture are amber where a read's box is green, and the line under it
  says `place, read SIDE:NUMBER`. The rule is: a shift that stands and has no
  read of its own shows the surest read the list holds of another player, at
  a time inside the shift that the player's `on` statements speak for and
  that the other's `off` statements cover. A player whose sweater shows no
  number, `u1`, has no read at all, and his grid is made of such places.

A cell without a picture says why, in the picture's place:

| The cell says | Because |
| --- | --- |
| `no read of the number` | no read of his number supports the shift, which is a guess, or the candidate |
| `read outside the picture` | it has reads, and none of them at a moment the archive's picture has a place for |
| `its look was cut away` | a person took the time of its read out of the shift |
| `added by hand` | a person added the shift, and the list found nothing there |
| `imported: no look` | the list is an import's, which holds no reads |

A shift no read supports is looked at in a review file ("Correct a list"),
which shows its whole length.

### Which pictures are read

A read names a picture of the archive the run was scanned from, and its box
is in that archive's pixels. So `stills` reads the list's own archive, the
file `source.archive` names, and no other archive of the run will do: the
command has no `--archive` and no `--route`. The file has to be the one the
list knew, by its size, by its number of pictures and by their size;
otherwise the command says which differs and that it is another file. Each
read's picture is one key picture, decoded alone, as the scan decoded it.

A player with no picture at all gets no grid: the command says how many
shifts and candidates he has and why none has a picture, and ends with
status 65. That is every player of an imported list, a goalie, and a player
the reader never read.

### The grid's shape

The baseline's `shifts.stills` holds the shape, and no value has a fallback
in the program:

| Key | Shipped | What it is |
| --- | --- | --- |
| `columns` | 6 | the cells a row holds at most; a grid of fewer cells is as wide as its cells |
| `cell_width`, `cell_height` | 240, 320 | a cell's picture, in pixels. In a 4K copy a skater's box is about 100 by 210 pixels, which such a cell shows with its margin at about the archive's own scale |
| `caption_height` | 24 | the strip under a cell's picture, and the strip at the grid's top that says whose grid it is and of which list |
| `gap` | 6 | the pixels between two cells and around the grid |
| `margin` | 0.25 | how much more than the read's box a crop shows on each side, as a share of the box's larger side |
| `around_seconds` | 5 | how far before and after a shift its key pictures are offered to whoever steps through them ("For developers") |

With these a grid is 1,482 pixels wide and each row of cells 350 high: the
grid of a player with 18 shifts and 19 candidates is 1,482 by 2,486. A crop
is not stretched: the region around the box is widened or heightened to the
cell's shape. At the picture's edge the region is moved inside the picture,
so the box is then off the cell's middle.

### Where a grid is written

```
GAME/shifts/
  game-a-shifts-home-17-program_4k-3-stills-v1.png
  game-a-shifts-home-17-program_4k-3-stills-v2.png
```

The name is the name of the player's video with `stills` where a review
file has `review`, and `.png` ("Where a video is written and what it is
called"): no video has that name, and a grid's versions are its own. A
grid is never replaced: making one again writes the next version, and an
earlier one stays until its owner removes it.

It is written as a video is. The command looks whether an operation owns the
game, takes the game's shift lock, looks again, writes the grid whole under
`_hockeymon/shifts/work/`, as `stills.png`, synchronizes it and gives it its
name only then: its version is one more than the highest that any entry of
`GAME/shifts` has under that name. The staged file is then removed. A
`stills` that is stopped or killed before the name leaves no grid. One that
is stopped leaves nothing staged either. One that is killed leaves
`work/stills.png`, the picture or a part of it, until the next command that
saves a list, the corrections or the roster, writes a player's video or
writes a grid without `--out`: each of those empties that directory first.
`GAME/shifts` has to be a directory of the game itself. The game's inventory
does not list the grid, as it lists no video ("What leaves the videos alone");
it is refreshed once, because the command took the lock and staged under the
game's private state.

`--out FILE.png` writes the grid to a file of the person's choosing instead,
inside the game or outside it, without the lock, and never over a file that
is there. For a file inside the game the command first looks whether an
operation owns the game, as for its own name; for a file elsewhere it does
not. Refused by name, before a picture is read:

- a name that does not end in `.png`;
- a file under `GAME/_hockeymon`, which holds what the game keeps, by
  whatever path it is named: through `..`, through a link into it, and, where
  `_hockeymon` is itself a link, in the directory that link leads to;
- a name that is a video's beside it but for its ending (`.mp4`, `.mkv`,
  `.m4v`, `.mov`, `.avi`): a cleaning step of the Python stitcher removes
  the picture that is named as a video, with that video's extracted frames.

### What it costs

Measured on one desktop, on one game's 4K copy (HEVC, 13.5 GB) and a
detected list of 344 shifts and 405 candidates, each grid made once:

| Player | Cells | With a picture | Grid | From a local disk | From a network share | Peak memory |
| --- | --- | --- | --- | --- | --- | --- |
| a two-digit number the reader read well | 18 shifts, 19 candidates | 24: every shift, 6 candidates | 1482x2486, 2.4 MB | 1.3 s | 1.9 s | 201 MB |
| the number the reader was weakest on | 16 shifts, 18 candidates | 11: 10 shifts, 1 candidate | 1482x2136, 1.3 MB | 0.7 s | 1.1 s | 205 MB |
| a one-digit number | 14 shifts, 13 candidates | 18: 12 shifts, 6 candidates | 1482x1786, 2.0 MB | 1.0 s | 1.6 s | 206 MB |
| one shift, given to a player without a number | 1 shift | 1, a place | 252x386, 0.1 MB | 0.1 s | | 133 MB |

A grid reads the archive's index and one key picture a cell, and nothing
else of the file: afterwards the host held 10 to 13 MB of the 13.5 GB in
memory. That is about 0.05 s a picture from a local disk, the drawing and
the PNG counted. The share's times are with nothing of the file in
the host's memory beforehand; what the file server held of it was not
measured. The memory is one 4K picture decoded at a time, whatever the
number of cells.

### Stopping it and what it returns

`stills` stops as the other commands do, on SIGINT, SIGTERM and, with
`--follow-stdin`, on a line `q` or `quit` and at the end of its input. A stop
is looked for before each picture and before the grid gets its name: a
stopped `stills` says `stopped; no grid was written` and leaves none.

| Exit status | Meaning, for `stills` |
| --- | --- |
| 0 | the grid is written, and the command said where |
| 1 | it failed: a file could not be read or written; a step failed after the grid had its name, and the line says that the file is left as it is; the grid is written and the inventory could not be refreshed; or the grid is written and what the command prints of it could not be |
| 64 | the command line is not one the tool takes |
| 65 | refused by name: a player none of whose shifts and candidates has a picture; an archive that is another file than the list knew; a read whose picture the archive does not have; corrections that were made on another clock than the list's; an `--out` that exists, is no `.png`, lies under `_hockeymon` or is named as a video beside it; a `GAME/shifts` that is a link or no directory; a game directory whose name gives a file no name |
| 69 | not there: the game directory, a list, a player the list does not hold, the list's archive, the directory of `--out`; the program `hstream-shifts-scan` beside the tool; and on a build that decodes no picture in software, the decoder |
| 75 | try again later: an operation owns the game, its admission stayed busy, or `--no-wait` met another shift command's lock |
| 78 | a key of the baseline's `shifts.stills` or `shifts.correct` is missing or malformed, said by its name, or `workflow.poll_interval_ms` is |
| 130 | it was stopped: no grid was written, unless the stop came while the command said where the grid is |

### What it cannot do

- **A shift nobody read.** In the game measured above 15 of the 344 shifts
  and 289 of the 405 candidates have no read of the number, and so no
  picture: the grid of the player the reader was weakest on has 11 pictures
  in 34 cells. The review file shows a shift without a read.
- **One picture a shift**: the read the reader was surest of, which is not
  always the clearest picture of the player, and it is the box that says
  who is meant: a teammate can stand nearer the cell's middle than the
  player himself.
- **The Jetson.** Its libavcodec decodes on hardware alone, and a grid is
  made on a desktop: `stills` ends there with status 69, the status `scan`
  ends with there, before it reads anything of the game; its command line
  and the baseline are read first, and a fault of either is said instead. A
  game's home is shared, so the grid of a game a Jetson recorded is made on
  a desktop that sees it.
- **A run whose 4K copy is H.264.** Such a copy's table lists too few of its
  key pictures for a scan, which refuses an archive that gives it fewer looks
  a second than it needs (`docs/shift-detection.md`, "What it refuses, and
  what it warns of"), so no list has reads in one today.
- **An imported list**, which has no reads.
- **Another archive.** The grid is of the archive that was scanned; the
  master's sharper picture is not used.
- **No names.** The grid says a side and a number, as every file here.

## Building it

The tool needs neither a GPU nor Qt. It builds for both GPU backends and on
the Jetson, where `scan` and `stills` do not run and `detect` ends as its
scan does: reading a picture needs a software decoder, which the Jetson's
libavcodec lacks, and each says so.

```
make hstream-shifts
bazel-bin/src/apps/hstream-shifts/hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt
```

The tool is two programs. `hstream-shifts` takes every command, and links
neither a decoder nor a model's runtime. The scan itself is
`hstream-shifts-scan`, which needs both; `hstream-shifts scan` starts it from
beside the tool's own file and ends with its status, and `detect` starts it
the same way for its scan
(`docs/shift-detection.md`, "A program of its own"). `stills` reads pictures
too and is that program's second command, started the same way.
`make hstream-shifts` builds the two into one directory, and whoever copies
the tool elsewhere copies both: without the second, `scan`, `detect` and
`stills` end with status 69 and name the file that is missing, and the other
commands work.

On an AMD host, for which no package is made,
`make perf-rocm` builds both with the rest. `import`, `video`, `correct`, `scan`,
`solve`, `detect`, `sheet`, `stills`, a `roster` that changes something or
suggests, and `list`, but for its chapters, read the
bundled `configs/baseline.yaml`, which a build in a checkout finds by itself.
`scan` also needs the number reader's model, a file of 96 MB that the first
scan fetches into `~/.hstream/models` (`docs/shift-detection.md`, "How the
model arrives").

### Installed from a package

The NVIDIA desktop package, for Ubuntu 24.04 and for Ubuntu 26.04, and the
Jetson's package hold the tool: both programs in `/opt/hstream/bin`, and the
command `hstream-shifts` in `/usr/bin`, a link to the tool there.
`hstream-shifts-scan` has no name in `/usr/bin`. The tool asks the system
where its own file is, which is `/opt/hstream/bin` whichever name started it,
and takes the program from that directory; the command for a scan is
`hstream-shifts scan`.

An installed tool does what a built one does:

- It reads the package's `/opt/hstream/configs/baseline.yaml`, which it
  finds by itself.
- The scan's program loads the package's own ONNX Runtime, from
  `/opt/hstream/lib`, and the system's libavcodec, libavutil and libswscale,
  which the package depends on, and for `stills` the system's OpenCV, which
  the package's other programs use. On the Jetson the decoder is the board's,
  so `scan`, `detect` and `stills` end there as they do from a build.
- The number reader's model is not in the package. A user's first scan
  fetches it into that user's `~/.hstream/models`, as a scan from a build
  does.

`scripts/make_deb.sh` stages the two programs and makes no package in which
they do not stand in one directory behind the one link.

## For developers

`src/libs/media/Mp4Splice.{h,cpp}` is the library: `ReadMp4Index` reads the
movie box, `PlanMp4Splice` decides what each range holds and where it lands
before a byte is written, `SpliceMp4` writes the file in one pass. It links no
media library. `src/libs/media/Writeback.h` hands the file that is written to
the file system a stride at a time, from the splice's `written` callback:
`cut` and the export of a player's video both write through it. What the two
commands say meanwhile is `ShiftProgress` (below), which the tool's
`src/apps/hstream-shifts/Progress.h` binds to its standard output.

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

`src/libs/shifts/` holds the documents, without Qt and without a GPU:

- `ShiftJson` is a small layer over JSON-GLib: it answers with a status, takes
  a number written as an integer or as a real, keeps a tree that can be
  edited, and writes indented. A text has to be JSON by
  `common/JsonSyntax.h` before the library reads it, because JSON-GLib takes
  texts that are not JSON and its versions differ in which.
- `ShiftTime` reads a time to the millisecond and takes a number of seconds
  only where it is a whole number of milliseconds.
- `ShiftList` is the list: its structures, its rules (`ValidateShiftList`),
  its reader and its writer.
- `ShiftStorage` is the directory: the names, a game's lists as a set
  (`Lists`), which of them a command reads (`ChooseList`, and `ChooseAmong`
  for lists that were listed already), the lock, the save through `work/`,
  the look for an owner, where a run and an archive begin, and what ties a
  list to a run and to an archive.
- `ShiftImport` turns the three formats into a list.
- `ShiftCsv` reads comma-separated values as a spreadsheet program saves
  them: a byte order mark, either line end, cells in quotes with commas,
  doubled quotes and line ends in them, each record with the line it begins
  on. The sheet and the league's rows are read through it.
- `ShiftRows` reads the league's shift rows into the table `ShiftImport`
  takes, each shift on the line its row has in the file, so that what the
  import refuses it refuses by the file's own line (`ImportShiftRows`). The
  format is another repository's: `shift_rows_test` holds the file as
  `_write_shift_rows_csv` of HockeyMONWeb's `scripts/parse_stats_inputs.py`
  wrote one, byte for byte.
- `ShiftSheet` is the sheet: `PrintSheet` writes one from what
  `EffectiveShifts` gives, `ParseSheet` reads one as a spreadsheet saved it,
  and `PlanSheet` turns what differs, by value, into statements, which it
  then applies through `EffectiveShifts` itself and puts right until each
  player has the time his rows give him. It reads no file and no clock.
- `ShiftSettings` resolves the baseline's `shifts.video`, `shifts.correct`,
  `shifts.review` and `shifts.stills` blocks, each key refused by its name
  where it is missing or malformed.
- `ShiftCorrections` is the corrections document: its reader, its rules, the
  rule of a competing save, the comparison of two clocks, and the edits a
  correcting command makes to the document's tree (`AppendAction`,
  `UndoAction`, `RedoAction`). It reads no game; `ShiftStorage` saves it under
  the lock.
- `ShiftRoster` is the roster document: its reader, its rules, the hash a list
  records, a side as a person types it, and the edits of its tree.
  `ShiftStorage` saves it as it saves the corrections.
- `ShiftCorrect` turns one command into statements (`PlanCorrection`): a
  number through a video's sidecar or through the list, a time through the
  sidecar's ranges or the list's archive.
- `ShiftReview` says which shifts are for review and which candidates are
  open, orders both, sums up a player and checks a list (`CheckList`), what
  the list was made from among it: an archive that was paired with the run on
  a person's word, and a roster whose numbers changed since. It is pure.
- `EffectiveShifts` applies the statements to a list, and is a pure function.
  `list`, `video`, `correct` and `sheet` read a list's shifts through it.
- `ShiftClips` plans a player's clips (`PlanClips`), also pure, and hashes a
  plan.
- `ShiftVideos` names a video, opens what a command reads once (the list with
  its corrections applied, the archive and its start), fits a plan to the
  pictures a cut can begin on, and stages, cuts and publishes the video with
  its sidecar. It also lists a game's videos by their sidecars and says
  whether a cut made now would write one again as it is (`IsCurrentCut`).
- `ShiftStills` makes the pictures of a player's shifts, for the command, for
  a window and for a job, in four steps a caller takes one at a time.
  `PlanStills` says which look each cell shows, or why it shows none, from
  the list, the corrections and what `EffectiveShifts` gave; it is pure and
  reads no file. `ReadStillCrops` reads each look's key picture and cuts the
  cell's region out of it, a picture shared by two cells once and one
  picture in memory at a time, asking before each whether it is to stop:
  about 0.05 s a picture of a 4K copy on a desktop. `KeyPicturesAround` lists the
  archive's key pictures from `around_seconds` before a shift to as long
  after it, from the index alone, and `ReadKeyPicture` reads one of them
  whole, scaled to a longest side, with the look's box where it is the look's
  own picture: what a person steps through when one still is not enough.
  `DrawStillGrid` and `EncodeStillPng` make the grid. The pictures come
  through `StillPictures`, which `OpenStillPictures` gives over the
  key-frame reader and a test over pictures it draws. `CheckStillArchive`
  holds an archive to the list's own, and `CheckStillDecoder` says, before
  anything is opened, whether this build decodes at all. The library is a
  target of its own, `//src/libs/shifts:stills`: it links the key-frame
  reader and three libraries of OpenCV, and nothing links it but what makes
  pictures.

What the commands share with a second program is four more sources, each a
public target of `src/libs/shifts/BUILD.bazel` that builds for both GPU
backends and on the Jetson. The tool prints what they return: a program that
shows a person a game's shifts calls the same functions, and says the same of
the same game.

- `ShiftShown` (target `shown`) is a list as a person is shown it. The
  `shifts.video`, `shifts.correct` and `shifts.review` blocks and the
  patience in one read of the baseline
  (`ReadShiftSettings`); a list with the game's corrections applied and the
  two clocks held to each other, with the hash of the list's bytes
  (`OpenShownList`); whether a video is the one a cut would write now, each
  archive opened once (`VideoStates`, whose four answers are no video,
  `current`, `out of date` and `not checked`), and which video a player's
  line speaks of (`NewestVideo`); who a team is (`OwnTeam`: the roster's
  dressed skaters of the own side; `TeamOf`: every player of a side with a
  shift, but its goalies); the time nobody was named for, two empty places at
  one time counted once, and its share of the play (`UnnamedTimes`,
  `UnnamedPercentOfPlay`); where shown times are counted from (`TimesOf`);
  the period a shift is shown with, which is the first period its span
  overlaps (`FirstPeriodOverlapped`) and another rule than a clip's title
  has, the period its play begins in (`Clip::period`); a player's line and
  the checks' sentences (`PlayerWords`, `CheckSentences`); and what more than
  one command asks: the time it is, a game's id, how long a busy admission is
  asked again (`NowUtc`, `GameIdOf`, `AdmissionPatience`).
- `ShiftSteps` (target `steps`) is a change of a game's documents as one
  step: `RunCorrectionStep` for one of a person's words, for an undo, a redo
  and a sheet's statements, and `RunRosterStep` for an edit of the roster.
  A step is the look for an owner, the shift lock, the documents read under
  it, the change, the one save and the inventory's refresh. `correct` and
  `roster` are each one step on what the game holds when the step has the
  lock. A caller that drew a table first hands the step what the table was
  drawn from (a `ShownList`, a `LoadedRoster`), and the step is refused, with
  nothing written, where the list or the document is no longer that: the
  document in the words of a competing save. The step edits what it read
  itself, so what it was handed stays as it was.
- `ShiftProgress` (target `progress`) is the progress lines:
  `FormatProgressLine` writes the grammar, `ParseProgressLine` reads one line
  back and takes no other text for one, and `ProgressWriter` is the line a
  second of a long copy, with its second thread, for a stream or for a
  callback. `cut`, `video`, `scan`, `solve` and `stills` say their lines
  through the one function.
- `ShiftGameEvidence` (target `game_evidence`) is a run's evidence as a solve
  finds it: which file of the shift directory (`FindGameEvidence`), and the
  file read whole with the hash of what was read (`ReadEvidenceWhole`).

None of the four may link the decoder or ONNX Runtime: a desktop on the
Jetson has no software decoder, and a program that loads either starts
slower. `//src/libs/shifts:window_link_test` asks the system's loader what it
mapped for a program that links the four and fails on a decoder's library or
on `libonnxruntime`; `window_link_control_test` is the same program with the
number reader and the key-frame reader linked too and a function of each
named, and fails where neither library shows, so the names the first looks
for are the build's. It is a check of what a program loads. Bazel links a
test so that every shared library a target names is among what the program
needs, and a dependency one of the four gains in the build file fails the
test before any code uses it. The desktop package builds let the linker
leave out a library that nothing uses (`build:deb_ubuntu24` in `.bazelrc`);
linked with their flags, such a dependency loads nothing, in the test and in
a window alike, and the test fails only where code uses one. None reads
an `HSTREAM_` variable, prints, or has a value of its own: a game's path, the
settings and a stop come in as parameters, and the one read of the
environment is the baseline's load. A function that refuses answers a status
whose message is the sentence the tool prints behind its command's name; a
stop is Cancelled, with where it landed as its message, and a command says
its own sentence for one.
`FindGameScanSources`, which says which database and archives a scan of a
game reads, stays in `ShiftScan` with the scan: its one caller is the scan's
program.

`src/libs/recording/PublishedArchives.{h,cpp}` reads a game's published
archives without Qt: the grammar of an archive's name, the sidecar, the list
of a game's archives and the telemetry database an archive's name pairs it
with. The desktop's `ArchiveCatalog` and the Highlights tracking read through
it. So the tool takes a name for an archive of the game by the grammar the
catalog takes it by, and looks for that archive's database under the names
Highlights looks under, in the same order. A name that is no archive of the
game is read in two ways, on purpose: the pairing reads the number at the end
of any name, and Highlights puts its answer into a field the operator can
change, while the tool asks no run's database for such a name. "Which clock
the times are on" has that rule.

The scan, the evidence file, the play detector and the solver are
`src/libs/shifts/` too, each with its tests; `docs/shift-detection.md` has
them. `ShiftSolver` is where the solver's answer becomes a list.

`src/apps/hstream-shifts/` is the tool, one source a command: a command's
words and what it refuses of them, its usage, its exit status, what it says
on the two outputs and through the checked writer, and for `scan` the work
file, the one scan of a run at a time and the start of the scan's program.
`Shown.h` keeps the names `list` and `correct` call the library by and says
what the settings' read refuses; `Progress.h` is the progress writer on the
standard output. `Solve.cpp` has
`solve`, `detect` and what `roster --suggest` prints.
`//src/apps/hstream-shifts:shifts_solve_tool_test` (`ShiftsSolveToolTest.py`,
which takes its games and helpers from `ShiftsToolTest.py`) runs those three:
on evidence it writes from the solver's made-up games, so on every host,
what `solve` takes and refuses with each exit status, the list it writes by
files and into a game, each thing a side's line can say, the memory a solve
says it held against the kernel's count, a list that cannot be written, an
evidence that changes while a solve reads it, a solve that waits for the
shift lock and one that is stopped, a side nobody typed, what
`roster --suggest` prints and refuses, and then
`list`, `correct` and `video` on the detected list. It holds `detect` to its
two processes on every host, with a copy of the tool in a directory of its
own: without the scan's program, where `detect` ends with 69 by the
program's name and `solve` and `roster --suggest` give what they give beside
it; and beside a script that stands in for the program, which shows what the
scan is handed, that the solve follows a scan that ended well and no other,
that the scan is the tool's child in the tool's process group, and what a
stop does: sent to the tool alone, finding the scan through, as the end of
the standard input or a line `q` under `--follow-stdin`, and a tool that is
killed. And it runs `detect` on the
scan's made-up run, where the host can scan it: without a roster, with one,
with the run and the game's id it hands to its scan, with what it can
meet once the scan is done, and stopped while the real program scans; on a
build that decodes no picture it holds `detect` to the scan's refusal.
`Stills.cpp` has `stills`, in the scan's program: the command's words and
statuses over three of the library's four steps (it steps through no key
pictures), and the grid's way into the game.
`//src/apps/hstream-shifts:shifts_stills_tool_test` (`ShiftsStillsToolTest.py`,
with its games and helpers from `ShiftsToolTest.py`) runs the built tool for
it: on an archive the host's ffmpeg encodes from pictures the test draws and
a list written by hand, it reads each grid back pixel by pixel (the cells'
places, the boxes' colours, the drawn player inside his box), and holds the
default name and its versions, `--out` and what it refuses, a shift that was
given through the real `correct --give`, the lock, an owner, a stop before
the grid has its name, each exit status, that the tool's `scan` takes no
`--stills`, and, with a library preloaded that answers for a libavcodec
without a decoder, the refusal of a build that decodes nothing: whatever
the game is, and behind a baseline that lacks a key. On a host whose ffmpeg
encodes no H.264 or whose build decodes none it runs its case of the command
lines and says `SKIPPED`: every other case is left out there, the ones that
read no picture among them. The library's `shift_stills_test` needs no encoder: its
pictures are drawn by formula behind `StillPictures` and its archive is
written by hand, so every case runs on every host: which look a cell shows
for each kind of shift and of correction, a place, each reason for no
picture, the region at each edge of a picture, a stop between two pictures,
the grid's size for one cell, a full row and a full row and one, a drawn
grid's pixels at the ground, in each cell, on a read's and a place's box
and on the frames, what each caption says, the PNG read back, an archive
that is not the list's in each way, and the grid's names. `shift_stills_no_decoder_test` is the same
cases in a program whose libavcodec lists no decoder, for the two refusals a
build without a software decoder gives. `shift_still_settings_test` holds
the `shifts.stills` keys. `Sheet.cpp` has `sheet` and what
`correct --sheet` asks of a sheet: the file read, and its statements as the
one correction `Correct.cpp` then shows, or saves as it saves a verb's.
`//src/apps/hstream-shifts:shifts_sheet_tool_test` (`ShiftsSheetToolTest.py`,
with its games and helpers from `ShiftsToolTest.py` as well) runs the built
tool where a sheet and the league's rows are concerned: the file `sheet`
writes, byte for byte, its names and where `--out` may point, with each exit
status; `correct --sheet` on a sheet as it was written and as a spreadsheet
saves it, on a changed one with `--apply` and without, the one `--undo` after
it, and what it refuses; `import --format rows` on the writer's file, with a
roster and without, and that no name and no key of the file is in anything
the game then holds or the command says; and `roster --known-as`.
`//src/apps/hstream-shifts:shifts_shared_tool_test`
(`ShiftsSharedToolTest.py`) runs the built tool where a command asks the
library for what it shares and no other test starts it: `video --own` past
its words, with the three things it refuses of a roster and the team it cuts,
and `roster` on a game whose admission is busy. Two tests of
one source (`ShiftsToolTest.py`) run the rest of the built tool:
`//src/apps/hstream-shifts:shifts_tool_test` has the cases of `cut` on
hand-written MP4s and of `import`, `list` and `video` on games it makes in a
temporary directory, with telemetry databases written from the recording
schema and archives written by hand;
`//src/apps/hstream-shifts:shifts_correct_tool_test` has the cases of
`roster`, of `correct`, of what `list` shows of a corrected list and for
review, and of the review file. They need no ffmpeg, but for the cases of
`scan`, which `shifts_tool_test` has as well: the scans that read pictures
have the host's ffmpeg encode them, and say `SKIPPED` where it cannot
(`docs/shift-detection.md`, "Tests"). A local
disk answers at once where a share makes a cut wait, so the test preloads
`slow_file_shim.so` (`SlowFileShim.c`) into the tool for those cases: it makes
`fsync`, `close` and `sync_file_range` wait on a cut's output and on a video's
staged file, which it finds below the game's `work/`; fails a synchronization
of such a file where a case asks for one that fails; records the
`sync_file_range` calls such a file is handed over with; and fails one of
them where a case asks for a write the file system did not take. The sheet
has three tests of its library. `shift_sheet_test` has what is written, what
is read of each spelling, each kind of change and what is refused, and then a
table of 150 made-up lists and edits (`testdata/shift_sheet_cases.inc`): a
script with its own statement of the rules, `testdata/shift_sheet_cases.py`,
says which time each player has to have once a sheet's statements are
applied, and `shift_sheet_cases_test` holds the table to the script.
`shift_sheet_saved_test` reads the files a spreadsheet program saved
(`testdata/sheets/`). The libraries have `shift_csv_test`, `shift_rows_test`,
`shift_documents_test`, `shift_storage_test`, `shift_import_test`,
`shift_settings_test`, `shift_corrections_test`, `shift_roster_test`,
`effective_shifts_test`, `shift_review_test`, `shift_clips_test`,
`shift_videos_test`, `shift_correct_test` and `published_archives_test`.
What the commands share has a test a source. `shift_shown_test` holds the
settings' read, a game's lists as a set, a shown list with corrections and
without and on clocks that differ, the four answers of a video, the two
meanings of a team, the unnamed time, the two checks of what a list was made
from, the period rule beside a clip's, and each sentence on a table of cases.
`shift_steps_test` holds the two steps: done; nothing to do; asked to write
nothing; refused because the list changed, because the corrections or the
roster changed, and as a competing save is; the lock held with waiting and
without; a stop while waiting and before the save; an owner of the game; and
a document another command saves between a step's look and its lock; and a
save whose file or directory cannot be flushed, for which the test stands in
for the system's `fsync`. `shift_progress_test` reads 32,032 lines of the
writer back as what was written (thirteen stage words, with a player and
without, counts and seconds at their bounds), takes no text of a table of
others for a line, and holds the writer's two threads to their rule: which
says what and when, one line a second, no signal for the writer's own
thread, and an output that is full passed over. `shift_game_evidence_test` finds a
run's evidence among the files of a game and changes a file between the two
looks a whole read takes, one thing the looks compare at a time, by standing
in for the system's `stat`.

Three tests of other owners hold what a video's name must not be.
`publication_test` publishes a run into a game that holds videos and shift
documents and gets the number after the game's last run.
`find_obsolete_mp4s_test` sweeps such a game and finds the older run's exports
and nothing else. And the rule that cleans a game's name into a file's name is
written twice, in the Highlights dialog with Qt and in `ShiftVideos` without:
`//src/apps/hstream-ui:safe_file_component_test` compiles the dialog's own
function, which the build takes out of `HighlightsDialog.cpp`, and holds both
to the table `shift_videos_test` reads
(`src/libs/shifts/testdata/file_component_cases.inc`).
