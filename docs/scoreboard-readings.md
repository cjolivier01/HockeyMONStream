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

The bundled layouts are **Blaine Super Rink #1** (`blaine-super-rink-1`),
**City National** (`city-national`), **Dublin Iceland** (`dublin-iceland`),
**Eagles** (`eagles`), **Sharks Ice** (`sharks-ice`), **Sharks Ice Fremont**
(`sharks-ice-fremont`) and **Vallco** (`vallco`). Select one for recorded or
live playback in Program or in `_hockeymon/config.yaml`.

```yaml
rink:
  scoreboard:
    display: both
    readings:
      layout: city-national
      sample_ms: 100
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

Sharks Ice has two layouts, because its two arenas have boards of one family
that are not laid out alike. **Sharks Ice** is the board at Sharks Ice San
Jose, measured on `sharks-14-p1`, and **Sharks Ice Fremont** the one at Sharks
Ice Fremont, measured on `blackhawks-p3`. Both boards show Home and Guests
scores, a four-digit game clock with the period under it and two penalty clocks
at each end. Neither shows shots or penalty player numbers. Both layouts are
800 by 200 and were measured with the four corners on the outline of the
blue cabinet, so mark the corners there. In those frames the period digit
stands at (471, 115) in San Jose and at (454, 126) in Fremont, the clock's
third digit starts 69 after its second in San Jose and 64 in Fremont, and the
away score's last digit starts at 609 and at 587. A number has one display in a
layout, so one layout cannot read both boards.

Each display has one digit size and one pitch in both: four clock digits 80
high at a pitch of 48, 41 wide in San Jose and 39 in Fremont; two score digits
of 45 by 88 per side, 58 apart in San Jose and 54 in Fremont; three penalty
digits per row, 28 by 62 in San Jose and 26 by 64 in Fremont, with the second
row 114 and 113 below the first.
The colon lamps of the San Jose clock are 6 wide and its decimal lamp 9, where
the other lamps of both layouts are 7. That board's decimal lamp is dim. With
every lamp 7 wide, the two vertical strokes of the digit beside it scored as a
colon within an eighth of the lamp's own score on one frame in seven of the
last minute, and such a frame does not register. With these boxes it is one
frame in sixty-six. A 24-pixel search around the clock's lamps follows either
board, and each penalty row follows its own colon.

The two games showed every numeral in the clock's minutes, seconds and tenths
and in the seconds of a penalty row on each board, periods 1 to 3, penalty
minutes 0 to 2, and scores 0 to 5 for the home side in San Jose, 0 to 2 for
the home side and 0 to 6 for the away side in Fremont. San Jose's away score
stayed 0 for the whole game. Neither game reached a score of 10 and neither
lit a second penalty row, so no tens digit of a score and no second row has
been seen lit. The second rows are placed by the dark windows under the
first. A tens box has the size of the ones box. A score's dark window has
its ones digit at the right edge. From its left edge to the far side of that
digit it is about 90 wide in Fremont, which leaves a tens digit room no
further than about 50 to the left of the ones, and Fremont's box stands 54 to
the left. In San Jose the home score's window is about 110 wide and the away
score's about 105, so a tens digit could stand beside the ones, about 50 to
the left, or further out, as far as the window's left edge, which is 64 to 70
from the home score's ones digit by the edges taken. San Jose's box stands 58
to the left, where a 0 to a 7 pasted into the game's boards read from 50 to
67 away. A tens digit that its box does not read leaves the ones digit alone
as the score, or no score. The San Jose layout was measured on one sheet
there.
`sharks-12-1-r4` was filmed on another San Jose sheet, whose two boards look
the same in the camera's picture. With this layout Program read its clock,
scores and period, and its home penalty row once the corners fitted the
displays; the away row, at the far end of that picture, mostly did not read.
[Sharks Ice](#sharks-ice) has both checks. The other sheets have not been
filmed.
No rink has a default layout until a library assigns one: in the layout
editor, **Use as default for** the rink gives **Sharks Ice** to the
`sharks-ice` rink and **Sharks Ice Fremont** to `fremont`. A personal layout
that a library already holds under the identifier `sharks-ice` stays in the
list beside the bundled one and stays editable. [Sharks Ice](#sharks-ice) has
what the layouts read over a game.

Blaine Super Rink #1 uses the saved
four-corner selection in `naphl-jax-a`, including the **SUPER RINK** header.
It covers the scores, period, game clock and the player number and clock in each
team's first penalty row. The 4K edit in `naphl-jax-nahtv` includes both this
physical board and a stretch of NAHTV footage with a different graphic.

By default, Program shows the real inset and uses the selected rink’s layout. Without a rink assignment, readings are off. Choose **Readings off** to explicitly disable them for a game. A layout can
also be an absolute path to a custom JSON file on the processing host. The
web workspace can select installed layouts. Use the saved scoreboard corners
for the chosen source. The selector finds the board's outline, and the layout
identifies the digit and separator positions within it. In interactive NVIDIA
playback a missing selection opens the selector. A detached run or AMD Program
launch needs saved corners before it can read the board.

The default interval is one second. A 100 ms interval can follow tenths in
the last minute. The interval sets how often a reading is published. The
board itself is read more often, and the reads around a frame decide what is
published at it: see [What the reader publishes](#what-the-reader-publishes).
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
them: the corners the run starts with, and on NVIDIA the corners selected or
moved while it runs. The real inset, the layout editor's frame, the
Stitched preview and the stitched archive show the board that way too, and so
does Program wherever the board itself is in the picture. A Stitched-only run
does the same, though it reads no board. A board read from the independent
scoreboard camera is unaffected.

The stitcher takes the corners at launch. On NVIDIA the application also gives
it the corners of every selection saved during the run, a game's first one
included, and the corners a `scoreboard-perspective-polygon` command gives the
cropper. A stitcher that a seek rebuilds is given them again. A high-bit
stitch still tones the board in these cases:

- The frames already stitched when a selection is saved keep their tone. In a
  game's first run, where the selector opens on the first frame, the board
  was still toned one frame after the first reading and untoned from three
  frames after it. The first reading of such a run comes from a toned board.
- A live rotation tones the board until the rotation returns to the one the
  corners were saved for. The rotated output carries scoreboard corners of its
  own, and they come first: corners selected after a live rotation reach the
  stitcher when a seek rebuilds the pipeline or at the next Play.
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
at launch only. The streaming runner's Program also gives its stitcher the
corners the operator chooses during the run, at the first picture of a game
without corners or when the desktop asks for a selection; the pairs stitched
before the run's next turn keep their tone. The default AMD runner's Program
stitches an untoned panorama and tones only its outputs, so its reader never
sees the tone.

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

Save the layout to reuse it across games. **Use as this rink’s default** assigns
it to the selected rink. **Clear rink default** removes that assignment and keeps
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
camera, stitched video, or PNG/JPEG still and writes one JSON line per sample.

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
scripts/read_scoreboard.py program.mp4 --geometry board.json --layout "$layout" --sample-ms 1000 > readings.jsonl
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
has the value `{"display":"7:43","milliseconds":463000}`. All seven bundled layouts read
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
video stream. Each sample uses the first frame at or after a multiple of
`--sample-ms` and reports its actual elapsed presentation time, rounded down to
nanoseconds. A gap skips expired sample times. Missing or decreasing timestamps
fail the command. A still has `time_ns: null`. A separate camera chapter has
its own time origin. Account for chapter durations and the configured
[start offset](scoreboard-camera.md) when aligning that timeline to game video.
Check the exit status when consuming JSONL. Lines emitted before a decode
failure describe only that prefix.

## What the reader publishes

One frame is not enough to trust. A digit that changes shows its old strokes
with its new ones for about five frames, so 7 to 6 looks like 8, and 5 to 4 and
4 to 3 look like 9. A bumped camera smears the board. The reader therefore
reads the board more often than it publishes, and publishes what its reads
agree on. Program's reader and `hstream-read-scoreboard` on a video follow the
same rules. A still is read once and published as it reads.

### When it reads

The reader reads a frame every 100 ms, counted from its first frame. While the
game clock shows tenths, or 1:01 or less, it reads every frame. It goes on
doing so for two seconds after the last such read, unless a read shows the
clock above 1:01. It also reads every frame at which a reading is due.

`sample_ms`, or `--sample-ms` offline, only sets when a reading is published:
at the first frame, and then at the first frame at or after each multiple of
the interval from there. A start, a seek, a change of corners and a timestamp
that goes back each begin again with a first frame. Reading a long recording
offline therefore takes longer than its number of samples suggests.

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
    only while the board is read as showing it.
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
  saved boxes.

Frames more than 260 ms apart confirm no number, and frames more than 460 ms
apart no clock. A recording at three frames a second gives only its clocks in
minutes and seconds after what its first frame read, and one at two frames a
second nothing.

Limits remain for a clock in tenths. For a tenth of a second after it stops,
the reading is one tenth lower than the board: the count runs on until the
reads show that the clock stands. That takes every read of the standing value
there to succeed. When one gives no value, the stop shows only after 14 reads
in a row, about a quarter of a second, and the reading gets three tenths low;
each further read without a value adds up to 0.22 s and two tenths. A value
that ends in 8 takes a quarter of a second whatever its reads, and up to
three tenths. A standing clock that one read shows one or two tenths low is
taken to have started: the reading falls for 0.22 s, to four tenths below the
board. And for the first half second after the clock starts again, the
reading can follow a tenth of a second late.

The reader reports what the board showed and does not infer goal or penalty
events. A wrong value that two reads agree on is published.

## Set up another board

Eagles and City National read home and away scores and shots, period, game clock, and two penalty rows per side. Dublin Iceland reads scores, period, game clock and a home penalty clock.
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
6. Run `--inspect` **with** the layout. The PNG contains the clean board, an
   annotated copy with the sampled cells, and a field legend. Verify a running
   and stopped clock, both teams, and populated and dark penalty rows.

For each read, the reader rectifies the board, measures the bright strokes and
dark gaps, and accepts an exact seven-segment pattern with sufficient contrast.
An invalid time, a lone colon, or competing interpretations give a null.
A still stands alone. On a video the reads around a frame decide
[what is published](#what-the-reader-publishes). An LED exposure that drops an entire segment can form
a different legal digit. Glare, blur, compression and a loosely fitted layout
can produce missed or incorrect readings. The tool reports observations and
does not infer goal or penalty events.

The native profile parser accepts JSON up to 64 KiB, up to 64 fields and 512
distinct boxes on a board up to 4096 pixels per side. A box that a row with a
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
and `//src/libs/scoreboard:reading_filter_test` replay the same 15 recorded
sequences of reads in `src/libs/scoreboard/testdata/reading_filter` and hold
the same case for each rule above. `reading_gpu_test` also runs the kernel by
itself for the registration flag, boxes at the board's edges and red boards.

The offline reference and the GPU reader resample a digit differently, so a
position's brightness can differ by one between them, and now and then a
digit at a threshold reads in one and not in the other: one field on one board
in each of two generated suites of 696 and 632 boards, one field on one of
1,200 real Vallco boards and none on 76 real Dublin boards. A separator lamp
whose contrast falls between 27.5 and 28 is lit for the GPU reader and dark
for the offline one, because the kernel rounds each pixel's contrast to a
whole number before it compares with 28.

### Vallco

`blackhawks-e1` is 94 minutes at the arena, filmed in 10 bits at 59.94 frames a
second. Program read its first 5,640 s, of 5,648, on an RTX 5090 with a reading
every 100 ms. Each of the 56,400 readings was compared with what the board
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

At the default of one reading a second Program publishes every tenth of these
readings. A run at that interval, made before the filter's last two rules,
published 5,641 readings, each the one the 100 ms run of the same build
published at that frame. Of the 5,640 such readings here, none was wrong. The
clock was not read on 1 of them and a penalty row on 1.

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

### Sharks Ice

`sharks-14-p1` is 87 minutes at Sharks Ice San Jose and `blackhawks-p3` 91
minutes at Sharks Ice Fremont, both filmed in 10 bits at 59.94 frames a second.
Every sixth frame of each was read by the reader's kernel and rules outside
Program, one read each 100 ms, with the corners on the board's outline: 52,083
readings in San Jose and 54,369 in Fremont. Each was compared with what the
board showed from 0.2 s before it to itself. That reference is the runs of
reads that agree, with a detector of lit displays that reads no digit. Forty
board pictures of each game, read by eye, agreed with it on 239 of 239 legible
values in San Jose and on 238 of 240 in Fremont, where the other two are
tenths digits caught while they changed.

| Field | San Jose: right | Wrong | Lit and not read | Fremont: right | Wrong | Lit and not read |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Game clock, minutes and seconds | 47,050 | 0 | 0 | 48,220 | 0 | 0 |
| Game clock, tenths | 4,408 | 0 | 89 | 5,994 | 0 | 2 |
| Home score | 52,083 | 0 | 0 | 54,218 | 0 | 0 |
| Away score | 52,083 | 0 | 0 | 54,218 | 0 | 0 |
| Period | 48,679 | 0 | 3 | 48,798 | 0 | 4 |
| Home penalty clock 1 | 7,819 | 0 | 78 | 539 | 0 | 1 |
| Away penalty clock 1 | 3,639 | 0 | 2 | 7,080 | 0 | 2 |

The rows do not add up to the readings. The reference has no value for the
clock on 536 readings in San Jose and 153 in Fremont, a penalty row is dark
for most of a game and the period between periods, and for the last 15 s of
the recording the Fremont board showed its clock alone, at 11:59, with the
scores and the period dark. No dark display was read as lit. A number stays
published for up to a second after its display goes dark, which is the
filter's hold and not a read: 13 readings of the period in San Jose and 28 in
Fremont, and 7 of each score when Fremont's scores went dark. No second
penalty row lit in either game.

Of San Jose's 89 unread readings in tenths, 27 were reads that gave no value
and 8 that gave another value. The other 54 read the right value, and the
model of a clock in tenths did not publish them: it runs on three values that
agree, and at one read each 100 ms a value gets one read where Program takes
six in the last minute, so one failed read stops it for several readings.
Fremont's two unread readings in tenths are the same thing, two in a row after
one read without a value. Of the 78 unread readings of San Jose's home penalty
row, 61 gave no value, in 23 runs of at most 1.9 s. Its digits are about 17 by
39 camera pixels. Size alone does not explain it: Fremont's home penalty
digits are about 15 by 37 and read on 539 of 540. The other twelve unread
readings of the two games are single readings as a display lit.

Neither camera held still. Over the game the clock's lamps put the San Jose
board up to 12 pixels from the boxes, and more than 3 pixels on one reading in
four; the Fremont board up to 6 pixels, and more than 3 on one reading in
twenty.

Program itself read both recordings from start to end on an RTX 4090 with a
reading every 100 ms, 52,134 readings in San Jose and 54,422 in Fremont. Each
reading was compared with what the board showed from 0.3 s before it to 0.11 s
after. Program's time and the reference's are one clock in both games: on
the game clock's ticks that both saw, 2,484 in San Jose and 2,801 in Fremont,
the reference, which holds every sixth frame, was never more than five frames
later than Program. `sharks-14-p1`'s saved state is in the older flat game
layout, which Program no longer reads, so Program read a private copy
calibrated from scratch, with the outline's corners carried over from the
saved panorama through the camera's pixels.

| Field | San Jose: right | Wrong | Lit and not read | Fremont: right | Wrong | Lit and not read |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Game clock, minutes and seconds | 47,092 | 0 | 0 | 48,262 | 0 | 0 |
| Game clock, tenths | 4,468 | 0 | 0 | 5,992 | 0 | 0 |
| Home score | 52,134 | 0 | 0 | 54,273 | 0 | 0 |
| Away score | 52,134 | 0 | 0 | 54,273 | 0 | 0 |
| Period | 48,727 | 0 | 5 | 48,849 | 0 | 6 |
| Home penalty clock 1 | 7,645 | 0 | 263 | 539 | 0 | 3 |
| Away penalty clock 1 | 3,628 | 0 | 19 | 7,088 | 0 | 4 |

No dark display was read as lit and no second row was read. Program reads
every frame of the last minute, and the clock in tenths was right on each of
its readings. The reference has no value for the clock on 574 readings in San
Jose and 168 in Fremont. A number stayed published after its display went
dark on 15 readings of the period in San Jose, and in Fremont on 27 of the
period and 7 of each score. The 263 unread readings of San Jose's home
penalty row are in 58 runs of at most 2.4 s, 142 of them during one penalty.
The other unread readings of both games are in runs of at most 0.8 s.

San Jose's run read the file as it was before its tens boxes moved, 54 to the
left of the ones. The two files differ in those two boxes alone. At the
default of one reading a second, with the file as it is now, Program read
600 s of the San Jose recording from 3,280 s: on its 600 readings both scores
were right every time, the clock on the 571 for which the reference has a
value, the period on 536 of 537 and the home penalty row on 50 of 52, with no
wrong value and no dark display read as lit. On the 239 frames that this run
and the whole-game run both read, the two published the same values.

No tens digit of a score was lit in either game, so San Jose's tens boxes were
placed by digits that were made. Lit digits were pasted into 24 boards of
`sharks-14-p1` for each score, 44 to 72 to the left of the ones digit, and the
boards read by the kernel with the tens box 54 to 62 to the left: three
examples of each numeral, the home score's own digits for 0 to 5, 6 to 9 put
together from those, and the clock's digits enlarged to the score's size. With
the box 58 to the left, every paste of a 0 to a 7 from the score's digits, its
own or put together, was right from 48 to 67, and every one enlarged from the
clock from 50 to 69: at 48 and 49 the clock's 1 read as the ones digit alone
on all but 5 of its 288 pastes. So a 0 to a 7 of any of the three kinds was
right from 50 to 67. The test took the places a tens digit could stand as 50,
62 and 67, and every enlarged clock digit was right at the three. An 8 or a 9
made from the score's digits was right at 50, unread on two pastes in three at
62 and not right at 67, where a third of the 8s read as 3. No box from 54 to
62 read every numeral of every kind at all three places.

Two of those three places are the home window's, and the further one is known
only within a few pixels. Beside the ones, a tens digit stands about 50 to the
left. One whose lit columns begin at the window's left edge stands 64 to 70 to
the left, by the edges taken for the window and for the lit digit. One that
keeps the distance from the left edge that the ones digit keeps from the right
edge stands in that range too, 64 to 68 by the edges taken, because the ones
digit ends at the right edge: in the rows where its stroke beside that edge is
dark, the lower rows of a 2 and the upper rows of a 5, the digit's last lit
column on the median board is within a pixel of the window's edge by luminance
and two to three pixels inside it by the brightest channel. The 62 lies
between the two places. The box at 58 read a 0 to a 7 of the score's digits up
to 67. At 68 one example in three of its 0, of its 1 and of the made 7 read as
the ones digit alone, and at 69 seven pastes in ten were not right, so a tens
digit that begins at the window's edge can stand beyond what the box reads.
The away window's left edge is 60 to 64 from its ones digit.

With the box at 54 a 0 to a 7 of the score's digits read from 46 to 63 and
one of any kind from 49. Every sixth frame of the game, read again with the
boxes at 58, gave the 52,083 rows of the scan above field for field, and both
tens cells were blank on every board. In Fremont the box at 54 read a pasted
0 to 7 of the score's digits from 45 to 63 and one of any kind from 47, and
the window leaves a tens digit room no further than about 50 to the left.

`sharks-12-1-r4` is a game on another sheet of Sharks Ice San Jose, filmed by
other cameras, 8K at 30 frames a second in 8 bits, its board about 500 camera
pixels wide against 550 in `sharks-14-p1`. Its calibration fails with the
default settings, as its saved state records. A private copy calibrated with
the input lens held fixed (`stitching.input_lens.optimization=fixed`), and
Program read it from 480 to 720 s, a stretch in which both first penalty rows
are lit, with a reading every 100 ms. That game has no reference scan: a
penalty clock was compared with the game clock, which it follows, and a row
counted as lit where the kernel found both of its lamps.

With the corners marked on the cabinet's outline in the camera's picture and
carried into the panorama, the clock, both scores and the period had a value
on all 2,400 readings: 0, 1 and period 1 throughout, as the camera's picture
at 600 s shows them, and a clock that never went up. The home penalty row
read on none of the 1,530 readings on which it was lit, and the away row
right on 319, wrong on 17 and not at all on 1,092. The home row stood 21
pixels from where the clock's lamps put it, and a row looks for its colon
within 8. That was the corners. With the corners fitted so that the clock,
the home score and both rows fall where the layout has them, the home end's
two 13 panorama pixels further in and the bottom right one 6 lower, Program
read the home row right on all 1,530 readings on which it was lit. These
counts are of the readings on which a row was lit throughout, 1,530 of the
home row and 1,428 of the away row. While a row lit or went dark, the second
run read the home row on 6 of 8 readings and the first run the away row on
one of 4, all right. The
outline does not give those corners in that picture. The first marks at the
home end were on a dark support that hangs beside the cabinet, 8 camera
pixels outside its edge at the top, and corners marked again by eye on the
cabinet's own edge, each within 6 pixels of the fitted one, read neither row
with the kernel on the same frames. The board is 600 pixels wide in the
panorama and seen at an angle, so a few pixels at one corner move the home
end by more than a row's search.

The away row mostly did not read with either set of corners, and that is
the picture. It is the far end of that board, its digits about 16 camera
pixels wide, and their lit strokes run together. Fremont's home penalty
digits are no wider and read. With the fitted corners its
lamps were found and its boxes stood on its digits, and it read on 127 of
the 1,428 readings on which it was lit, 94 right and 33 wrong, with the 8 or
9 of its last digit read as 2 or 3. A check without Program over the whole
game, one frame every 10 s of one camera rectified in the camera's own
picture and read once each by the kernel, read the clock on 411 of 414
frames, the home score on 411 and the away score on 408, as 0, 1, 2 and 0,
1, 2, 3, 4 in order, and the period on 402. Thirty-four of those boards were
checked by eye, and every value read was right.

### Dublin Iceland and GSE footage

The selector located the board in both `tv-14-1-p1` and `gse-16a`. In Dublin
the proposed outline scored 0.994 and covered 76% intersection over union
with the saved corners. Its top-right and bottom edges cut into the board.
At the calibration frame, the proposal read only the away score. The saved
corners read home 9, away 0, period 3 and 0.0. Use the editable corners to
check that all digits fit before mapping a layout.

Four Dublin Program frames were set aside while fitting the layout. All 16
visible scores, periods and game clocks matched independent visual readings.

| Video time | Home | Away | Period | Game clock |
| --- | ---: | ---: | ---: | ---: |
| 2:00 | 0 | 0 | 1 | 14:37 |
| 10:00 | 1 | 0 | 1 | 8:51 |
| 18:00 | 2 | 0 | 1 | 3:13 |
| 30:00 | 3 | 0 | 2 | 13:23 |

At 24:00 a calibration frame read 13.6 and a home penalty at 0:34.
Other lit penalty clocks returned null, including the frame at 40:30. Shots
and penalty player numbers are absent from this layout.

In the 8K GSE stitched recording the locator scored 0.996. At 2:00, 10:00,
18:00, 30:00 and 41:40 elapsed, the board showed 8:15, 8:23, 8:31, 8:43 and
8:54. Only those time-of-day digits were lit on the sampled frames. The game
has no saved layout for that board and no game-clock value was inferred.
