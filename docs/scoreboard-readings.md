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

With **Generated graphic** or **Real board and graphic** selected, choose
**Teams…** to set the Home and Away labels. Use **Add team…** to save a name,
text color and optional PNG or JPEG logo to your team list. The logo is
normalized to at most 128 by 128 pixels and appears immediately left of the
team name on the generated scoreboard. **Remove logo** clears it from the entry.
The desktop keeps that list in `scoreboard-teams.json` beside `defaults.yaml`
in its user configuration directory. Choose an entry under **Saved team** to
rename it or change its color or logo with **Edit team…**, or remove the entry
with **Delete team…** after confirmation. These catalog changes save
immediately, even if you cancel the outer dialog, and do not change team
snapshots already saved in games or Defaults. You can reuse a saved team on
either side in another game. Confirm the matchup for the next Play, or choose
**Save Preset** to keep it with this game. A changed side saves its name, color
and logo together, not a link to the team list. The sides inherit independently:
saving a new Home team leaves Away following the account's Defaults if the
game hasn't overridden Away. In **Defaults**, selecting the generic choice
removes that side's override. The shipped labels are `HOME` and `AWAY`. The
reading records continue to identify fields by side (`home_score`, `away_score`).

A desktop **Save job script** for either graphic display freezes the display,
both team labels and colors, and the selected layout reference. For an account
rink assignment to Eagles, the script asks for `eagles` from the execution
host's installation, not the exporter's file. If the game sets
`rink.scoreboard.readings.catalog`, the script instead keeps `@rink` so the
runner uses the game's assignment. A null or invalid game catalog does not
fall back to the account. A personal `managed:<id>` still needs
that layout in the effective catalog: the game's, the job's user-config
snapshot, or the execution account's for a standalone script with no game
catalog. A custom JSON file must remain
readable at the same absolute path on the execution host. The script does
not copy layout files or catalogs.

**Readings per second**, beside the layout, is how many readings a second the
next Play publishes for the generated graphic and the reading records. It
goes from 1 to the frame rate Program plays the selected recording at, rounded
up: 59.94 frames a second give 60, and a pair filmed at two rates plays at the
slower camera's. The desktop reads that rate from the header of each camera's
first chapter. Until it has it, and for a live source or recordings that give
none, the control goes up to 1000, the reader's own limit: a run publishes no
more than one reading a frame, whatever it is asked for. A game whose only
recording is a `stitched_output-with-audio.mp4` found in its folder keeps 1
to 1000 as well: that file is no camera's recording, and the desktop reads
its header only where `game.videos` names it. A value saved above
the frame rate stays as saved. **Reset Controls** puts in the account's
number, or the baseline's 3, as a change: it comes down to the control's
range, Play uses the number shown and Save Preset keeps it. The display, the
layout, the position, the scale and the flips do the same: after Reset
Controls each shows the account's value, or the baseline's, and Play, an
exported job and Save Preset use what is shown. **Keep timeline** does so
too, for a Play that writes an archive. A position picked by hand is
saved at once, as before. A saved number
the reader would refuse, such as 0 or 1001, does not load: the desktop names
the key and the range and holds Save Preset and Play until `config.yaml` is
corrected and the game loaded again. The account's defaults
(`~/.config/hstream-ui/defaults.yaml`) are read when the desktop starts: such
a number there stops it with that message.
The number does not change how often the board itself is read: see
[When it reads](#when-it-reads).

The bundled layouts are **All Seasons Red** (`all-seasons-red`), **Blaine
Super Rink #1** (`blaine-super-rink-1`), **City National** (`city-national`),
**Dublin Iceland** (`dublin-iceland`), **Eagles** (`eagles`), **Sharks Ice**
(`sharks-ice`), **Sharks Ice Fremont** (`sharks-ice-fremont`) and **Vallco**
(`vallco`). Select one for recorded or live playback in Program or in
`_hockeymon/config.yaml`.

```yaml
rink:
  scoreboard:
    display: both
    teams:
      home: {name: "Falcons", color: "#FFC857"}
      away: {name: "Ice Bears", color: "#8FDEFF"}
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

All Seasons Red was measured on `ccmwi-littleton-hawks-1`, whose scoresheet
names the rink so. Its layout covers the scores, period, game clock and the
away penalty clock of a board of red LEDs behind a black screen, read by their
red light. Each display has one digit size and one pitch: four clock digits of
30 by 66 at a pitch of 38, with the colon between the second and the third and
the decimal point under the colon; two score digits of 33 by 65 per side, 47
apart; a period digit of 26 by 50; three penalty digits of 21 by 48, the two
of the seconds 25 apart and the minutes 40 left of the first. Three segments
of that board light weakly: the top of the home score's digit and the upper
left of the away score's at about half the brightness of the others, which is
where the reader decides between lit and unlit, and the upper right of the
clock's second digit at about 0.3 of it, which reads as unlit. The layout
names them dead, so each of those digits is read by its other segments, and a
reading is missing where two numerals then look alike: the home score at 1 and
7, the away score at 3 and 9, the clock in tenths while its seconds end in 5,
6, 8 or 9, and the clock in minutes until it has counted down from a value
that is one numeral, which 15:00 is not. The board has a penalty clock on the
home side too. It is not in the layout: in that recording the board's screen
shows as stripes across it, and it did not read. A 10-pixel search around the
clock's lamps follows the board, which swayed 7 pixels either way there. Mark
the corners on the cabinet's outer edge. [All Seasons Red](#all-seasons-red)
has the layout's choices and what it reads over the game.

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
of 45 by 88 per side, 58 apart in San Jose and 47 in Fremont; three penalty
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
digit it is about 90 wide in Fremont, and a lit digit there is 43 wide. That
leaves a tens digit room from 44 to the left of the ones, against the ones
digit, to 49, at the window's left edge. Fremont's box stands 47 to the left,
where every numeral pasted into the game's boards read from 44 to 50 away.
In San Jose the home score's window is about 110 wide and the away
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
publishes: a whole number from 1 to 1000. The default is 3. Ten a second
follow the tenths of the last minute, and a number at or above the
recording's frame rate publishes at every frame of a recording whose frame
times are exact: [When it reads](#when-it-reads) has the rule. The number
does not change how often the board is read, and the reads around a frame
decide what is published at it: see
[What the reader publishes](#what-the-reader-publishes).
Readings are kept in memory for the generated graphic. Logging them is off by
default. For debugging, set `rink.scoreboard.readings.log: true`, or pass
`--options=rink.scoreboard.readings.log=true`. Program then emits one line on
each due frame beginning with `HSTREAM_SCOREBOARD_READING ` followed by one
JSON object. This switch changes only logging, not recognition or publication.
Its `time_ns`
is the game presentation time of that frame, including the recording start/seek
position for files and running presentation time for live games. The generated
graphic holds the published display until the next reading. A number that
stops reading keeps its value for up to a second, and a clock in minutes and
seconds for a quarter of a second. A clock in tenths counts on, or stands, for
half a second. The field is then cleared. A seek or selection change clears
the previous observation.
A displayed zero stays zero. An unavailable value appears as a dash.
A Stop ends the reading. It ends an open selection through the cropper
(`cancel-pending-work`), and the cropper reads no board after that: the frames
the run still completes publish no reading. With a reading due at every pair,
the last five pairs of a stopped run on an RX 9060 XT had none.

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
rebuilds is given its output epoch and then its corners again.

The stitcher has the corners later than the cropper, and some corners it is
never given. So each stitched frame says what was done to it: whether the
stitcher toned it, and inside which corners it did not. The cropper gives its
reader a frame that was not toned, which is every frame of an 8-bit stitch
and of a high-bit one whose shadow lift and exposure are both zero, and a
toned frame whose untoned corners are the reader's, to a hundredth of a
pixel. Any other frame is toned where the reader would sample it. The cropper
passes it over and the reader forgets what it had: no reading is published
and the generated graphic goes, until the first frame the reader is given,
which publishes what it read. Program prints `Scoreboard readings wait for a
frame the stitcher left untoned at their corners` when that begins and
`Scoreboard readings resume after N frames the stitcher toned at their
corners` when the reader reads again. No reading comes from a board the
stitcher toned.

A high-bit stitch still tones the board in these cases, and the reader waits
through each:

- The frames already stitched when a selection is saved keep their tone: the
  picture the selector held, and the frames stitched before the run handed
  the corners to its stitcher. They are not read. In a game's first run on an
  RX 9060 XT the reader passed over one frame, and the first reading came
  from the frame behind the selector's picture.
- A rotation during Play, the desktop's Rotation control on NVIDIA and on the
  AMD streaming runner, retires the corners with the output the run leaves.
  The turned output's frames carry scoreboard corners of their own, none, and
  a frame's own corners come first: the stitcher tones the turned output
  whole. The cropper drops its corners at the turned output's first frame and
  the reader stops there. No reading is published and the generated graphic
  goes, until **Select scoreboard** chooses corners on the turned output. The
  frames of the output the run leaves are read to the last, untoned.
- Corners chosen on a turned output: the picture the selector held was
  stitched before they were chosen and is toned whole. It is not read. Before
  the cropper kept such frames from its reader that one reading could be
  wrong: on the RX 9060 XT it gave 4:23 where the board showed 4:28. The run
  gives the corners to its stitcher twice: as corners, and with the turned
  output's epoch again, as that epoch's own, because a frame's own corners
  come first. The epoch keeps its rotation and its authorization, so no mask
  is made. The stitcher leaves the corners untoned from its next frame, and
  the cropper takes them once more at the first frame that names them, where
  the reader reads again. On the RX 9060 XT it had passed over two or three
  frames by then, and on an RTX 5090 three. A Play at another rotation drops
  the turned output's mask and corners and asks again.
- A turn back to the rotation the corners were saved for brings them with it
  only while the turned output's mask is not yet published: the frames that
  follow carry those corners, and the board is read and untoned as before (by
  the code; not run with a reader). After that publication the game has no
  corners to bring, and the turn back is a rotation like any other.
- Corners the cropper takes from the saved configuration by itself, after a
  first selection was cancelled, reach the stitcher at the next Play. Until
  then the stitcher tones the board, and a run whose tone is not neutral
  publishes no reading from those corners. **Select scoreboard** gives the
  stitcher the corners it saves, in the same run.
- A run with no layout in use tones the board, the frame the layout editor
  takes from that run included. A first layout drawn on a playing game's
  frame is therefore drawn on a toned board and read afterwards from an
  untoned one. The digits are in the same places on both; only their tones
  differ. With playback stopped the editor's frame is the one kept for
  rink-mask calibration, or comes from the recordings, and neither is toned.

On NVIDIA a seek rebuilds the pipeline where it has a private browser
preview, legacy source windows or standalone audio; other seeks keep the
stitcher. The application records what it gave the cropper and the stitcher
and gives it to the rebuilt ones. The stitcher takes corners for the
rotation it has when it is given them, and a rebuilt one starts at the
launch's, so it is given its output epoch first and its corners after it. An
epoch that carries scoreboard corners of its own puts them on record in place
of the corners recorded before: none for an output the run has turned to, the
completed output's for a turn back to it. A graph rebuilt on a turned output,
after that output's own angle was sent again, is therefore given the corners
chosen on that output and none of an output the run has left
(`pipeline_scoreboard_corners_test`; no seek was run on a pipeline). Where
the two elements still disagree, the reader waits and publishes nothing.

On AMD, Stitched playback and the streaming runner's Program always stitch in
high bit depth and follow the same rule. Stitched playback takes the corners
at launch only, and a rotation during it tones the turned picture whole. The
streaming runner's Program also gives its stitcher the corners the operator
chooses during the run, at the first picture of a game without corners or
when the desktop asks for a selection; the pairs stitched before the run's
next turn keep their tone and are not read. It gives the stitcher what a
selection saved before it gives it another output, so corners chosen just
ahead of a rotation hold for the frames still stitched of the output they
were chosen on. The default AMD runner's Program stitches an untoned panorama
and tones only its outputs, so its reader never sees the tone, and it has no
rotation during Play.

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

**Save and select** applies the saved boxes to this playback. Program uses the
new layout on its first processed frame after the pause. A game you paused
yourself waits for **Resume**. The layout changes where Program reads the board,
and the current display mode still controls which scoreboard it draws.
Seeking keeps the selected layout and any alignment saved during a later
review of the scoreboard corners.
When a recorded timeline spans a change of layout name, its header says
`multiple_layouts: true` and each reading carries the layout that produced it.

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
supplies the overlap. The other camera fills the uncovered area. Program
reads the stitched picture, which blends the two cameras where they overlap:
there the digits of the stopped frame can stand several pixels from where
Program has them (5 to 7 on a Dublin Iceland game), so check a layout made on
a stopped game during playback.
Editing leaves the game's calibration files intact. A stopped independent camera
uses its saved preview time for recordings or captures its current live frame.
Import upright board images to check other scores, lit penalties, or tenths.

For a crop with extra space or an off-center board, choose **Align all boxes for this game**.
Drag inside the yellow outline to move every digit and separator. Drag a corner to scale both axes
or an edge to scale one. **Save game alignment** stores the outline with this game and layout.
The catalog still holds the original boxes. **Reset alignment** followed by Save restores them.
When you next save four scoreboard corners with an alignment in use, the editor opens on that
new crop. **Use alignment and continue** accepts the corners and alignment together. Cancel
returns to the corners. The standalone browser corner picker offers the same review. A saved
reset also clears the automatic review for that layout.

Click a box on the preview to see its field, format, box type and number.
The selectors follow your click. Selecting a field or box in the controls
also highlights it on the board. Click again to cycle through overlapping boxes.
Use **Maximize window** for more room. Zoom with the wheel over the image or
the zoom buttons. Choose **Pan** and drag, or drag with the middle button.
**Fit** restores the whole image.

Clone a bundled layout to edit it. The editor starts with the chosen field
and format. Turn on **Show boxes from all fields and formats** to work across them. For instance, select **Game clock** and **ss.t**
to edit seconds and tenths. Select **mm:ss** to edit minutes and seconds. Drag a box to move it, drag a handle to resize
it, or use the coordinate controls. Delete removes the selected box.

Drag from empty space across the boxes you want, then drag any highlighted box
to move the group. The group stops at the board edge and keeps its spacing.
To map a new digit, choose its field, format and box type, then click **Add box**
and drag. Shift-drag also draws a box, including over an existing one. Map whole digits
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
The web library belongs to the signed-in account. A submitted workflow captures
the personal layout catalog in its settings snapshot; a standalone desktop job
script carries only the selected reference, as described above. Moving a camera
changes the four corners in that game’s calibration. The layout keeps its boxes
in upright board coordinates.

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
has the value `{"display":"7:43","milliseconds":463000}`. All eight bundled layouts read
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
clock above 1:01. The game clock alone switches this. Another clock that
shows tenths, as a penalty clock can, is read every 100 ms while the game
clock is above 1:01, and a reading published between two of its reads can be
one tenth lower than the board. No bundled layout has such a clock.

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
and a timestamp that goes back each begin again with a first frame. So does,
in Program, a frame the cropper keeps from the reader because the stitcher
toned it at the reader's corners: the frame read after it is a first frame.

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
  - The model lasts half a second past the last read that kept it. A read of
    the value it shows keeps it. A model that runs is also kept by any read
    in tenths, whatever it shows, while three other values read in the last
    0.7 s still agree on where their tenths ran out. A clock that stops is
    therefore counted on, for up to a second, where its reads do not show
    the stop (see [What stays unknown](#what-stays-unknown)). After the
    model the clock is unknown until the reads give a new one. `0.0` is
    published only while the board is read as showing it. The model's clock
    is published as the filter spells it, so a leading zero the board lights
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
- a number, and a clock in tenths, whose reads have alternatives, once the
  value read before them has run out: a second for a number, half a second
  for a clock in tenths.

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
until up to 0.44 s after the stop, and each further read without a value adds
up to 0.23 s and two or three tenths. A value that ends in 8 takes a quarter
of a second and three tenths while every read succeeds. After one read
without a value there, the stop shows only when the reads have agreed in a
row over 440 ms, 28 reads later: the reading gets five to seven tenths low,
or eight when the clock had run for several seconds before it stopped, and is
wrong until up to 0.82 s after the stop. The count ends by itself where the
reads go on not showing the stop: the clock is counted down until up to
0.97 s after it stopped, to nine tenths below the board, and is unknown from
then until they show it. That takes at least four reads without a value, or
two on a value that ends in 8. A standing clock that one read shows one to
three tenths low is taken to have started: the reading falls for 0.23 s, to
as much as five tenths below the board, and from a standing value that ends
in 8 for 0.47 s, to as much as seven. And for the first half second after the
clock starts again, the reading can follow a tenth of a second late.

A digit with dead segments has limits of its own. A value that two numerals
share is read only on a clock in minutes and seconds, as the continuation of
a value read before. When its reads stop for more than 460 ms, the clock
stays unknown until it shows a value that only one numeral gives. Two
alternatives one second apart both continue the clock, so neither counts: on
a seconds digit without its lower left stroke, which shows 5 as 6 and 8 as 9,
x:x6 is published for a quarter of a second as the second after x:x7, and the
clock is then unknown until x:x4. A number and a clock in tenths take nothing
from a read with alternatives. A number that comes to show a value two
numerals share keeps the value read before it for the second any number is
kept, and is then unknown for as long as it shows that value. The same goes
for a first digit that was unlit and lights as a numeral which shows like 0.
On a tens digit without its middle bar, 85 after 5 reads as 5 or 85: the 5
is published for up to a second more and the number is then unknown. On a
clock, 85:23 after 5:23 is 5:23 for up to a quarter of a second more and
then unknown.

A clock that changes to a value which shows like the one it left, or like
the second after that, is not seen to change. Its reads continue the old
clock, and that is what is published until the value changes again. The clock
can be set by hand, or its row can pass to another penalty. Where 7 shows as
1, a clock set from 1:18 to 1:11 reads 1:17, one set from 1:17 to 1:11 stays
1:17, and a row that passes from a penalty at 0:27 to one with 0:21 left
shows 0:27 until 0:20.

These rules take a clock to count down. A clock that counts up moves to such
a value by itself wherever a digit shows a numeral like the one two below it:
without its upper right stroke 8 shows like 6 and 9 like 5, and 1:27, 1:28,
1:29 is published as 1:27, 1:26, 1:25.

The reader reports what the board showed and does not infer goal or penalty
events. A wrong value that two reads agree on is published. What happened in
the game is read afterwards, from all of a run's readings: see the next
section.

## Keep the readings: the scoreboard timeline

A playback keeps the readings it publishes. **Keep timeline** in the Program
scoreboard row is `rink.scoreboard.readings.record`, which the baseline has
on: uncheck it, or set the key to `false`, and the next playback keeps none.
The control is enabled where the layout choice is and an archive output is
enabled. With every archive off it is disabled, keeps its state and says what
to enable, and the next playback keeps no timeline. A run that ends well
writes the readings as one file: a header line, then one line for each
reading, as above. A run that reads no board, with no layout in use, keeps
nothing and writes no file, whatever the key says.

```json
{"schema":"hstream-scoreboard-timeline-v1","game_id":"game-42","start_time_ms":372000}
```

`start_time_ms` is the run's playback start, the same number its archives'
sidecars carry. A reading's `time_ns` is game time, the position in the
synchronized recording, whatever the playback start was.

A managed run publishes the file with its archives as
`<game-id>_scoreboard-N.jsonl`, under their number. An exported job is a
managed run, and so is a desktop Play that writes an archive. The desktop asks
no other Play for a timeline, also where that Play records telemetry:
Highlights reads a timeline with the archive of its run and takes no other
run's, so a timeline without an archive of its number would go unused. A
direct `hstream-cli` run leaves it in its working output under the first free
number. A run that is interrupted or fails writes none, as it publishes no
archive. The desktop's Stop ends a playing run well, so its timeline is
written; a Stop during a start, a calibration or a seek's rebuild interrupts
the run. A run in which the reader published nothing writes none either. A
timeline that was asked for and cannot be written, or cannot be registered for
publication, is the run's failure, as a telemetry database that cannot be
written is: the run ends with the reason and publishes nothing, like any run
that fails (`LIFECYCLE.md`).

The scoreboard observer posts each reading through the play cropper on the pipeline's bus. The application
takes it there, on the thread that posts it, and keeps it in memory: no frame
waits for a disk, a reading posted while the run stops is kept, and a seek
that rebuilds the graph loses none. At one reading a second, an hour and a
half of game is 5,640 lines and 1.8 MB; at the baseline's three it is three
times that.
`rink.scoreboard.readings.record_max_bytes` bounds the file a run writes, its
header included; readings past it are dropped, and the run says how many when
it ends. The baseline's 64 MiB is the most the key can be, and the most a
reader reads, so a reader takes any file a run wrote. A line is at most
65,536 bytes, for a run and for a reader alike.

The AMD launcher keeps no timeline, on either of its runners, and says so in
every launch that reads a board with the key on, as the baseline has it.
With the key on it also warns when recording an archive with the layout
editor available, even if the first layout is selected during playback. That
half is the one application's, which keeps the timeline on AMD since unit 26
of `docs/gpu-backend-one-application-plan.md`; the plan has its row at the
cutover's gate.

### What the timeline says happened

`hstream-game-events GAME_scoreboard-N.jsonl` prints one JSON line for each
goal and each penalty and two for each period, its start and its end, in the
order of the game, and then one for each stretch of play. It reads the file
and the baseline and no video, so it runs in milliseconds and can be run again
when a rule changes. It is a tool of the source tree, which the packages do
not install; Highlights reads the same events in an installed desktop. From a
checkout:

```sh
bazelisk run //src/libs/scoreboard:hstream-game-events -- "$PWD/game-42_scoreboard-1.jsonl"
```

An event has an `id`, a `kind`, a `side`, the time to anchor a clip at
(`time_ns`), when the board first showed it (`seen_ns`), the board's period and
game clock, and a `label`. It also reads the offline reader's output, which has
no header.

Nothing is decided while the game is encoded. The board changes seconds after
the play, a scorer takes a goal back, and one wrong value can be published. So
each rule asks for a value to hold, and looks both ways from where it changed.
Every time below is a key of `rink.scoreboard.events` in the baseline, shown
with the baseline's value in seconds.

- **Goal.** A score one above the last that holds for `confirm_seconds` (5).
  Any other change of a score holds for `correction_seconds` (20) before it
  counts. A goal is anchored where the game clock stopped, if it stood when the
  board changed or came to stand within `clock_standing_seconds` (2.5) after:
  that is the whistle. A clock that is set while it stands, as when time is
  put back after the whistle, stands on in the same stoppage: the whistle is
  where it first stopped, and the goal's clock is the one the board has when
  it shows the goal. A clock that shows one value on both sides of readings
  that went unread stood through them: one that ran would show less. A
  stoppage that had begun more than
  `clock_stop_age_seconds` (90) before did not begin for the goal, as in a
  shootout. Such a goal, and one the clock ran through, as in a running-clock
  game, is taken to be `running_clock_lead_seconds` (5) before the board
  changed, and `at_clock_stop` is false.
- **A timeout.** A board can count a timeout down on its game clock. A clock
  that leaves the value it stood at by a jump, counts something else, and
  within `timeout_seconds` (180) of its last reading at that value is set
  back to it, or to at most `clock_slack_seconds` less where play began
  before the next reading, stood all the while: the countdown is no play, its
  0:00 ends no period, and a goal or a penalty in it has the game clock that
  stood and the whistle before the timeout for its stoppage. The countdown's
  first readings can go unread, one reading of it is enough, and one stoppage
  can hold several countdowns. A clock that stood at nothing left is in no
  timeout: its period has ended, and what the board counts next is not that
  period's clock. The Limits below name the countdowns this rule does not
  know for a timeout's, and what it takes for a timeout that is none.
- **A goal taken back.** A score that falls takes the goals above it away, and
  of a step of several goals the part above it. A score that is back within
  `misread_seconds` (120) at the value it fell from was read wrong meanwhile,
  and nothing changes. A fall below the score the timeline opened with lowers
  that score: the scores of later goals count from it.
- **Another game.** Both scores set to nothing within `board_reset_seconds`
  (120) of each other are a board set for another game, and so is one score
  set to nothing while the period goes back within that time of it. The goals
  before stand, and the next game's scores count from nothing. A score that
  is back at what it showed before such a board is the next game's goal: a
  team that ended one game with a goal scores the first of the next. Only
  where both scores fell and both are back within `misread_seconds` was the
  board read wrong, or cleared and put back, and no other game began.
- **Penalty.** A penalty row that lights and stays lit for `confirm_seconds`.
  A lit row is the penalty the board already showed when its clock fell as
  the game clock did, to within `penalty_slack_seconds` (3), in the row it
  was in or in another: a row that went unread for a while, or moved up when
  the row above ran out. A clock that stays lit at its length while the game
  clock runs, waiting for another penalty to end, is one penalty. Each
  penalty the board showed explains one lit row, so two penalties of one
  length at one whistle are two. The game clock a row is held against is the
  one of the same reading. Where a reading has none, or the game clock shows
  more than it did when the row was last read, as after it is set between
  two periods or put right at a whistle, a row is the penalty it showed if
  it fell no faster than time went and was unread for at most
  `penalty_unread_seconds` (60). A row last seen more than
  `penalty_memory_seconds` (600) ago says nothing about one that lights now.
  A penalty on the board when the timeline opens did not start in it. A
  penalty's `penalty_ms` is the clock its row first showed, and its `player`
  the number the row showed last by the time it had stayed lit that long: a
  row can light with a digit half drawn.
- **Period.** Play that begins from a clock set to a whole minute, of at least
  `shortest_period_seconds` (60), for which the board names a period: the
  first period it shows from `confirm_seconds` into the play, and no later
  than `period_named_seconds` (30) into it. The period starts at the last
  reading of that whole minute, which need not have stood for
  `clock_standing_seconds`, and ends where the clock shows nothing left. A
  whole minute the clock only shows in passing, as a scorer keys the clock
  up or down to another value, starts nothing: play has to begin from it. A
  board counts other things down: the warm-up, a minute between two periods.
  Its clock runs through those too, and the board names no period for them,
  so they are neither periods nor play. A period that is still lit in a
  countdown's first `confirm_seconds` names nothing. Play that starts no
  period is named only while its clock runs, up to the first reading of the
  value it stops at: a board can show the next period in the second or two
  that its clock still shows a countdown's 0:00, and that names nothing for
  the countdown. Where such play stops within `confirm_seconds` there is no
  later reading to go by, and the period the board shows at the reading the
  play begins from names it: a period's last seconds after readings that went
  unread, down to its 0:00.
  - A clock that was at its whole minute and is next read, after readings
    that went unread, below it by no more than the time between accounts
    for and with time left, began to run from it meanwhile, whether it
    still runs then or has stopped again. The period starts where the
    readings come back, marked `uncertain`, with the whole minute as its
    clock, and its play counts from where it is read. By its own account the
    clock began to run as long before the readings came back as it has
    fallen, and the board has to name the period within
    `period_named_seconds` of that, or, where the readings come back later,
    with the first of them: the minute a board counts between two periods
    reads the same, and the board names the next period only when that
    minute has run out. A clock that is next read at nothing left ran out
    unread and starts nothing.
  - With a period in hand, a clock put right to a whole minute and seen
    standing there goes on with that period where the board names it at any
    time while the play that follows runs, starts another where the board
    names another, and is a countdown of something else where it names none.
    A clock set in any other way is such a countdown where the play that
    follows lasts `confirm_seconds` or more and the board names no period in
    it; where the board names one, the period in hand goes on, whatever
    number that is. A countdown is no play, and its 0:00 ends nothing.
  - With no period in hand, play that does not begin from a whole minute
    counts for the period the board names while it goes on, from
    `confirm_seconds` into it, and has no `period-start`: a timeline that
    opens in play, and play after a whistle in a period whose start was not
    found. A clock that was set back, with every reading there, to no whole
    minute is the exception: that is a countdown, whatever period the board
    shows.
  - A reset of the clock that went unread, with more than `gap_seconds`
    between the two readings around it, ends the period in hand unseen.
    Where the clock is then at its whole minute a period starts all the
    same, where the board names one. What runs from that minute with no
    period named is a countdown, whether it is read running at once or
    after more readings went unread. So is what the clock did from the
    value the reset left it at, the minute or another, or from one it was
    set to after the reset with every reading there, where readings go
    unread again and the clock next shows nothing left, a value it was set
    to, or, from no whole minute, less than it showed. In each of these
    the period that ended stays ended, or, where the clock was seen
    standing at that value for `clock_standing_seconds`, the period in
    hand goes on as after a clock set with every reading there. A value
    the clock came down to while nothing was read is not one a reset left
    it at: the period in hand goes on through readings that go unread
    after the 0:00 of a count from a minute seen standing.
    Where the readings come back with it running, that play counts for
    the period the board names while it goes on, and not at all where it
    names none. A period that ended so goes on, with no second start, where
    the board names it again when the clock is next set back: a timeout
    whose start went unread.
  - Where readings go unread in a period and come back with the clock no
    higher than it was, nothing shows whether the clock was set: a timeout's
    countdown, or the one after the period, reads like play. The play that
    follows counts for the period the board names while it goes on, and is
    no play, however short, where it names none. The period in hand stays in
    hand.
- **Play.** Where the game clock ran inside a period, from the last reading
  that showed it standing to the first that shows it standing again. A clock
  in whole seconds, read at times that are not the board's, can show
  `clock_slack_seconds` (1.5) more or less than the time between two readings
  accounts for, and still runs.
- **An event's period** is the one the board showed within
  `period_named_seconds` of the event, before it or else after.
- **A gap.** A change between two readings more than `gap_seconds` (10) apart
  is marked `uncertain`: its time is not known.
- **A stray reading.** One reading of the game clock that does not fit both
  of its neighbours, between two that fit each other and are no more than twice
  `gap_seconds` apart, is a reading of something the board did not show, and
  is left out.

A goal's id is its side and the score it left, `goal:home:2-1`, so two
timelines that hold the same changes of score up to a goal give it the same
id. A penalty's is its side, period
and game clock in seconds, `penalty:home:2:463`: two runs that read at other
times can catch that clock a second apart, and then name the penalty
differently. A period's is `period-start:2` or `period-end:2`. Where a
timeline has one id more than once, the later ones end in `#2`, `#3`: the
goals of a second game on one board, two penalties at one whistle. The
numbering is the timeline's own, so a timeline that begins later, after an
earlier game on the board or after scores a scorer showed and cleared before
the game, names the goals that follow without the `#2` a timeline that holds
those gives them.

Events are derived from at most 4,096 values the two scores settle on, the
ones a timeline opens with among them: a day of games has a few hundred, and
a timeline with more is refused.

Limits. The rules take a clock that counts down and a board that shows the
period it plays.

- A goal entered late, at a later stoppage, is placed at that stoppage and not
  at the goal. One entered while the board counts the time between two
  periods is placed like a goal the clock ran through.
- A goal waved off and scored again within `misread_seconds` is one goal, at
  the first one's time.
- A wrong score that holds longer than the confirmation is a goal until the
  board takes it back.
- A board set for another game from a score of N to nothing looks like N goals
  taken back unless the period goes back with it. Where the period is not
  read, or was still the first, the earlier game's goals are lost.
- A timeline that opens with the clock standing at a whole minute starts a
  period there, in the middle of one or not. One that opens in play counts
  that play for the period the board names, and has no start for it.
- A penalty that starts while every row of its side is lit is seen only when
  a row frees, and is reported there, as a penalty that began in play.
- A penalty row that goes unread while the game clock runs on, and is read
  again at the length it showed, is counted again: a row that waits and a new
  penalty of the same length look the same. So is a penalty whose row goes
  unread for more than `penalty_unread_seconds` between two periods, and one
  carried over the time between two periods on a board that counts that time
  on its game clock, where three seconds or more of the count go unread: the
  game clock runs on while the row waits.
- A penalty clock the scorer changes is another penalty: one entered at the
  wrong length and put right, or a double minor cut to two minutes by a goal.
- Scores shown before a game and cleared together, a scorer's trial or a lamp
  test, are an earlier game's goals.
- Two teams that each score, within `misread_seconds` of a board set for
  another game, exactly what they ended the game before with look like a
  board cleared and put back: no other game begins there, and those are no
  goals.
- A countdown that the board names a period for is play: a timeline that opens
  in the last seconds before a period the board already names, and a timeout
  that takes longer than `timeout_seconds` on a board that keeps its period
  lit.
- A timeline that opens inside a timeout has no period in hand when the clock
  comes back, at no whole minute: the play from there to the next whistle
  counts for none, and a period that ends before a whistle has no end. Where
  the clock comes back at a whole minute, a period starts there, in the middle
  of one.
- A period whose whole minute is never read before its clock runs, because
  the clock was set and started between two readings or was changed again as
  it started, has no start, and its play counts from its first whistle on.
- A period whose 0:00 is not read has no end: a board can show nothing left
  for a second or two before it counts the time to the next period. Neither
  has one whose last seconds, more than `gap_seconds` of them, go unread
  before a 0:00 that is read: the clock was not read running out. Such a
  period stays in hand until the next one starts, and where the next has no
  start either, its play counts for the one in hand and its end is that one's.
- A whistle that goes unread is placed at the first reading after the unread
  ones. A goal anchored at it is that much late, and is not marked
  `uncertain`: the change of score itself was read.
- A countdown from a whole minute that is cut short, with the next period
  named within `period_named_seconds` of its start, is taken for that period's
  start, and what it counted is play: the minute between two periods on a
  board read fast enough to show its 1:00.
- A period the board is not read to name within `period_named_seconds` of its
  start has no start. Its play counts from its first whistle on where only
  the period went unread, and from where the readings come back where every
  reading was missing. A period whose readings are missing from before its
  clock is set until it runs has no start either, and its play counts from
  where they come back.
- A period digit that the scorer moves on only after the play has gone on for
  `confirm_seconds` gives that period the number before.
- A timeout is not known for one where the clock was read standing for less
  than `clock_standing_seconds` before it, or where the clock is put right
  while it counts and comes back at another value. Nor where part of its
  countdown goes unread and what is read of it lies at or below the value the
  game clock stood at, by no more than the unread time accounts for, as it can
  in a timeout taken late in a period: such a clock reads as one that ran on.
  So does one whose countdown's last readings go unread, where the last one
  read lies above that value by no more than the unread time accounts for and
  the clock is back at the value when it is next read.
  Nor where the readings in which the clock comes back to the value it stood
  at go unread together with play after them, so that the clock is next read
  below that value.
  The countdown is then play where the board keeps its period lit, a goal or a
  penalty entered in it has the countdown's clock or none, and a penalty can
  be reported a second time when the game clock comes back.
- A timeout counted down from within a second or two of the value the game
  clock stands at reads as that clock running on, with every reading there:
  a thirty-second timeout taken with about 0:30 left, a minute's with about
  1:00. The countdown is play and its 0:00 ends the period. What is played
  after it counts for no period, or, where the clock comes back at a whole
  minute, for a period that starts there.
- A clock put right at a whistle, and a countdown that begins within
  `timeout_seconds` of the clock's last reading at the value it stood at, no
  more than `clock_slack_seconds` below that value, read as one timeout
  between them. The play between is lost with its period's end, and the
  countdown is play: a scorer who changes a clock that stopped at 1:00 or
  1:01 in a period's last minute, on a board that then counts a minute to
  the next period.
- After a reset of the clock that went unread, what runs with no period
  named from a whole minute that is not seen standing for
  `clock_standing_seconds` reads as the count between two periods, whatever
  it was: a timeout counted down from that minute, or the period's own clock
  put right to it. The period in hand ends unseen. It goes on from where the
  board names it again, when the clock is set back or in a later stretch of
  play. What is played before that is not counted, and a period the board is
  not read to name again before its 0:00 has no end. A timeout counted down
  from another value after such a reset reads the same way, seen standing or
  not. So does the period's own clock where it is read at the value such a
  reset left it at for less than `clock_standing_seconds` before more goes
  unread: put right while nothing was read and played on from no whole
  minute, or put right a second time before its next reading.
- Up to three seconds taken off the clock at a whistle read as play and begin
  another stoppage: a clock in whole seconds can fall a second or two between
  two readings by itself, and a reading that fits only one of its neighbours
  is left out.
- Play that follows unread readings while the period goes unread too is not
  counted, up to its next whistle.
- A penalty that is on the board when the timeline opens, but whose row is
  not read until later, is reported when it is first read.
- A penalty whose row is read lit for less than `confirm_seconds` in all,
  because readings beside it went unread, is not reported.
- A penalty whose whistle falls where the game clock goes unread is named
  without a clock, `penalty:away:1:?`, or by a clock a second or two from the
  one the game stopped at: its id is not the one a timeline of every reading
  gives it.
- A recording in which a score is shown twice, in two games or in a scorer's
  trial and then in the game: a timeline that begins after the first showing
  gives the later goals the ids the first ones have in a timeline of the
  whole. Highlights knows a goal by its id, so with both timelines in one
  plan it can take two goals for one, and add one goal twice under two ids.
- Shots are not read into events.

On the readings of `blackhawks-e1` at Vallco, the first 5,640 s of the
recording read at one reading a second and at ten: all eight goals of the 5-3
game, each at the clock stop 1 to 8 seconds before the score changed; the
eleven penalties the board's penalty rows show, with the same ids at both
rates; and three periods. The game's periods are 16 minutes, 960 s. At one
reading a second their play is 961, 962 and 964 s, 2,887 s in all. At ten it
is 940, 937 and 944 s, 2,821 s: a clock in whole seconds, read ten times a
second, is seen to start up to a second after it did and to stop up to a
second before, about 0.8 s at each of the 72 stretches. The warm-up, the two
one-minute countdowns between periods and a one-minute timeout in the third
period, which the board counts down on its game clock with the period digit
dark, count as neither period nor play; the penalty entered in that timeout
is at its whistle, with 0:40 on the game clock.

## Set up another board

Eagles and City National read home and away scores and shots, period, game clock, and two penalty rows per side. Dublin Iceland reads scores, period, game clock and a penalty clock per side. All Seasons Red reads scores, period, game clock and the away side's penalty clock.
Use the printed labels to assign teams. A broadcast graphic with a proportional
font, a dot-matrix text display or a period indicator lamp needs a different
recognizer.

`skills/hstream/scoreboard-layout-from-video/SKILL.md` is the same work written
for an agent, from a recording to a bundled layout. Its scripts survey a game's
boards on the CPU, save the boards a Program run's own reader samples on a
private copy of the game, measure a display on them, count what every digit box
showed, say why one board reads as it does, and check a stretch's readings.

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
   as the tens of a score, by that pitch. Keep such a box inside the display's
   dark window, and check it with a lit digit pasted there: a dim 1 reads as
   the glow of the digit to its right, and so as blank, when the column 1.2 box
   widths from the box's left edge falls on that digit's stroke. Boxes fitted
   one at a time to the frames at hand drift away from the display and stop
   reading when the board moves a few pixels.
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
   such a digit reads. A segment that lights, but at about half the
   brightness of its digit's others, is named the same way. The reader takes
   a segment for lit from half of the brightest and for unlit up to 0.44 of
   it, so such a segment is lit on one frame and unlit on the next, and the
   digit reads now as its numeral, now as the numeral without the segment: a
   9 as a 5, a 7 as a 1. Named, it takes no part, whatever it shows.
   [All Seasons Red](#all-seasons-red) has three.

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

## Measuring the observer

On NVIDIA, run the optimized camera benchmark with the recordings you want to compare.

```sh
bazelisk run --config=opt //src/gst-plugins/gst-videoprep/playcropper:scoreboard_camera_test -- --benchmark-readings recording.mp4
```

Pass an absolute recording path with at least 640 frames and an optional second
recording for the independent camera. Use the private VA runtime and
`--config=rocm` on AMD. The test decodes a stereo pair, stitches it and renders
4K Program. It measures 600 frames after a 40-frame warmup with observation
disabled, with a hidden reader, and with the real board and reader together.
Each run checks output frame numbers and timestamps. Compare the same recording
on the same idle GPU and alternate revisions between runs.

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
in the `python3` Bazel runs. On the `PATH` `tools/bazel` starts Bazel with,
that is `/usr/bin/python3` unless the user's scripts directory holds one,
whatever `python3` the shell has: a distribution package (`python3-av` for
PyAV) or an install into the user's site directory gives it a module, a conda
environment does not. And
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

A second run at one reading a second, the default then, published 5,640
readings, each the one the first run published at that frame. None was wrong.
The clock was not read on 1 of them and a penalty row on 1.

A rate above ten a second, or one that does not divide ten, publishes at
frames the reader does not read. For those the filter was given the stored
reads of every sixth frame of both games and asked, outside the tenths, for
its value at the five frames between each two reads: 1,147,806 values on
`blackhawks-e1` and 1,094,130 on `blackhawks-p2`, none of them wrong, with 259
and 1,995 not read. In the game clock's tenths every frame is read, and
this layout's penalty clocks are in minutes and seconds.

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
readings of a 15 s Program run. A copy of the game without corners, started
at 53:36, opened the selector. The clock stands at 4:28 there, which a toned
board reads as 4:23 for seconds at a time. With the corners chosen, the
cropper passed over one frame, stitched before the stitcher had the corners,
and every field was right on all 50 readings of the five seconds, the first
included.

A run at 59:00 was turned by one degree while it played. The 40 readings
before the turn were right. The turned output had no corners: its first 20
pairs were played without a reading. With the corners chosen again there,
the cropper passed over the selector's own picture and the pair behind it,
and took the corners from the stitcher's epoch at the next. Every field was
right on the 41 readings that followed, from an untoned board (2.26% of its
values at 250 or more; 2.36% before the turn, and 4.22% on a toned board), and
on the 50 after the turned output's own angle was sent again (2.33%). A launch
at the turned rotation read its 60 readings right, from an untoned board.

A run turned at 53:32, with corners chosen ten pairs into the turned output,
passed over two frames and then gave 71 readings over seven seconds that were
right in every field, and 31 more after the same angle was sent again. With
the corners chosen 225 pairs into the turned output, at 53:36.5, the picture
the selector held once read 4:23. It now gives no reading: the reader passed
over two frames and read 4:28 on the 33 readings after them. On an RTX 5090
the NVIDIA application turned and selected there published nothing for three
frames, then 71 readings right in every field from a board with 1.57% of its
values at 250 or more, and 32 after the same angle. An earlier build of it
that did not give the stitcher its epoch again read 4:23 on 40 of the 71
readings after the selection, from a board with 2.93%.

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

Both runs read the files as they were before their tens boxes moved, 54 to
the left of the ones in each. A file as it is now differs from the one its
run read in those two boxes alone. At one
reading a second, the default then, with the file as it is now, Program read
600 s of the San Jose recording from 3,280 s: on its 600 readings both scores
were right every time, the clock on the 571 for which the reference has a
value, the period on 536 of 537 and the home penalty row on 50 of 52, with no
wrong value and no dark display read as lit. On the 239 frames that this run
and the whole-game run both read, the two published the same values.
Fremont's file as it is now has not been through Program: every sixth frame
of the game was read again with it, as below.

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
tens cells were blank on every board.

Fremont's windows are narrower, and its tens boxes were placed the same way.
On the median board a tens digit whose lit columns begin at the window's left
edge stands 49 to the left of the ones digit on the home side and 47.5 on the
away side, and a lit digit is 43 wide, so a tens digit stands 44 to 49 to the
left. The boxes first stood 54 to the left, where they began 4 to 5 pixels
outside the window. Lit digits were pasted into 24 boards of `blackhawks-p3`
for each score, 40 to 56 to the left of the ones digit, and the boards read
by the kernel with the tens box 44 to 54 to the left: three examples of each
numeral, the away score's own digits for 0 to 6, 6 to 9 put together from
those, and the clock's digits enlarged to the score's size. With the box 47
to the left, every paste of every numeral of the three kinds was right from
44 to 50. At 51 an 8 or a 9 made from the score's digits was unread on two
pastes in three. The box at 54 read every paste from 47 and the score's own
digits from 45: at 44 and 45 every enlarged clock 1 read as the ones digit
alone. A box 48 to 52 to the left reads that 1 worse than the box at 47. The
kernel takes a 1 for the glow of the digit beside it when the column 1.2 box
widths from the box's left edge is brighter than the box's own right half,
and from 48 to 52 that column lies on the ones digit's left stroke. With the
box at 48 the enlarged clock 1 read as the ones digit alone on 7 to 46 of its
144 pastes from 44 to 49, and the score's own 1 read at every place. Every
sixth frame of the game, read again with the boxes at 47, gave the 54,369
rows of the scan above field for field, and both tens cells were blank on
every board.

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

At one reading a second, the default then, Program publishes every tenth of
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

### All Seasons Red

`ccmwi-littleton-hawks-1` is 81 minutes at the rink its scoresheet names All
Seasons Red, filmed in 10 bits at 59.94 frames a second by two cameras. The
board is in the right camera's picture alone, and a board cut from that
camera through the calibration stands within a tenth of a pixel of the one
Program reads. Inside the saved corners it is 651 by 174, which is the
layout's size. The corners mark the cabinet's outer edge: with the board at
its place at ten minutes, the black face begins 11 pixels in from the left
and 8 from the top and ends 7 from the bottom, and on the right it ends 15
from the edge, behind a rim 6 wide.

The board has a four-digit game clock with a colon and a decimal point under
the colon, a one-digit period, a score of two digits on each side and one
penalty clock on each side, in minutes and seconds. It shows no shots and no
penalty player numbers. In the last minute the clock shows seconds and
tenths in its first three positions with the decimal point lit, the colon
dark and the fourth position dark. Its digits are red LEDs behind a black
perforated screen. The clock, the scores and the period are bright; the
penalty clocks are dim, about as bright by the camera's light as the screen
itself.

Two things about the recording shape what was measured. The right camera's
fourth chapter is not that camera's file: it is the camera's low-resolution
proxy of the chapter, scaled up. From 1,794 s to 2,371 s the board is a blur
a few pixels from its place, and nothing was measured there. And the board
does not stand still inside the corners. By its printed labels it sat 5
pixels left of and 1 below its place at ten minutes when the recording
began, moved a few pixels within every stretch, and stood 8 right and 5 up
for a moment near the end. The reader found the clock's lamps from 7 pixels
left of where the layout has them to 7 right, and from 3 above to 4 below.
Each display was therefore measured on boards moved onto one board first.

Program's reader gave 1,152 boards in ten stretches of 150 to 180 s, one
about every 1.5 s: the warm-up, each period's last minute and the break
after it, four of the six goals outside the blurred chapter and four of the
five penalties the board showed there. It gave 81 more in the blurred
chapter. A job outside Program gave 142, one every 30 s of the sharp
chapters, 20 of the blurred chapter, and every frame of seven seconds in
which the away penalty clock was lit. 48 of Program's boards were read by
eye beside the reader's own read: they agree, with the reader's two values
wherever a weak segment leaves two.

Each display has one digit size and one pitch: four clock digits of 30 by 66
at a pitch of 38, the third 53 after the second; two score digits of 33 by 65
per side, 47 apart; a period digit of 26 by 50; three penalty digits of 21 by
48, the two of the seconds 25 apart and the minutes 40 left of the first.
The clock's lamps are 7 by 8, one above the other: the colon's two and the
decimal point, 12 below the colon's lower lamp. The boxes are narrower than
the digits, which are 34 wide on the clock and 23 on the penalty clock: at
these pitches a box as wide as its digit reaches the next digit's glow when
it stands a pixel or two off. With clock boxes of 34, one board of the 1,152
read 4:38 for 4:39 with its boxes two pixels left and up, a 9 caught turning
into an 8; with boxes of 30 none read another value two pixels any way.

The game showed every numeral in the clock's last two positions and 1 to 5
and dark in its first. Its second showed every numeral too, as far as its
weak segment tells them apart. The home score went from 0 to 4, the away
score from 0 to 3, the period from 0 before the game to 3. The away penalty
clock showed 0 and 1 in its minutes, 0 to 5 in its tens and every numeral in
its ones. Neither score reached 10, so neither tens digit was seen lit, and
the black screen shows nothing of an unlit digit. The two scores mirror each
other about the middle of the cabinet, which the clock's digits, the labels
and the cabinet's edges put between 325.5 and 328.5 in the layout's
coordinates: that puts a tens digit 47 to 53 left of its ones, and each pair
then stands under the middle of its label, to 2 pixels. The tens box is 47
left of the ones. The ones digit of each board was pasted into it: a 1, a 2
and a 4 at home on 120, 18 and 120 boards, a 1, a 2 and a 3 away on 119, 7
and 111. Each read on every board from 6 pixels left of the box to 5 right
of it and nowhere as another value, so the box holds a tens digit that
stands 42 to 53 from the ones. The home 1 and the away 3 were pasted with
the ones digit's weak segment not named, so that the digit copied is one
value. A home 3, which carries its weak bar into a box that names none, read
on half of 119 boards and on none wrong.

Four choices in the layout come from this board.

- **Three weak segments are named dead.** The upper right of the clock's
  second digit, the top bar of the home score and the upper left of the away
  score light at a fraction of their digits' other segments. On the boards
  whose numeral lights it, as a share of the digit's brightest other
  segment: the home bar 0.36 to 0.72, half of the 525 boards under 0.51;
  the away stroke 0.37 to 0.58 on 218 boards, half under 0.47; the clock's
  stroke 0.12 to 0.44 on 808, half under 0.29. Unlit, the home bar and the
  away stroke measured at most 0.06. The reader takes a segment for lit from
  0.50 and for unlit up to 0.44, so the first two change from board to
  board and the third always reads unlit. With none of the three named, the
  clock read another value on 65 of the 1,061 boards whose value is known,
  5:59 for 9:59 and so on, and nothing on 772; the away score read nothing
  on 157 boards, a 0 each time, and the home score on 103, a 3 or a 0. By
  the camera's light the scores read on all but 46 boards and the clock was
  still wrong on 58. Named, each digit is read by its other segments: no
  board read another value, and one read is left between two values where
  two numerals differ in the named segment alone. That is 5 and 9, and 6 and
  8, in the clock's second position; 1 and 7 in the home score; 3 and 9 in
  the away score. [What is published](#what-is-published) says what becomes
  of such a read: a clock in minutes and seconds follows it down from a
  value that is one numeral, and a number or a clock in tenths publishes
  nothing.
- **`illumination: "red"`.** The stills read alike in both lights: by red
  light the clock on 5 boards more, by the camera's the penalty clock on 11
  more. The frames decide. With its boxes one pixel right, the penalty clock
  read 0:05 on 6 of 60 consecutive frames of a standing 0:06 by the camera's
  light. By red light it read no other value on any of the 420 frames with
  its boxes in place, one or two pixels left or right, or two pixels up or
  down. One pixel left and two up at once, one frame read 0:24 for 0:29.
- **`clock_registration_radius: 10`.** The lamps were found up to 7 pixels
  from the layout's place. With a radius of 8 to 10 they were found on all
  1,152 boards, on 1,151 of them where the printed labels put the board and
  on one 4 pixels up, a board whose upper lamp is half lit; that board reads
  right. From 11 on the lamps are not found on 2 boards, at 12 on 4, at 14 on
  7 and at 16 on 11, all but one of them in tenths. On the first of those,
  a board 6 pixels left of its place, a spot on the tenths digit's left
  stroke, 17 pixels right of the decimal point and 14 above it, scores within
  an eighth of the lamp once a radius of 11 reaches it, and a lamp without
  that lead is not followed. The layout has the largest radius that lost no
  board.
- **One penalty clock.** The home penalty clock is not in the layout. In this
  recording the black screen shows as stripes across the left end of the
  board, and with the away row's boxes at its own colon the home row read one
  of the 210 boards it was lit on right and three as another value. The away
  row's boxes are 21 wide. Boxes of 19 whose left edge is two pixels further
  in read more, 294 of the 420 frames against 243, and took a standing 0:06
  for 0:05 on 11 of 60 frames; Program then published 0:05 on four readings,
  twice two in a row. Boxes of 19 with each edge one pixel in read 205 of the
  frames and none as another value. As they are, no frame and no still read
  another value from 2 pixels left to 2 right of the row's colon, but for two
  boards caught at a change: 0:38 as 0:40 turned to 0:39, and 0:09 as 0:05
  turned to 0:04.

Program read the whole recording on an RTX 5090 at ten readings a second:
48,400 readings in 1,778 s. There is no second reading of the board to
compare them with. Each was held to what a board can show and to the
scoresheet: the clock never rose but where it was set, and never fell faster
than the time between two readings; a score and the period took each value
once, in order; the away penalty clock was the game clock less the
scoresheet's time out wherever both read, within a second, and fell with
time where the game clock did not read.

| Field | Right | Wrong | Not read: two numerals alike | Not read: blurred chapter | Not read: other |
| --- | ---: | ---: | ---: | ---: | ---: |
| Game clock, minutes and seconds | 34,588 | 4 | 4,014 | 5,762 | 10 |
| Game clock, tenths | 2,835 | 0 | 1,187 | | 0 |
| Home score | 31,324 | 0 | 11,549 | 5,527 | 0 |
| Away score | 44,146 | 0 | 1,668 | 2,586 | 0 |
| Period | 42,675 | 0 | | 5,725 | 0 |
| Away penalty clock, lit | 3,234 | 0 | | | 1,121 |

The four wrong readings are one value, 7:11 for 0.4 s at 2,257.5 s, in the
blurred chapter, where the board shows about 9:11 as a red blot. Named dead,
the second digit's upper right stroke is not asked for, and a blot with a
top and a lower right is a 7. The other values of those 577 s are right:
the away score on 3,182 readings, the home score on 241, the period on 43,
and the clock's 13:58 on the chapter's first two.

The clock in minutes and seconds was not read on 4,014 readings for its
weak segment. 2,906 are 15:00 standing before the game and through the two
breaks, which one read cannot tell from 19:00: the clock is read again from
14:59. 1,108 are the 111 s after the blurred chapter, in which the clock
stood at 8:16 and ran to 8:00: nothing had been read to count down from,
and it is read again from 7:59. Everywhere else the clock was read through
its 9, 8, 6 and 5 minutes: all four in periods 1 and 3, the 6 and the 5 in
period 2. The 10 others are four runs of at most half a second, two as the
seconds changed and two of one reading. In tenths the clock was not read on
1,187 of 4,022 readings: the four seconds in every ten whose last digit is
5, 6, 8 or 9, and 26 s for which the clock stood at 9.1 before the end of
period 1.

The home score was not read while it was 1, from the goal at 608 s to the
next at 1,763 s, and the away score not while it was 3, from 4,673 s to the
end. The home score went from 0 to 2 in the readings. The scoresheet has the
game's seven goals. Outside the blurred chapter each score changed while the
clock read the sheet's time for it, at 14:08, 12:16, 4:46, 5:13 and 1:26, and
the first, which the sheet has at 10:18, with the clock standing at 10:10.

The away penalty clock was lit for two of the sheet's visitor penalties
outside the blurred chapter. It was first read as 1:30 beside 47.1 and beside
7:08, the sheet's times in, and read on 3,234 of the 4,355 readings it was
lit for, last as 0:01 and as 0:04. Dark, it was read on one reading of
38,277, its last value a tenth of a second after it went dark. The third
visitor penalty ran inside the blurred chapter and was not read, and the
sheet's fourth is one of two coincident penalties, which the board did not
show. The readings rose where a clock in tenths stopped, twice, by one tenth
(see [What stays unknown](#what-stays-unknown)).

At three readings a second, the shipped rate, Program read the recording
again: 14,520 readings. The game clock was read on 11,222, on one of them
wrong, the same 7:11. It was not read on 1,205 in minutes and seconds for
its weak segment, 872 at 15:00 and 333 after the blurred chapter, on 357 in
tenths, on 1,729 in the blurred chapter and on 7 others. The home score was
read on 9,394 and not on 3,465 while it was 1, the away score on 13,244 and
not on 500 while it was 3, the period on 12,802, and the away penalty clock
on 958 of the 1,306 readings it was lit for and on none while dark. No
score, period or penalty reading was wrong.

With the digit boxes moved two pixels in each of eight directions against
the lamps, the 1,152 boards gave 9,216 reads of each field. No score, period
or game clock read another value: the game clock was lost on 54 and read on
11 that it did not read in place. The away penalty clock, moved against its
own colon, read another value once, on the board caught as 0:05 turned to
0:04.

Not checked: a score of 10 or more, a home score of 5 or more and an away
score of 4 or more, overtime, a penalty of two minutes or more, the home
penalty clock, a second game at this rink with corners of its own, and the
AMD runner, which reads through the same kernel.
