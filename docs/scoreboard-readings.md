# Scoreboard readings in Program

HStream can read the arena board while it processes a game. It uses the selected
scoreboard corners in the stitched view, or the image from the synchronized
independent scoreboard camera. The readout includes home and away scores,
period, shots on goal, the game clock and each team's penalty numbers and clocks.

## Choose a display

In the Program scoreboard controls, select the arena layout and the display
for the next Play. **Real board** shows the perspective-corrected camera image.
**Generated graphic** draws a broadcast graphic with the scores, clock, period, shots
and penalties. **Real board and graphic** places them side by side with their top
edges aligned. The position control anchors the pair. The real board sits on
the right at upper right and on the left at upper left or upper center.
Both boards scale down together when space is tight. **Hide scoreboard** keeps the ice
clear. A selected layout continues producing readings with the artwork hidden.
The usual scoreboard position, scale and Show Scoreboard settings still apply.
At large scales the generated graphic fits within both the picture and the
GPU drawing budget, including room for penalty rows.

**Readings per second**, beside the layout, is how many readings a second the
next Play publishes for the generated graphic and the reading records. It
goes from 1 to the frame rate Program plays the selected recording at, rounded
up: 59.94 frames a second give 60, and a pair filmed at two rates plays at the
slower camera's. The desktop reads that rate from the header of each camera's
first chapter. Until it has it, and for a live source or recordings that give
none, the control goes up to 1000, the reader's own limit: a run publishes no
more than one reading a frame, whatever it is asked for. A value saved above
the frame rate stays as saved. One the reader would refuse, such as 0 or 1001,
does not load: the desktop names the range and holds Save Preset and Play
until `config.yaml` is corrected and the game loaded again.
The number does not change how often the board itself is read: see
[When it reads](#when-it-reads).

The bundled layouts are **Blaine Super Rink #1** (`blaine-super-rink-1`),
**City National** (`city-national`), **Dublin Iceland** (`dublin-iceland`),
**Eagles** (`eagles`) and **Vallco** (`vallco`). Select one for recorded or
live playback in Program or in `_hockeymon/config.yaml`.

```yaml
rink:
  scoreboard:
    display: both
    readings:
      layout: city-national
      per_second: 10
```

Vallco was calibrated on `blackhawks-e1` and checked on `blackhawks-p2`, a
second game at that arena with corners of its own. Its layout covers the
scores, period, game clock and two penalty clocks per side. Each display has
one digit size and one pitch: four clock digits of 31 by 72 at a pitch of 45,
with the separator between the second and third; two score digits of 47 by 75
per side, 52 apart; three penalty digits of 26 by 48 per row. A 24-pixel search
around the game clock separator follows the board as the camera shifts, and
each penalty row follows its own colon. The two games showed every numeral in
the clock's seconds and tenths and in the penalty seconds, scores up to 5 and
periods 1 to 3. Neither reached a score of 10: the tens position of each score
is placed by its display's pitch and has not been seen lit.
[Vallco](#vallco) has what the layout reads over a game.

Dublin Iceland was calibrated on `tv-14-1-p1`. Its layout covers the scores,
period, game clock and a penalty clock per side of a board of red LEDs, read
by their red light. Three segments of the home penalty clock never light. The
layout names them, and the reader reads those digits by the segments that
work. [Dublin Iceland](#dublin-iceland-and-gse-footage) has the layout and
what it reads over a game.

Blaine Super Rink #1 uses the saved
four-corner selection in `naphl-jax-a`, including the **SUPER RINK** header.
It covers the scores, period, game clock and the player number and clock in each
team's first penalty row. The 4K edit in `naphl-jax-nahtv` includes both this
physical board and a stretch of NAHTV footage with a different graphic.

By default, Program shows the real inset and uses the selected rink’s layout. Without a rink assignment, readings are off. Choose **Readings off** to explicitly disable them for a game. A layout can
also be an absolute path to a custom JSON file on the processing host. The
web workspace can select installed layouts. Use the saved scoreboard corners
for the chosen source. The selector finds the board's outline, and the layout
identifies the digit and separator positions within it. In interactive
playback a missing selection opens the selector, on AMD as on NVIDIA: an AMD
Program launch that draws or reads a board without saved corners plays on the
streaming runner, whose cropper has the selector. A launch that draws no board
and reads none opens no selector: with **Hide scoreboard** and no layout it
plays without a scoreboard, and on AMD it stays on the runner it had. A
detached run needs saved corners before it can read the board. So does a run
with the scoreboard dialog switched off
(`hstream_ui.show_scoreboard_dialog: false`, which the desktop passes to the
run as `HM_NO_SCOREBOARD=1`): it opens no selector either. With a layout in
use it stops at the first frame of a game without corners, with `Scoreboard
readings require saved scoreboard corners. Select the board before running
with prompts disabled.` Without a layout it saves the four zeros that switch
the scoreboard off, and plays.

`rink.scoreboard.readings.per_second` is how many readings a second Program
publishes: a whole number from 1 to 1000. The default is 1. Ten a second
follow the tenths of the last minute, and a number at or above the
recording's frame rate publishes at every frame of a recording whose frame
times are exact: [When it reads](#when-it-reads) has the rule. The number
does not change how often the board is read, and the reads around a frame
decide what is published at it: see
[What the reader publishes](#what-the-reader-publishes).
On each due frame, Program immediately emits a line beginning
with `HSTREAM_SCOREBOARD_READING ` followed by one JSON object. Its `time_ns`
is the game presentation time of that frame, including the recording start/seek
position for files and running presentation time for live games. The generated
graphic holds the published display until the next reading. A number that
stops reading keeps its value for up to a second, and a clock in minutes and
seconds for a quarter of a second. A clock in tenths counts on, or stands, for
half a second. The field is then cleared. A seek or selection change clears
the previous observation.
A displayed zero stays zero. An unavailable value appears as a dash.

The native reader keeps the rectified arena board and its seven-segment
classifier on the GPU. Three bytes per calibrated digit or separator (what it
reads as, and its brightness measured two ways), the board's measured offset
and whether the clock's lamps were found are copied back from each frame it
reads. The same
CUDA/HIP code supplies all Program outputs. NVIDIA supports live and recorded
games. AMD Program currently accepts recorded game sources on both of its
processing paths.

The reader samples the pixels inside the saved corners of the stitched
panorama, as the cropper receives it and before the cropper's own tone. Who
applies the tone follows the stitch precision, not the sources. An 8-bit
stitch leaves the panorama untoned, and the cropper tones its own output. A
high-bit stitch applies the shadow lift and exposure to the panorama in the
stitcher, and they clip the board's lamps. Auto stitches in high bit depth
when every source is 10-bit or deeper, and the **10-bit / FP16 mode** control
forces it on or off whatever the sources are.

When a layout is in use, a high-bit stitch therefore leaves the pixels inside
the scoreboard's corners, and two pixels around them, as the cameras gave
them: the corners the run starts with and the corners selected while it runs,
and on NVIDIA the corners a command moves. The real inset, the layout editor's
frame, the Stitched preview and the stitched archive show the board that way
too, and so does Program wherever the board itself is in the picture. A
Stitched-only run does the same, though it reads no board. A board read from
the independent scoreboard camera is unaffected.

The stitcher takes the corners at launch. The run also gives it the corners of
every selection saved while it runs, a game's first one included. On NVIDIA it
gives it the corners a `scoreboard-perspective-polygon` command gives the
cropper as well; the AMD runners refuse that command. A stitcher that a seek
rebuilds is given them again. A high-bit stitch still tones the board in these
cases:

- The frames already stitched when a selection is saved keep their tone. In a
  game's first run, where the selector opens on the first frame, the board
  was still toned one frame after the first reading and untoned from three
  frames after it. The first reading of such a run comes from a toned board.
- A rotation during Play, the desktop's Rotation control on NVIDIA and on the
  AMD streaming runner, retires the corners with the output the run leaves.
  The turned output's frames carry scoreboard corners of their own, none, and
  a frame's own corners come first: the stitcher tones the turned output
  whole. The cropper drops its corners at the turned output's first frame and
  the reader stops there. No reading is published and the generated graphic
  goes, until **Select scoreboard** chooses corners on the turned output. The
  frames of the output the run leaves are read to the last, untoned.
- Corners chosen on a turned output are read from the picture the selector
  held, and the run gives them to the stitcher. That output's frames still
  carry their own, none, so the board the reader samples there stays toned.
  It is untoned from the next epoch the stitcher is given that carries those
  corners or none: on NVIDIA when a seek rebuilds the pipeline, on either
  backend when the desktop sends the turned output's own angle again, and at
  the next Play at that rotation. A seek on AMD keeps the stitcher. A Play at
  another rotation drops the turned output's mask and corners and asks again.
- A turn back to the rotation the corners were saved for brings them with it
  only while the turned output's mask is not yet published: the frames that
  follow carry those corners, and the board is read and untoned as before (by
  the code; not run with a reader). After that publication the game has no
  corners to bring, and the turn back is a rotation like any other.
- Corners the cropper takes from the saved configuration by itself, after a
  first selection was cancelled, reach the stitcher at the next Play.
- A run with no layout in use tones the board, the frame the layout editor
  takes from that run included. A first layout drawn on a playing game's
  frame is therefore drawn on a toned board and read afterwards from an
  untoned one. The digits are in the same places on both; only their tones
  differ. With playback stopped the editor's frame is the one kept for
  rink-mask calibration, or comes from the recordings, and neither is toned.

On AMD, Stitched playback and the streaming runner's Program always stitch in
high bit depth and follow the same rule. Stitched playback takes the corners
at launch only, and a rotation during it tones the turned picture whole. The
streaming runner's Program also gives its stitcher the corners the operator
chooses during the run, at the first picture of a game without corners or
when the desktop asks for a selection; the pairs stitched before the run's
next turn keep their tone. It gives the stitcher what a selection saved
before it gives it another output, so corners chosen just ahead of a rotation
hold for the frames still stitched of the output they were chosen on. The
default AMD runner's Program stitches an untoned panorama and tones only its
outputs, so its reader never sees the tone, and it has no rotation during
Play.

## Manage layouts

Choose **Manage scoreboard layouts…** beside **Arena layout** in the desktop or
browser Program controls. Create a named layout or clone a bundled one. Bundled
layouts are read-only. A saved personal layout can be opened and edited again.

The manager opens with the selected game’s scoreboard already visible. Hover over a disabled
**Manage scoreboard layouts…** button to see which step the game needs, such as finishing
stitching calibration or selecting the four scoreboard corners in Program.

During local Program playback, opening the editor pauses the game and shows the
current stitched scoreboard with its recording time. Save or close the editor
to resume. Opening it on a game you paused yourself leaves playback paused
when you close it. The frame comes from the full-resolution game image, so
you can open Manage from either preview tab. A separate scoreboard camera
supplies its synchronized frame when it is the game's scoreboard source.

For a desktop Program or Stitched preview, the editor matches the board to
the frame the native renderer drew. In a connected browser preview, Manage freezes the video element and requests
the frame the browser reported displaying. The runtime verifies the peer, route
and frame sequence before looking up its board. An editor with no visible
preview uses the current processed frame, including when another tab is watching. The runtime
retains up to 16 rectified boards for local playback, or up to 128 for a
browser preview to accommodate encoding and receiver delay. Both histories
are limited to 64 MiB. A 639 × 320 browser board fits 82 frames, about 1.37
seconds at 60 fps. Only the selected board is read back for each capture.
If a displayed frame has expired, the editor reports it and releases its pause.

With playback stopped, the editor uses the frame chosen for rink-mask
calibration. If the game has no such frame, the **Start** playback time selects
the frame from the original recordings. A calibrated pair uses its camera
offsets, including when the selected instant is in a later chapter. For a
board that spans the two cameras, the source with the most scoreboard pixels
supplies the overlap. The other camera fills the uncovered area. Editing
leaves the game's calibration files intact. A stopped independent camera
uses its saved preview time for recordings or captures its current live frame.
Import upright board images to check other scores, lit penalties, or tenths.

Click a box on the preview to see its field, format, box type and number.
The selectors follow your click. Selecting a field or box in the controls
also highlights it on the board. Click again to cycle through overlapping boxes.
Clone a bundled layout to edit it. Drag a box to move it, drag a handle to resize
it, or use the coordinate controls. Delete removes the selected box.

To map a new digit, choose its field, format and box type, then drag in an empty
part of the preview. Shift-drag to draw over an existing box. Map whole digits
from left to right. Clocks can also have boxes for lit dots, dark dots and digits
that must be blank. Check the reading against the image. An unfamiliar reflection or partially lit digit can give an
unknown value. Select red LED illumination on boards with white reflections
across red digits. A board that omits the decimal point can use an implicit
decimal when both colon dots are dark and a spare digit is blank.

A layout can name the segments of a digit that never light (step 7 of
[Set up another board](#set-up-another-board)). The editor has no control for
them: they are written in the layout's JSON. The desktop editor keeps them
when such a layout is cloned, edited and saved. Each entry stays with its
digit box: a box that is moved keeps it, a box that is removed takes it
along, and a new box has none. The preview shows a dash for a field whose
digits leave it between two values: one picture cannot tell them apart.

If a clock mapping is incomplete, the editor identifies the field and format
even when a different field is selected. For example, an away penalty clock
using `m:ss` needs three **Digit** boxes, then two **Lit separator** boxes,
one for each dot of the colon. The message shows how many of each you mapped.
Other mapped fields continue to show their readings while you finish the clock.

**Clock alignment radius (px)** sets how far the reader looks around their
boxes for the game clock's separator lamps, 0 to 32 reference pixels (step 5
of [Set up another board](#set-up-another-board)). With a radius above 0 the
preview draws the board where the reader found those lamps, under the boxes
as they are saved, and a box moved or drawn there is saved in the layout's
own coordinates. A row that follows a colon of its own is read up to 8 pixels
from there, so its boxes can sit a few pixels beside digits that read
correctly. With radius 0, with no game clock mapped, or when the lamps were
not found, the board is drawn at its saved place.

Save the layout to reuse it across games. The checkbox **Use as default for**,
which ends with the selected rink's ID, assigns it to that rink. With no rink
selected it reads **Use as rink default** and is disabled.
**Clear rink default** removes that assignment and keeps
your saved layouts, current draft and other rinks’ assignments. Use the
rink default in a game to follow that assignment, or select another layout in
the game to override it. The rink ID is `stitching.rink_config`. The shipped
`rink.scoreboard.readings.layout` is `"@rink"`. A JSON null turns readings off,
and a `managed:<id>` selects a personal layout.

The desktop library lives in `~/.config/hstream-ui/scoreboard-layouts.json`.
The web library belongs to the signed-in account. A submitted job captures its
layout data so later edits can apply to the next game without changing an
already submitted run. Moving a camera changes the four corners in that game’s
calibration. The layout keeps its boxes in upright board coordinates.

### Installing and upgrading layouts

The Debian package installs each arena's JSON in
`/opt/hstream/configs/scoreboard-layouts/`. Deployment uses the same package.
New arenas appear on upgrade, and untouched layouts follow the shipped version.
If you changed a field, the installer keeps your digit boxes and imports changes
to other fields. If both versions changed the same field, your version wins.
A change of reference image size keeps the size and field geometry together.
Reinstalling or upgrading a release that still ships a locally deleted layout
keeps it deleted. Personal clones and rink assignments stay in the desktop or
web account that created them.

The package keeps the incoming factory files in `/opt/hstream/share/scoreboard-layouts/`
for comparison. On the first upgrade from older packages, a previously modified
file with no known original is preserved as a whole. If a replacement appears
between unpacking and configuration, it stays active. The installer reports the
earlier file’s path under `/var/lib/hstream/scoreboard-layouts/legacy-recovery/`.
Packages predating this
upgrade support still use their original overwrite behavior on downgrade.

## Inspect an image or read a finished recording

`hstream-read-scoreboard` is a separate CPU tool for calibrating a layout or
reading a previously rendered recording. It takes a Program export, fixed arena
camera, stitched video, or PNG/JPEG still and writes one JSON line per reading.

Use the board already located by the [scoreboard selector](scoreboard-proposals.md)
and rendered in the Program export. Mark the corners **in that export** once,
including any border used by the layout. For example, this `board.json`
describes the upper-left City National overlay in a 3840 × 2160 Program file:

```json
{"size":[3840,2160],"corners":[[0.3,0.8],[383.5,1.1],[383,187.1],[0.3,187]]}
```

The four points map to the readable board's top left, top right, bottom right
and bottom left, in that order. For a mirrored overlay choose the source
corners in the order that restores the printed labels. Inspect the result
before reading the timeline. From a checkout:

```sh
layout=configs/scoreboard-layouts/city-national.json
scripts/read_scoreboard.py program.mp4 --geometry board.json --layout "$layout" --inspect check.png
scripts/read_scoreboard.py program.mp4 --geometry board.json --layout "$layout" --per-second 1 > readings.jsonl
```

The installed command is `hstream-read-scoreboard`. Packaged layouts live in
`/opt/hstream/configs/scoreboard-layouts/`. On Ubuntu, install the reader's
Python dependencies with `apt install python3-opencv python3-numpy python3-av`.
A Python environment with `opencv-python-headless`, `numpy` and `av` also works.

For the selector's original `s.png`, copy its accepted
`rink.scoreboard.perspective_polygon` into `corners` and use that image's
original width and height. A configured independent camera uses
`rink.scoreboard.camera.polygon` and its `source_dimensions`. A resized,
rotated or cropped archive needs coordinates from its own coded pixels.
Matching dimensions alone cannot establish that two files have the same
view. Choose new corners if the view moves.

For an already-cropped still, use `--whole-board` in place of `--geometry`:

```sh
scripts/read_scoreboard.py board.png --whole-board --layout configs/scoreboard-layouts/eagles.json
```

## What an observation means

Each line has schema `hstream-scoreboard-reading-v1`, the layout name,
`time_ns` and a `fields` object. For example, a game clock reading of 7:43
has the value `{"display":"7:43","milliseconds":463000}`. All five bundled layouts read
final-minute tenths. The Eagles recording shows `43.9` and `22.6`. City
National also displays `0.0` at zero.

Scores, period, shots and penalty player numbers are integers. Penalty clocks
use the same representation as the game clock. For example,
`home_penalty_2_player` and `home_penalty_2_clock` refer to the second home
penalty row even when the first row is dark. A blank or uncertain field is
`null`. A visible zero is zero. The reader evaluates each field independently,
including the player and clock of each penalty. Unconfigured fields are
absent. A null clock supplies no evidence that a penalty ended.

In the offline tool, video time starts at the first displayed frame of the selected file's first
video stream. `--per-second` takes a whole number from 1 to 1000. Each reading
uses the first frame at or after a multiple of one second divided by it and
reports that frame's actual elapsed presentation time, rounded down to
nanoseconds. A gap skips the times it passed. Missing or decreasing timestamps
fail the command. A still has `time_ns: null`. A separate camera chapter has
its own time origin. Account for chapter durations and the configured
[start offset](scoreboard-camera.md) when aligning that timeline to game video.
Check the exit status when consuming JSONL. Lines emitted before a decode
failure describe only that prefix.

## What the reader publishes

One frame is not enough to trust. A digit that changes shows its old strokes
with its new ones for about five frames, so 7 to 6 looks like 8, and 5 to 4 and
4 to 3 look like 9. A bumped camera smears the board. The reader therefore
reads the board on a schedule of its own, and publishes what its reads
agree on. Program's reader and `hstream-read-scoreboard` on a video follow the
same rules. A still is read once and published as it reads.

### When it reads

The reader reads a frame every 100 ms, counted from its first frame. While the
game clock shows tenths, or 1:01 or less, it reads every frame. It goes on
doing so for two seconds after the last such read, unless a read shows the
clock above 1:01.

`per_second`, or `--per-second` offline, only sets when a reading is
published: at the first frame, and then at the first frame at or after each
multiple of one second divided by it from there. That step is kept in whole
nanoseconds, rounded down, so 60 a second are due 16,666,666 ns apart and
publish at every frame of a recording at 60 or at 59.94 frames a second whose
frame times are exact. A frame is passed by only when no multiple of the step
falls after the frame before it and at or before it. A rate whose step is not
above the shortest gap between two frames therefore publishes at every frame,
however long the recording. A container that rounds its frame times makes
some gaps shorter than a frame. Matroska keeps them to the millisecond, and
its recording at 60 frames a second has frames 16 and 17 ms apart: 63
readings a second, due 15,873,015 ns apart, publish at every frame of it
whatever its length. With frame times rounded to the nearest millisecond, 62
pass no frame by for 12.9 hours and 61 for 93 minutes, and 60 pass every
third frame by for the first 2.3 hours. A start, a seek, a change of corners
and a timestamp that goes back each begin again with a first frame.

A frame is not read for being due. Between two reads a reading is what the
reads before it give at that frame, so two rates publish the same reading at
a frame they share, and a recording takes as long to read offline at one
reading a second as at sixty.

### What one read gives

Each read rectifies the board and classifies every mapped box. Two rules look
beyond a single box.

An unlit digit left of a lit one is not dark. The lit digit's glow reaches it,
and so do a post or small lamps in front of the board. By itself it reads as
unknown, or now and then as a numeral, and a score of 5 becomes 15. Each digit
position therefore has a brightness, that of its strongest segment. From the
left of a number or a clock, a position less than half as bright as the next
numeral to its right is unlit, up to the first position that is not. The last
digit is never changed. The unused digit of a tenths display (`blank_digits`)
is unlit when it is less than half as bright as the dimmest numeral of that
display.

On a board of red LEDs (`illumination: "red"`) the digits are read by their
red light alone, and a position has two brightnesses: by its red light, and as
the camera saw it. A white reflection takes most of a lit digit's red light
and adds to what the camera sees, so neither says alone whether a digit under
or beside a reflection is lit. A position is unlit only when both put it under
half of the next numeral. When the two disagree, the field is unknown for
that read. A reflection across one digit of a red number or clock therefore
makes that field unknown while it lasts. A reflection strong enough to wash a
leading digit out still reads it as unlit: on the Dublin boards that begins
at about 240 of 255.

A digit can have segments that never light. A layout names them
(`dead_segments`, step 7 below), and the reader leaves them out of what it
reads of that digit: which segment is the strongest, which are lit, which
numeral they make and how bright the digit is. The digit is read by the
segments that work. Two
numerals whose working segments are the same look alike on it: without its
top bar a 7 is a 1, without its middle bar an 8 is a 0, without its upper
left stroke a 9 is a 3. Such a digit reads as all the numerals it shows that
way, and its field has a text for every choice of one of them, less the texts
its format rules out, such as a clock with 80 seconds. One text left is a
plain read. Two to eight are the read's alternatives, and
[what is published](#what-is-published) says which of them counts. More than
eight are no read. A neighbour's glow lights the two strokes of a 1, and a 1
that such glow explains is taken for unlit: on a digit with dead segments
that holds for every numeral that shows like a 1.

Whether a cell is dark is still asked of all its pixels. Light on a segment
that is named dead changes nothing on a lit digit. On an unlit digit it can
make the cell unreadable where it would be blank, and with three or more
segments named dead it can read as a numeral of next to no brightness, because
their light reaches the place of a working segment: on drawn digits 21 of the
91 sets a layout may name did, and no set of one or two segments.

With a `clock_registration_radius`, the game clock's separator places the
whole board (step 5 below). Corners picked a few pixels off still move the
small penalty digits at the edge of the board out of their boxes. Every other
field that has a colon therefore looks for its own colon within 8 pixels of
that place and moves all of its boxes with it. The first eight such fields of
a layout do. A field whose colon is dark stays where the game clock put it.
`--inspect` draws each field where it is read.

### What is published

At a due frame each field gets the value its reads confirm.

- The first read is published as it is, for 260 ms.
- A score, a period, a shot count or a player number needs the same value in a
  read 95 to 260 ms earlier. It is then published for one second after the
  last read that confirmed it.
- A clock in minutes and seconds needs a read 95 to 460 ms earlier that showed
  the same value or exactly one second more. Its window is wider than a
  number's because a digit can take two reads to change. It is published for
  260 ms.
- A clock in tenths changes every tenth of a second, and most frames show a
  ghost of the digit before. The reader therefore keeps a model of it instead
  of trusting a frame: the clock runs at real time, or it stands.
  - It runs when three values agree, within 40 ms, on where their tenths ran
    out. The last read of a value, once another value is read, marks that
    point. A ghost can only make it late, so a point that two other values
    contradict is left out, and of two agreements of the same size the
    earlier wins. The reading is what a clock counting down through those
    points shows at the due frame.
  - It stands when the board still shows a value a whole tenth after the count
    left it, or when 14 reads in a row over 200 ms agree. A value that ends in
    8 needs more, because the 8 that becomes a 7 and the 7 that becomes a 6
    both still look like an 8: 240 ms after the count left it, or 14 reads
    over 440 ms. A standing clock stays so while its value is read.
  - A standing clock starts again, and a clock in minutes and seconds enters
    its last minute, from the last read of the value it held. One read of a
    lower value is enough.
  - The model lasts half a second past the last read that fits it. After that
    the clock is unknown until the reads give a new one. `0.0` is published
    only while the board is read as showing it. The model's clock is
    published as the filter spells it, so a leading zero the board lights
    shows only in a first read: a board that reads `00.9` publishes `0.9`.
- With a `clock_registration_radius`, a read is taken where the game clock's
  lamps put the board, or at the saved boxes when the lamps were not found.
  The board moved when the lamps put it more than 3 pixels from where a read
  at most 120 ms earlier found it, or, with no such read, from the one before
  it if that is at most 260 ms old. The camera was bumped, and the picture is
  smeared. Such a read counts only for what it repeats: a value the field's
  reads confirmed in the last 460 ms, or, on a clock in minutes and seconds,
  the second after that value. It can keep a value and move a clock on by a
  second, and brings in nothing else. A read taken at the saved boxes counts
  for nothing once the lamps have put the board more than 3 pixels from them.
  The board is taken to be where the lamps last put it, however long ago,
  until they are found again or the reader starts over.
- On a clock in minutes and seconds, a read with alternatives counts for the
  one of them it repeats, in that same sense: the value the clock's reads
  confirmed in the last 460 ms, or the second after that value. A text with
  more digits than the confirmed value repeats nothing: its first digit was
  unlit and has lit. When none repeats, or more than one, the read counts for
  nothing. Such a read keeps a clock's value and moves it on by a second, and
  starts nothing: not as the first read either, so a still gives no value for
  such a field. For a number and for a clock in tenths a read with
  alternatives counts for nothing. No alternative is published.

### What stays unknown

A field is `null` at a due frame when its reads confirm no value there:

- a value that one read gave and no other, such as the 9 of a changing digit;
- a field that has not read for longer than its value is kept, such as a dark
  penalty row or a digit behind glare;
- a clock in tenths whose reads give no model yet. After a seek into the last
  minute the first read is published for 260 ms. The model needs three values
  to have run out and a fourth to be read: 0.2 to 0.3 s after the seek when
  every read is clean, often before those 260 ms end, and about half a second
  in the recorded reads, where ghosts make the values run out late. The clock
  is unknown between the two, unless its reads show it standing first. A clock
  set from minutes and seconds to a standing value in tenths is unknown from
  260 ms after its last confirmed second until its reads show it standing;
- a field whose reads of a moving board do not repeat its value, and every
  field while the lamps are not found on a board that sits away from its
  saved boxes;
- a clock whose reads have alternatives and no confirmed value to choose by:
  one first seen at a value that two numerals share, until the second read of
  its next value that only one numeral gives;
- a number, and a clock in tenths, for as long as its reads have
  alternatives.

Frames more than 260 ms apart confirm no number, and frames more than 460 ms
apart no clock. A recording at three frames a second gives only its clocks in
minutes and seconds after what its first frame read, and one at two frames a
second nothing.

Limits remain for a clock in tenths. The times given are for 59.94 reads a
second. For a tenth of a second after it stops, the reading is one tenth
lower than the board: the count runs on until the reads show that the clock
stands. That takes every read of the standing value to succeed, from the last
one before the count leaves the value to the one that shows the stop. When
one of them gives no value, the stop shows only 14 reads after it, and the
reading gets three tenths low, or four when the unread read is the one that
would have shown the stop or the one before it. The reading is then wrong
until up to 0.43 s after the stop, and each further read without a value adds
up to 0.22 s and two tenths. A value that ends in 8 takes a quarter of a
second and three tenths while every read succeeds. After one read without a
value there, the stop shows only when the reads have agreed in a row over
440 ms, 28 reads later: the reading gets five to seven tenths low and is
wrong until up to 0.8 s after the stop. A standing clock that one read shows
one or two tenths low is taken to have started: the reading falls for 0.22 s,
to four tenths below the board. And for the first half second after the clock
starts again, the reading can follow a tenth of a second late.

A digit with dead segments has limits of its own. A value that two numerals
share is read only on a clock in minutes and seconds, as the continuation of
a value read before. When its reads stop for more than 460 ms, the clock
stays unknown until it shows a value that only one numeral gives. Two
alternatives one second apart both continue the clock, so neither counts: on
a seconds digit without its lower left stroke, which shows 5 as 6 and 8 as 9,
x:x6 is published for a quarter of a second as the second after x:x7, and the
clock is then unknown until x:x4. A number and a clock in tenths take nothing
from a read with alternatives: a number is unknown for as long as it shows a
value that two numerals share. The same goes for a first digit that was unlit
and lights as a numeral which shows like 0. On a tens digit without its
middle bar, 85 after 5 reads as 5 or 85 and is unknown, and so is 85:23 after
5:23 on a clock.

A clock that changes to a value which shows like the one it left, or like
the second after that, is not seen to change. Its reads continue the old
clock, and that is what is published until the value changes again. The clock
can be set by hand, or its row can pass to another penalty. Where 7 shows as
1, a clock set from 1:18 to 1:11 reads 1:17, one set from 1:17 to 1:11 stays
1:17, and a row that passes from a penalty at 0:27 to one with 0:21 left
shows 0:27 until 0:20.

The reader reports what the board showed and does not infer goal or penalty
events. A wrong value that two reads agree on is published.

## Set up another board

Eagles and City National read home and away scores and shots, period, game clock, and two penalty rows per side. Dublin Iceland reads scores, period, game clock and a penalty clock per side.
Use the printed labels to assign teams. A broadcast graphic with a proportional
font, a dot-matrix text display or a period indicator lamp needs a different
recognizer.

1. Run `--inspect board.png` with the geometry and **without** a layout to
   save a clean rectified reference. Inspection uses the first video frame or
   the supplied still and requires a new output filename.
2. Copy the closest layout JSON. Set its name and reference `size` to the
   rectified image's width and height. Visible digits on another frame can
   help locate unlit cells. Positions scale with the board when the same
   physical layout is filmed at another resolution.
3. Each cell is `[x,y,width,height]` in reference pixels. Bound the **whole
   digit cell**, including all seven segments regardless of which ones are lit.
   List cells left to right. A `number` has one to three digits. Remove fields
   the board does not show. The digits of one display have one size and one
   pitch. Measure a display on frames that light every position, give its
   digits the same width and height, and place a position that never lit, such
   as the tens of a score, by that pitch. Boxes fitted one at a time to the
   frames at hand drift away from the display and stop reading when the board
   moves a few pixels.
4. A clock format (`m:ss`, `mm:ss`, `s.t` or `ss.t`) lists its `digits`
   and the small `dots` rectangles that must be lit. The first digit of a
   two-digit minutes or seconds group may be blank. For a switching display,
   use `dark_dots` and `blank_digits` to tell the formats apart when they
   share positions. The bundled layouts include examples. Dublin Iceland uses `illumination: "red"` and its seconds format sets `implicit_decimal: true`, with two dark colon dots and a blank spare digit.
5. For a board that moves within the saved corners, set
   `clock_registration_radius` to the largest expected displacement in reference
   pixels (0–32). With a positive radius, the reader searches around the mapped
   game clock separator and shifts every field by the measured distance. A clock
   that switches between minutes and tenths needs a mapped spare blank digit
   for its decimal to guide alignment. When the lamps are dark or give several
   plausible positions, the reader uses the saved boxes for that frame. A
   shifted cell that falls outside the image makes that format unreadable.
   A vertical stroke of a digit passes for a colon's lamps. Where the last
   minute shows no lamp, as with an implicit decimal, keep the radius well
   under the distance from the colon to the nearest digit: Dublin Iceland
   has 10 pixels there and a radius of 3.
6. Run `--inspect` **with** the layout. The PNG contains the clean board, an
   annotated copy with the sampled cells, and a field legend. Verify a running
   and stopped clock, both teams, and populated and dark penalty rows.
7. A digit with a segment that never lights reads nothing for the numerals
   that need it, and can read as another numeral: a 7 without its top bar is
   a 1. Name such segments in the digit's format, one string for each digit
   box in the order of `digits`: `"dead_segments": ["f", "g", "a"]`. The
   letters are `a` for the top bar, `b` upper right, `c` lower right, `d` the
   bottom bar, `e` lower left, `f` upper left and `g` the middle bar, each at
   most once, and an empty string for a digit that is whole. A set that holds
   every segment of some numeral is refused, because that numeral would look
   like a dark digit: `b` and `c` together are the whole of a 1. A field with
   two formats needs the list in each format that has the digit: a format
   without it reads the digit whole, and takes a 7 without its top bar for a
   plain 1. Take the dead segments from footage that shows several numerals
   in the position, and check that the segment stays dark on every numeral
   that should light it. [What one read gives](#what-one-read-gives) says how
   such a digit reads.

For each read, the reader rectifies the board, measures the bright strokes and
dark gaps, and accepts an exact seven-segment pattern with sufficient contrast.
An invalid time, a lone colon, or competing interpretations give a null.
A still stands alone. On a video the reads around a frame decide
[what is published](#what-the-reader-publishes). An LED exposure that drops an entire segment can form
a different legal digit. Glare, blur, compression and a loosely fitted layout
can produce missed or incorrect readings. The tool reports observations and
does not infer goal or penalty events.

The native profile parser accepts JSON up to 64 KiB, up to 64 fields and 512
distinct boxes on a board up to 4096 pixels per side. A digit box counts once
for each set of dead segments its formats read it with, in the layout tool
too. A box that a row with a
colon of its own shares with another field is read once for each. A cell spans at most
512 pixels per axis, and a separator spans at most 4096 pixels in total.

## Checks on arena footage

On 26 frames from the two arenas, the native CUDA reader matched the offline
reference for all 364 fields. On the original stitched selector images it read
Eagles 2–4, period 3, 7:43, and City National 4–2, period 3, 0.0. The comparison
below uses independent visual labels and includes readable fields both readers
missed.

Six separately transcribed Program frames at 210, 660 and 900 seconds in
`2025-2026/col-steamboat-b/tracking_output-with-audio.mp4` and
`vegas-gknights-1/vegas-gknights-1-program_4k_output-with-audio-11.mp4`
gave the results below. FFmpeg extracted the individual frames. The layout
measurements used other frames. The last column counts visually dark fields
reported as null.

| Field | Correct visible values | Wrong values | Visible but null | Dark and null |
| --- | ---: | ---: | ---: | ---: |
| Scores | 12 | 0 | 0 | 0 |
| Game clock | 6 | 0 | 0 | 0 |
| Period | 6 | 0 | 0 | 0 |
| Shots | 12 | 0 | 0 | 0 |
| Penalty player | 4 | 0 | 0 | 20 |
| Penalty clock | 3 | 0 | 2 | 19 |

The two missed penalty clocks were the Eagles board's away 0:06 and second
home 2:57. The player numbers in both slots remained readable. These counts
cover those two recordings. Additional Eagles checks found visible scores
that returned null early in the game.

The original City National Program file also ran directly through the video
reader. It read `12:32`, `12:31` and `12:30` at 0, 1.001 and 2.002 seconds.
The older 8036 × 4520 Eagles file has backwards presentation timestamps in its
first GOP (0, 1072, 528 at 16000 ticks/s). Direct timeline extraction stops
there. Its individually extracted frames remain usable for reading the board.

Run `python3 scripts/read_scoreboard_test.py` for generated digit, clock,
perspective, file-decode and timestamp regressions, and for what a recording
with changing digits publishes. `python3 scripts/scoreboard_reading_filter_test.py`
and `//src/libs/scoreboard:reading_filter_test` replay the same 18 recorded
sequences of reads in `src/libs/scoreboard/testdata/reading_filter` and hold
the same case for each rule above. `reading_gpu_test` also runs the kernel by
itself for the registration flag, boxes at the board's edges, red boards and
digits with dead segments, on the boards and with the reads that
`read_scoreboard_test.py` holds the offline reader to.

The offline reference and the GPU reader resample a digit differently, so a
position's brightness can differ by one between them, or on a red board now
and then by two, and now and then a
digit at a threshold reads in one and not in the other: one field on one board
in each of two generated suites of 696 and 632 boards, one field on one of
1,200 real Vallco boards and none on 1,192 real Dublin boards. Over all 49,086
stored Dublin boards, read with the home penalty clock's dead segments, three
fields on three boards differed. A separator lamp
whose contrast falls between 27.5 and 28 is lit for the GPU reader and dark
for the offline one, because the kernel rounds each pixel's contrast to a
whole number before it compares with 28.
The brightness was compared on 840 more generated boards, 248 of them red: in
either of its two measures it differed by one at 871 of 12,472 digits and by
two at one, a digit of a red board in the light it is read by, 191 for the
GPU reader and 189 offline (an RTX 5090, the offline reader on OpenCV 4.14.0).

Two tests of the reader are tagged `manual`, and no suite or wildcard runs
them: `//scripts:read_scoreboard_test`, which is
`scripts/read_scoreboard_test.py` under Bazel and needs NumPy, OpenCV and PyAV
in the `python3` on `PATH`, and
`//src/apps/hstream-cli:configurator_scoreboard_uri_test`, which seeks a file
source on an NVIDIA GPU and checks the game time its frames are read at. Run
them by name:

```bash
bazelisk test --config=opt --cpu=k8 --local_test_jobs=1 \
  //scripts:read_scoreboard_test \
  //src/apps/hstream-cli:configurator_scoreboard_uri_test
```

### Vallco

`blackhawks-e1` is 94 minutes at the arena, filmed in 10 bits at 59.94 frames a
second. Program read its first 5,640 s, of 5,648, on an RTX 5090 at ten
readings a second. Each of the 56,400 readings was compared with what the board
showed from 0.3 s before it to 0.11 s after. That reference was read from every
sixth frame of the recording, and an independent transcription of 120 board
pictures, each read twice, agreed with it on 1,919 of 1,920 values.

| Field | Right | Wrong | Lit and not read |
| --- | ---: | ---: | ---: |
| Game clock, minutes and seconds | 50,507 | 0 | 4 |
| Game clock, tenths | 3,197 | 0 | 7 |
| Home score | 56,400 | 0 | 0 |
| Away score | 56,400 | 0 | 0 |
| Period | 51,860 | 0 | 0 |
| Home penalty clock 1 | 5,518 | 0 | 0 |
| Home penalty clock 2 | 1,769 | 0 | 1 |
| Away penalty clock 1 | 7,037 | 0 | 9 |

The rows do not add up to 56,400. The reference has no value for the clock on
2,685 readings, for the period on 4,540 and for the three penalty rows on 158,
27 and 92, and a penalty row is dark for most of the game. No dark row was
read as lit. The second away row never lit.

The whole-second readings that were not read came in four runs of at most
0.8 s. One, of 0.4 s on the game clock, is a bump that moved the board 10
pixels, and its frames did not read. Two are on a penalty row near the end of
the game, 0.1 and 0.8 s long, while the clock's lamps were not found. The
fourth is one reading as a penalty row went dark.

A second run at the default of one reading a second published 5,640
readings, each the one the first run published at that frame. None was wrong.
The clock was not read on 1 of them and a penalty row on 1.

A rate above ten a second, or one that does not divide ten, publishes at
frames the reader does not read. For those the filter was given the stored
reads of every sixth frame of both games and asked, outside the tenths, for
its value at the five frames between each two reads: 1,147,806 values on
`blackhawks-e1` and 1,094,130 on `blackhawks-p2`, none of them wrong, with 259
and 1,995 not read. In the tenths every frame is read.

The clock showed tenths on 5,860 readings. From one reading to the next it
stayed or fell by one or two tenths, except four times when it rose, three
by one tenth and one by two. Each was right after the clock stopped, the one
by two on a value ending in 8 (see [What stays unknown](#what-stays-unknown)).

`blackhawks-p2` is a second game there. Its saved corners put the board about
11 pixels sideways and 7 vertically from where the layout expects. Its saved
state is in the older flat game layout, which Program no longer reads, so
every sixth frame was read by the same kernel and rules outside Program: game
clock 48,658 right, none wrong and 9 not read; no score, period or penalty row
wrong. The home score was not read on 373 readings, 364 of them in one stretch
of 36 s near the start of the recording: the board showed no game clock, so
its lamps were not found, and it sits away from its boxes. The other fields
were not read on at most 9.

On an RX 9060 XT the streaming runner read every field right on the 150
readings of a 15 s Program run. On a copy of the game without corners the
same run opened the selector, and with the corners chosen there every field
was right except the clock on the first two readings, which come from pairs
stitched before the selection.

The same run was turned by one degree while it played. The 40 readings
before the turn were right. The turned output had no corners: its first 20
pairs were played without a reading. With the corners chosen again there,
the readings came back at the next pair, from a toned board (4.22% of its
values at 250 or more, where the untoned board has 2.36%): of 41 readings
none was wrong, and the clock was not read on 21, a penalty clock on 5 and a
score on 2. Once the turned output's own angle was sent again the board was
untoned (2.32%) and every field was right on the 50 readings that followed. A
launch at the turned rotation read its 60 readings right, from an untoned
board.

### Dublin Iceland and GSE footage

`tv-14-1-p1` is 82 minutes at the arena, filmed in 10 bits at 59.94 frames a
second. The board has a four-digit game clock with a colon, a one-digit
period, a score of two digits on each side and one penalty clock on each
side. It shows no shots and no penalty player numbers. In the last minute the
clock shows seconds and tenths in its first three positions, with the colon
dark and the fourth position blank. It has no decimal lamp, so the tenths
format is an implicit decimal.

Each display has one digit size and one pitch: four clock digits of 30 by 52
at a pitch of 35, with the colon between the second and the third; two score
digits of 36 by 52 per side, 41 apart; a period digit of 27 by 44; three
penalty digits of 23 by 39, the two of the seconds 25 apart and the minutes 35
left of the first. The recording showed every numeral in the clock's last
three positions, 1 to 5 and blank in its first, the home score from 0 to 9 and
periods 1 to 3. The away score stayed 0 and the away penalty clock never lit:
its row is the home row's mirror image and has not been seen. Neither score
reached 10. Each score was read on every sixth frame of the recording with
only its ones cell moved. The home score gave no wrong value and missed at
most 7 frames with the cell from 7 pixels left to 6 right of its place, the
away score at most 13 from 6 left to 8 right. A digit can thus stand 6 pixels
left to 7 right of its cell at home and 8 left to 6 right away, so the tens
cell, one pitch left of the ones, reads a digit that stands 35 to 47 pixels
left of the ones on either side.

Three choices in the layout come from this board.

- `illumination: "red"`. White reflections stand between the clock's first
  two digits and across the second, and a white line runs under the home
  score. On sampled boards the plain light read the clock's second position
  on 88% at best and took 5% for another numeral. By their red light every
  position read on every sampled board, also 2 pixels from its place.
- `clock_registration_radius: 3`. The last minute shows no lamp, a digit's
  vertical stroke passes for a colon's lamps, and the second digit's right
  stroke is 10 pixels from the colon. With a radius of 6 the reader found
  the colon on that stroke in the last minute of period 2, read every field
  6 pixels off and dropped the reads that followed: over the game each
  score was not read on 733 readings of 49,086. With 8 the away score was
  also wrong on 75, and with 16 on 207. Up to 5 it did not happen. The board
  itself stayed within 2 pixels of its place for all but 66 seconds of the
  game: 42 of them in one stretch 3 to 4 pixels away, the rest in bumps of
  up to 8.
- The place of the clock's first cell. The reflections lie beside the first
  digit's right stroke. A cell that takes them in is not dark while the
  minutes have one digit, and the clock is then unknown. A cell that stops
  short of the stroke takes a lit 1 for the second digit's glow and reads
  10:55 as 0:55. Where the colon registers, a cell reads both between 205
  and 209. The layout registers it at 208 and has it at 209 for the last
  minute, which is read where the boxes are.

Three segments of the home penalty clock never lit in the game: the upper
left of the minutes, the middle of the seconds' tens and the top of the
seconds' ones. 2:00 shows as 2:0U, 0:16 as a 0 without its upper left and a 6
without its top, and a 7 in the last position as a 1. On the frames whose
numeral lights the segment, the minutes' upper left measured lit on none of
3,063, the tens' middle on none of 3,996, and the ones' top on 2 of 6,296,
both in one bump of the camera that smears the digit. The row showed 0 to 4
in its minutes, 0 to 5 in its tens and every numeral in its ones. Every other
segment that a numeral of the game lights measured lit on all but at most 3
of its frames, on each display of the board. No numeral lit the middle of the
away score's digit, the upper left of the period's, a tens digit of either
score or the away penalty row, so nothing is known of those.

The layout names the three: `"dead_segments": ["f", "g", "a"]` on the row
`[479,16,23,39]`, `[514,16,23,39]`, `[539,16,23,39]` with the lamps
`[506,26,5,5]` and `[506,41,5,5]`. Its minutes then show 3 and 9 alike, its
tens 0 and 8, which no clock has, and its ones 1 and 7. Without the segments
named, a reader takes a numeral only from its exact strokes: boxes on the
digits read twelve values (minutes 1 to 3 with seconds 01, 04, 11 and 14) and
take x:07 for x:01 and x:17 for x:11. Of the 7,180 readings the table below
counts for this row, that gave 173 right and 85 wrong, and the layout shipped
before gave 38 right and 24 wrong. The row was lit on 7,175 readings. The
table leaves out 3 of them, for which the reference has no value, and counts
the 2 after each of the 4 times the row went dark as lit: a reading is
compared with the reference from 0.2 s before it to its own frame.

Of the 7,131 stored frames for which the reference has one value of the row,
a single read gave that value alone on 5,665, that value among two
alternatives on 1,345 and among four on 118, no value on 3, and never another
value: 7,128 in all. With the three digit boxes moved against the row's
lamps, that count stays between 7,123 and 7,128 from 2 pixels up to 3 down
and one pixel right, and falls to 7,070 one pixel left.

Every sixth frame of the recording, 49,086 boards, was read by the same
kernel and rules outside Program, one read each 100 ms. The reference is what
runs of agreeing reads of four layouts show, with the home penalty clock read
by its live segments. Of 48 boards transcribed by eye, 239 of 240 values
agreed with it, and the one that did not, a penalty digit, is the reference's
5 on an enlargement. Right, wrong, lit and not read:

| Field | Layout shipped before | This layout |
| --- | ---: | ---: |
| Game clock, minutes and seconds | 40,092 / 0 / 2,680 | 42,772 / 0 / 0 |
| Game clock, tenths | 5,813 / 0 / 347 | 6,104 / 0 / 56 |
| Home score | 49,086 / 0 / 0 | 49,086 / 0 / 0 |
| Away score | 49,086 / 0 / 0 | 49,086 / 0 / 0 |
| Period | 42,361 / 0 / 4 | 42,361 / 0 / 4 |
| Home penalty clock | 38 / 24 / 7,118 | 7,177 / 0 / 3 |
| Away penalty clock | not in the layout | never lit, never read |

The home penalty clock lit four times, each time at 2:00, which these digits
show like no other value. Its three unread readings are the first after it
lit; the reference has no value for the fourth. Its last value stayed
published for 0.2 s after each of the four times it went dark, 8 readings
that the comparison counts as lit and that the layout shipped before did not
read; beyond those it was never read while dark. 1,465 of its reads had
alternatives, and each was published as the
value the board showed. The clock was once set from 2:00 to 4:00 and counted
down from there. From 3:59 until it left 3:00, where it stood for 29 s, every
read of the row is 3 or 9 minutes: for 88 s, 879 reads had alternatives, 5
gave nothing and none gave one value. All 884 readings were published, each
chosen by the one before it.

The four period readings are the first after the display lights, which one
read cannot confirm. It lit four times: it was dark before the game and for
about a minute three times in it, and its last value was then published for up
to a second more, on 21 readings. Of the tenths not read, 19 are in the
warm-up's last minute and 4 at the start of two last minutes, where one read
in six shows a clean digit; 15 are 1.4 s of a clock standing at 33.2 while the
board sat 3 pixels from its boxes; 18 are 1.7 s of the 0.0 after the game.
Program reads every frame there. Every frame of the last minutes of periods 1
and 2 went through the same rules at Program's cadence: 2,420 readings, none
wrong against the reference and the clock not read on none.

Moved as a whole in one direction at a time, the layout still gave no wrong
value over the game up to 2 pixels left, 6 right, 4 up or 3 down. 3 pixels
left gave one, 0:55 for 10:55 in a bump; 4 down gave 13 in tenths, 5 up gave
10 and 7 right 53. Inside that range it already reads less, first in the last
minute, which has no lamp to follow. The tenths, not read on 56 readings in
place, were not read on 204 at 2 left, 412 at 3 right, 1,309 at 3 up and 143
at 3 down. At 4 right the clock in minutes and seconds was not read on 378
readings, and at 5 right on 2,680, with the home score on 1,692 and the
period on 3,034. Two directions together are worse than each: 5 right and 3
down gave 10 wrong values in tenths.

The home penalty clock follows its own colon. It was right on 7,177
readings, wrong on none and not read on 3 at every place named here, and at 4
pixels left, 5 down and 2 pixels in two directions at once. 5 pixels left
lost 668 of the 7,177 and gave none wrong.

Program read the whole recording twice on an RTX 4090, with the layout
shipped before and with this one, a reading every 100 ms: 49,130 readings
each, each compared with the reference from 0.3 s before it to 0.11 s after.

| Field | Layout shipped before | This layout |
| --- | ---: | ---: |
| Game clock, minutes and seconds | 40,833 / 0 / 1,976 | 42,809 / 0 / 0 |
| Game clock, tenths | 5,998 / 0 / 153 | 6,151 / 0 / 0 |
| Home score | 49,130 / 0 / 0 | 49,130 / 0 / 0 |
| Away score | 49,130 / 0 / 0 | 49,130 / 0 / 0 |
| Period | 42,399 / 0 / 8 | 42,399 / 0 / 8 |
| Home penalty clock | 62 / 31 / 7,097 | 7,184 / 0 / 6 |
| Away penalty clock | not in the layout | never lit, never read |

The eight period readings are the two around the first lit frame of each of
the four times it lit. The six of the home penalty clock are of that kind:
the one or two around its first lit frame, three of the four times it lit,
and one 0.2 s after it went dark, which the comparison still counts as lit.
The reference has no value where it lit the other time, 1,842 s into the
recording. It was published on 7,186 readings in four stretches. Nine of them
are its last value after the row went dark, two or three each time, which
the comparison counts as lit; beyond those it was published on none of the
41,936 readings at which the row was dark. The five other fields were
published as by the reader and the layout before this row was mapped, on
every one of the 49,130 readings.

The reference has no value for the game clock on 170 readings, 15 moments at
which a clock in tenths stops or starts, so the table counts none of them as
right or wrong. Program published a value on 169. Every frame of the board
at those moments was read by the same kernel: 166 of the values were on the
board between 0.3 s before the reading and 0.11 s after it, and three were
not. Those are 54.1, 25.4 and 33.1, each for one reading after the clock
stopped at 54.2, 25.5 and 33.2: the tenth of a second for which the count
runs on after a stop (see [What stays unknown](#what-stays-unknown)). They
come from that rule and not from the layout, and both passes outside Program
published the same three. The clock showed tenths on 6,307 readings. From
one reading to the next it stayed or fell by one or two tenths, except after
those three, where it rose by one tenth to the standing value.

At the default of one reading a second Program publishes every tenth of
these readings. Of those 4,913 none was wrong, the game clock was right on
all 4,894 the reference has a value for, the period was not read on one, and
the home penalty clock was right on 719 and not read on one. A run at that
interval over 260 s, across the end of period 1 and the start of period 2,
published 260 readings, none wrong and the game clock read on every one.
Another over the 325 s around the second penalty published 325, none wrong,
with the home penalty clock on all 308 at which its row was lit.

The left end of the board lies where this game's stitch mixes the two
cameras, whose pictures of it stand 6 pixels apart. The away score is the
right camera's at four fifths and read on every reading. The away penalty
clock would be two thirds and one third: a row lit there may not read in
this game.

The selector located the board in both `tv-14-1-p1` and `gse-16a`. In Dublin
the proposed outline scored 0.994 and covered 76% intersection over union
with the saved corners. Its top-right and bottom edges cut into the board.
Use the editable corners to check that all digits fit before mapping a layout.

In the 8K GSE stitched recording the locator scored 0.996. At 2:00, 10:00,
18:00, 30:00 and 41:40 elapsed, the board showed 8:15, 8:23, 8:31, 8:43 and
8:54. Only those time-of-day digits were lit on the sampled frames. The game
has no saved layout for that board and no game-clock value was inferred.
