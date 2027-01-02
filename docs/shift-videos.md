# Shift videos

A shift video shows one player's shifts of a game, one after the other. This
document describes what exists of that so far, as four commands of one tool:

- `hstream-shifts cut` copies time ranges out of a published archive into one
  new MP4.
- `hstream-shifts import` makes a game's shift list from a table of shifts,
  from one player's list of times or from the document a detector writes.
- `hstream-shifts list` prints what one of a game's lists holds.
- `hstream-shifts video` cuts a video for each player from a list.

Finding the shifts in a run and correcting them are later commands of the
same tool and are not built yet.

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
  .lock, work/                 the commands' own
```

Detection is not built yet, so the lists a game has today are imports. `list`
already reads a detected list, and the names are fixed: a detection's list is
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
replaces it. What a person corrects is kept apart, in the game's corrections,
and applied whenever a list is read for a video.

### Import a list

```
hstream-shifts import GAME --name NAME FILE --format table|times|list [--player SIDE:NUMBER]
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

#### The three formats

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
clips, because that is what such lists have been.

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

A game's id and an archive's name are bytes of a directory and of a command
line, and either is refused where it is not UTF-8: `game_id must be UTF-8`,
`source.archive.name must be UTF-8`, by the names of the list's members they
would be. No command reads a list that holds a text in another encoding.

Not checked: whether a number is on a roster, since a game has no roster
document yet; and whether two intervals of one player overlap. They are kept
as they are, and `list` counts the time they share once.

### Look at a list

```
hstream-shifts list GAME [--shifts NAME | --run N] [--json]
```

```
$ hstream-shifts list ~/Videos/game-a --shifts imported-detected
imported-detected: game game-a, imported from a detector's list, made 2026-12-29T15:00:35Z
an interval is a stay on the ice
the archive game-a-program_4k_output-with-audio-3.mp4 begins at 00:02:51.000 of the game (sidecar)
home
  17  1 shift, on ice 00:00:45.000, in play 00:00:45.000, 1 candidate
  30  goalie, no shifts
away
  9   1 shift, on ice 00:00:52.500, in play 00:00:52.500, 1 without a read
unnamed, home: 1 stretch over 00:00:12.000
periods estimated from the play (imported): 1 from 00:11:51.250 to 00:14:31.000
home, found and not on the roster: 71
home, on the roster and replaced: 77
home, on the roster and never read: 22
```

`on ice` is the length of a player's intervals with whatever two of them share
counted once. `in play` is how much of that lies in the list's stretches of
play, and is printed for a list that carries them; the two are different
lengths, because a stay holds the stoppages inside it. For a list of clips the
first length is called `clips`. `without a read` counts the shifts no read of
the number supports. A period is an estimate from the play and never a game
clock, which the line that prints periods says. After the players come the
time nobody was named for, a side's report, the numbers read often that no
roster holds, and the list's warnings, each where the list has any.

Which list is read:

- `--shifts NAME` reads the list of that name (`imported-scoresheet`,
  `shifts-3`);
- `--run N` reads the detection of the run with that number;
- with neither, the detection of the highest run number, and an import only
  where it is the game's only list. A game with more than one list to choose
  from is answered with their names.

`--json` prints the players, the unnamed time and the warnings as one JSON
object, schema `hstream-shifts-summary-v1`: the list's name, `game_id`,
`created_utc`, `source`, `bounds`, and for each player `side`, `number`,
`role` where the list has one, `shifts`, `on_ice_ms` (or `clips_ms`),
`in_play_ms` where the list carries play, `inferred` and `candidates`; then
`unnamed` (a `side` where the row has one, `stretches`, `length_ms`) and
`warnings`. That is less than the text has: what an import was made from or
which run a detection is of, where the archive or the run begins, the periods,
a side's report and the numbers on no roster are not in it.

`list` writes nothing into the game and takes no lock: a list is replaced
whole, so a reader finds the list from before a save or the one after it.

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
| `players[].candidates[]` | `start_ms`, `end_ms`, `decoder`, `confidence`, `reads`, `posterior`; at most 256 a player |
| `unnamed` | time on the ice nobody was named for: a `side`, or a `number` both sides wear, with `start_ms`, `end_ms`, `reads` and `slots` |
| `off_roster` | numbers read often that no roster holds: `number`, `side`, `reads` |
| `warnings` | at most 64 lines a program wrote, 256 characters each |

Players stand home before away and by number within a side, and a player's
shifts by their start. A shift runs from `start_ms` up to and not including
`end_ms`.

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

Before it writes, `import` looks whether an operation owns the game: a Play, a
calibration, an export. If one does, nothing is written and the import ends
with status 75 and the owner's record. An owner's record outlives a run that
died; the desktop's **Review ownership** releases such a game. The look takes
no claim of its own.

Two commands that change one game's shift documents take turns through
`_hockeymon/shifts/.lock`. The second waits and says once a second that it
does; with `--no-wait` it ends with status 75 instead. Every command takes
`--no-wait`; `cut` and `list` change no game and never wait for that lock, so
for them it changes nothing.

`import` reads one setting, `workflow.poll_interval_ms` of the baseline: for
that long it asks again while the game's admission is busy, which a save of
the game's settings makes it for a moment.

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
| 1 | it failed: a file could not be read or written, `list` could not write its output, or a list in the game is not JSON |
| 64 | the command line is not one the tool takes |
| 65 | refused by name: a line or a member of the imported file, a game id or an archive name that is not UTF-8, an archive start that is neither recorded nor given, a given start that is not the recorded one, a list of another schema, more than one list to choose from |
| 69 | the game directory, the file to import or the list asked for is not there |
| 75 | try again later: an operation owns the game, its admission stayed busy, or `--no-wait` met another shift command |
| 78 | the baseline's `workflow.poll_interval_ms` is missing or is not a whole number of milliseconds from 1 to 60000 |
| 130 | it was stopped |

`cut` writes into no game and reads no baseline: it never returns 78, and its
one 75 is its own, a source that changed after its index was read. `video` has
its own table below.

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

- Find shifts. A list comes from a table, from a player's times or from a
  detector's document that something else made.
- Change a list. A correction is a later command; until then a list is
  changed by importing it again.
- Check a number against a roster.
- Tell which of two teams of a detector's document is at home.

## A player's video

```
hstream-shifts video GAME (--player SIDE:NUMBER ... | --team SIDE) [--shifts NAME | --run N]
    [--route KIND | --archive FILE] [--include-uncertain | --only-uncertain] [--no-trim] [--dry-run]
    [--game-id ID] [--no-wait] [--follow-stdin]
```

`video` cuts one MP4 a player: the clips of his shifts in a list of the game,
one after the other, copied out of one archive of the game as `cut` copies
ranges. `--player home:17` names a player and can be given once for each
player wanted. `--team home` is every player of that side who has a shift,
but its goalies. A call without either is refused.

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

A dry run refuses five things the cut refuses before it stages a video, in
the cut's words and with its status, and prints no plan for such a video: a
sidecar that would not keep a sidecar's rules, as an archive whose name is
not UTF-8 gives one; a `GAME/shifts` that is a symbolic link or no directory
of the game, or that lies on another filesystem than the game's private
state; a name that has no version left; a video larger than the free space.

That is not all a cut can end on before it stages a video, so a plan that is
printed is no promise that the cut goes through. A dry run does not ask who
owns the game and takes no lock, since both are about writing: a dry run of a
game that an operation owns prints its plan. Nor does it look at what comes
with the lock, a `_hockeymon/shifts/work` that is a link or a file; at a list
or corrections that change before the cut; or at whether `GAME/shifts` can be
made where it is not there. In a game directory that may not be written, a
dry run prints its plan and the cut ends with `cannot make GAME/shifts:
Permission denied`. A link in the place of `work`, or of the shift directory
above it, is not followed: the cut would not stage where it leads. The dry run
asks the directory above the link for its filesystem and says nothing of the
link, which the cut refuses with the lock.

What a dry run prints is its result, as what `list` prints is. It ends with
status 0 only when all of it is written; where a write fails, on a full disk
or because whoever read the output is gone, it says what the system said and
ends with status 1. A cut prints the same lines for whoever reads them and
goes on where nobody does: its result is the video. The synopsis that
`--help` prints, of the tool or of one command, is a result in the same
sense: it ends with status 1 where it cannot be written.

### Which shifts a video holds

`video` never reads a list as it stands: the game's corrections are applied
to it first ("A game's corrections", below, which has the states a shift can
be in and what `on` statements speak for). Of the shifts that leaves, a
player's video takes:

- a shift a person added, one he confirmed, and an edited one of which `on`
  statements speak for some part: the states `added` and `confirmed`, and
  `edited` with such a part. A shift is edited by a cut as well as by an
  `on`;
- of the others, those a read of the number supports
  (`shifts.video.include_inferred: false` leaves the rest out) and that are at
  least as sure as `shifts.video.minimum_confidence`, 0.5. An `on` that lies
  inside one shift that no statement changed, and touches no other, leaves
  that shift as the list has it: it puts the shift into the video only by
  confirming it, once `on` statements speak for half of it.

A shift a person dropped is in no video. `--include-uncertain` takes the
shifts the second rule leaves out as well. `--only-uncertain` cuts exactly
those and nothing else, into a file of its own with `review` in its name: a
short file to look at before saying of each shift whether it is his. The line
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
  one range with it, so nothing is shown twice, unless the player's off-time
  lies between the two: the next rule then moves the later range or leaves it
  out, and the two are not joined.
- Where the IDR picture a range's cut would begin on lies before the end of
  the player's off-time before the range, in that off-time or before it, the
  range begins on the first IDR picture at or after the end of that off-time
  instead. That picture has to lie inside the range and among the 32 key
  pictures that follow the range's start. A range that holds no such picture
  cannot be cut without showing what a person removed, and is left out. So is
  a range that lies before an archive's first IDR picture, in a file that
  begins with another kind of key picture.
- A master of the older pipeline is cut in whole groups of pictures, which
  ends a range late. Where the group a range ends in would run on into
  off-time, the range ends where that group begins instead, and a range that
  begins in that group is left out.

A shift is in the video with what these rules leave of it. A stay that a long
stoppage or off-time cut in pieces can lose one piece and keep another: its
clip, and its chapter, then begin with the first piece that is left. A shift
of which nothing is left is left out and counted (`with no picture in the
archive that a cut can begin on`), and a range that is left with nothing of a
shift is not cut.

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
the same number of pictures, each where the list recorded it, or the video is
refused. An import records the size and no number of pictures. Any other
archive is cut only where its start is recorded, in a receipt, a database of
its run or its sidecar, as an import reads it; `video` then says that the
archive is taken to be on the list's clock. So is an archive of the list's
own run where the list states no origin of its clock, without that sentence.
No start is assumed, and `video` takes no `--archive-start`.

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
  `GAME/shifts` has under that name. A version has nine digits at most: once
  an entry carries version 999999999, nothing more is cut under that name,
  and `video` says so.

No name holds a person's name: it is made of the directory's name, a side and
a number.

**A video is published once and never replaced.** Cutting the same player from
the same archive again writes the next version, and the highest version is the
current one. `video` first looks whether the newest video, a file of
`GAME/shifts` named as `video` names one, is already what it would cut, by a
hash of the plan that the sidecar beside it keeps, and then writes nothing and
says so:

```
home:17: current: /home/me/Videos/game-a/shifts/game-a-shifts-home-17-program_4k-3-v1.mp4
```

So a batch that was stopped is simply run again, and after a correction only
the players whose plan changed get a new version. The plan is the archive, the
ranges and the chapters. A video asked for with other switches is another
plan where the switch changes what is cut: for a player with an uncertain
shift, `--include-uncertain` after a plain video writes version 2, and the
plain video asked for after that is written again as version 3, because the
newest version is what counts. Where a switch changes nothing of a player's
ranges and chapters, his video is current. Earlier versions stay until their
owner removes them.

How a video gets there:

1. The command looks whether an operation owns the game, as `import` does, and
   takes the shift lock. It looks again once it has the lock, since the wait
   can be as long as another player's cut. With several players it does both
   for each.
2. `GAME/shifts` is made if it is not there. It has to be a directory of the
   game itself: a symbolic link, a file or a directory on another disk is
   refused by name, and nothing is written through it.
3. The name has to have a version left, and the plan's bytes have to fit the
   free space of the game's disk, or nothing is cut.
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
  the game depending on it; the next `video` that has a video to write then
  refuses a `shifts` that is a link, and says so. One whose video is current
  finds it through the link and writes nothing.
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
version, a picture too, when it picks the next one.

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
| `clips[]` | one a shift: `shift`, its number in the player's list when the video was cut; `id`; `period` where it has one; `stay_ms`, the stay's start and end; `range`, the range its clip begins in; `at_ms`, where its clip begins in the video; `title`, its chapter's |

The ranges tile the video: the first begins at 0, each next one where the one
before ends, and the last ends with the video. So a position `p` of the video
lies in the one range with `at_ms <= p < at_ms + (end_ms - start_ms)`, and its
game time is `start_ms + (p - at_ms)`. That is how a moment somebody saw in a
player's video is turned back into game time.

### A game's corrections

`GAME/_hockeymon/shifts/corrections.json` holds what a person said of the
game's shifts. No command writes it yet; `video` reads it, so a file that is
there is honoured. `list` does not read it yet and prints a list as it was
written. It is one JSON object, schema `hstream-shift-corrections-v1`, 1 MiB
and 4096 statements at most:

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
taken back and is passed over. Then each shift has a state, which `--dry-run`
prints at the end of its line:

| State | When | In a video |
| --- | --- | --- |
| `dropped` | an `off` of scope `shift` took it | never |
| `added` | it overlaps no shift of the list: a person said so | always |
| `confirmed` | it overlaps a shift of the list, and `on` statements speak for at least half of it | always |
| `edited` | it overlaps a shift of the list, is not confirmed, and a statement moved one of its ends | always where `on` statements speak for some of it; otherwise by the confidence and the reads of the list's shifts it overlaps |
| `detected`, `imported` | no statement changed it | by the rule of "Which shifts a video holds" |

What `on` statements speak for in a shift is the time an `on` covers that no
later `off` took. An `off` takes what was said in its span, in the whole of a
shift it drops, and in a short piece that goes with its cut. So what was said
in a shift goes when the shift is dropped, and does not come back when a later
`on` takes the shift back: of that shift's time, only what is said after the
drop counts.

The player's off-time is every moment an `off` covers, with the whole of each
shift one dropped, less what a later `on` took back: its own span and the
whole of each dropped shift it took back, and nothing else of a shift it was
joined with.

Two shapes of these rules are worth knowing. A span-scoped `off` over a whole
shift takes the shift out of the list, and the shifts after it move up by one;
only a shift-scoped `off` leaves a dropped shift in its place, so that the
numbers a person saw stay. And both scopes look at the list as it is when it
is read: an `off` of scope `shift` over 0 to 60 s still drops that shift when
a later detection finds it from -1 to 61 s. Where a later detection finds the
shift so much longer that the statement covers less than one half of it, as
from 0 to 150 s, the shift is not dropped: the span is cut out of it as above,
and the shift stands from 60 s on.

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
these corrections. Reopen before saving."). `redo` lists the actions that were
taken back, in that order.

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
  The order of `routes` was reasoned, not measured: the 4K copy stands first
  because it is what detection reads and a quarter of the master's bytes, and
  the stitched archive last because it shows the whole rink small. For the
  master before the mobile copy, between the two, no reason is recorded.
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
| 65 | refused by name: an archive that is not the file the list knew, or whose start is recorded nowhere; two archives of the kind asked for; corrections of a kind this build does not know, or made on another clock; a `GAME/shifts` that is no directory of the game; a name whose last version, 999999999, is taken; a video larger than the free space; an archive whose name is not UTF-8, which a video's sidecar cannot name; a player whose shifts are more than one video holds, 4,096, or are cut in more ranges than that; a player who was named and has no shift to cut |
| 69 | not there: the game directory, the list, an archive to cut from, a player the list does not hold, a side without a shift |
| 75 | try again later: an operation owns the game, its admission stayed busy, `--no-wait` met another shift command, the game's shift documents kept changing while a video was planned, or the archive changed after the command had read its index |
| 78 | a key of `shifts.video` or `shifts.correct` in the baseline is missing or malformed, said by its name; or `workflow.poll_interval_ms` is |
| 130 | it was stopped |

With several players, one who is not in the list or has nothing to cut does
not stop the others: the rest are cut, and the status is the first such
finding's. It stays that where the inventory cannot be refreshed after the
videos are written, which is said. With `--team` a player with nothing to cut
is one line and no finding. Anything else ends the command at that player.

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
- Find shifts, or change them: a list comes from an import, and the commands
  that write corrections are not built yet.
- Tell whether a list's times are right. A video shows what the list says.
- Remove an earlier version, or anything else it published.
- Clean up after being killed outright (SIGKILL, a power cut): what was
  staged by then, as large as the video at most, stays under
  `GAME/_hockeymon/shifts/work/` until the next shift command that writes
  into the game removes it.

## Building it

The tool needs neither a GPU nor Qt. It builds for both GPU backends and on
the Jetson:

```
make hstream-shifts
bazel-bin/src/apps/hstream-shifts/hstream-shifts cut SOURCE.mp4 OUT.mp4 RANGES.txt
```

It is not in the packages yet. On an AMD host, for which no package is made,
`make perf-rocm` builds it with the rest. `import` and `video` read the
bundled `configs/baseline.yaml`, which a build in a checkout finds by itself.

## For developers

`src/libs/media/Mp4Splice.{h,cpp}` is the library: `ReadMp4Index` reads the
movie box, `PlanMp4Splice` decides what each range holds and where it lands
before a byte is written, `SpliceMp4` writes the file in one pass. It links no
media library. `src/libs/media/Writeback.h` hands the file that is written to
the file system a stride at a time, from the splice's `written` callback:
`cut` and the export of a player's video both write through it. What the two
commands say meanwhile is the tool's, `src/apps/hstream-shifts/Progress.h`.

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
- `ShiftStorage` is the directory: the names, which list a command reads, the
  lock, the save through `work/`, the look for an owner, where a run and an
  archive begin, and what ties a list to a run and to an archive.
- `ShiftImport` turns the three formats into a list.
- `ShiftSettings` resolves the baseline's `shifts.video` and `shifts.correct`
  blocks, each key refused by its name where it is missing or malformed.
- `ShiftCorrections` is the corrections document: its reader, its rules, the
  rule of a competing save and the comparison of two clocks. It reads no game;
  `ShiftStorage` saves it under the lock.
- `EffectiveShifts` applies the statements to a list, and is a pure function.
  `video` reads a list's shifts through it; `list` does not yet.
- `ShiftClips` plans a player's clips (`PlanClips`), also pure, and hashes a
  plan.
- `ShiftVideos` names a video, opens what a command reads once (the list with
  its corrections applied, the archive and its start), fits a plan to the
  pictures a cut can begin on, and stages, cuts and publishes the video with
  its sidecar.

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

`src/apps/hstream-shifts/` is the tool, one source a command.
`//src/apps/hstream-shifts:shifts_tool_test` runs the built tool: `cut` on
hand-written MP4s, `import`, `list` and `video` on games it makes in a
temporary directory, with telemetry databases written from the recording
schema and archives written by hand. It needs no ffmpeg. A local disk answers
at once where a share makes a cut wait, so the test preloads
`slow_file_shim.so` (`SlowFileShim.c`) into the tool for those cases: it makes
`fsync`, `close` and `sync_file_range` wait on a cut's output and on a video's
staged file, which it finds below the game's `work/`; fails a synchronization
of such a file where a case asks for one that fails; records the
`sync_file_range` calls such a file is handed over with; and fails one of
them where a case asks for a write the file system did not take. The libraries
have `shift_documents_test`, `shift_storage_test`, `shift_import_test`,
`shift_settings_test`, `shift_corrections_test`, `effective_shifts_test`,
`shift_clips_test`, `shift_videos_test` and `published_archives_test`.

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
