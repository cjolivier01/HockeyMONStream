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
**Eagles** (`eagles`) and **Vallco** (`vallco`). Select one for recorded or
live playback in Program or in `_hockeymon/config.yaml`.

```yaml
rink:
  scoreboard:
    display: both
    readings:
      layout: city-national
      sample_ms: 100
```

Vallco was calibrated on `blackhawks-e1`. Its layout covers the scores, period,
game clock and two penalty clocks per side. Blaine Super Rink #1 uses the saved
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
the last minute. On each due frame, Program immediately emits a line beginning
with `HSTREAM_SCOREBOARD_READING ` followed by one JSON object. Its `time_ns`
is the game presentation time, including the recording start/seek position
for files and running presentation time for live games. The generated graphic
holds the sampled display until the next reading. An unreadable digit clears
that field, and a seek or selection change clears the previous observation.
A displayed zero stays zero. An unavailable value appears as a dash.

The native reader keeps the rectified arena board and its seven-segment
classifier on the GPU. Only one byte per calibrated digit or separator is
copied back on a sampled frame. The same CUDA/HIP code supplies all Program
outputs. NVIDIA supports live and recorded games. AMD Program currently
accepts recorded game sources on both of its processing paths.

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
has the value `{"display":"7:43","milliseconds":463000}`. All three supplied layouts read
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
   the board does not show.
4. A clock format (`m:ss`, `mm:ss`, `s.t` or `ss.t`) lists its `digits`
   and the small `dots` rectangles that must be lit. The first digit of a
   two-digit minutes or seconds group may be blank. For a switching display,
   use `dark_dots` and `blank_digits` to tell the formats apart when they
   share positions. The bundled layouts include examples. Dublin Iceland uses `illumination: "red"` and its seconds format sets `implicit_decimal: true`, with two dark colon dots and a blank spare digit.
5. Run `--inspect` **with** the layout. The PNG contains the clean board, an
   annotated copy with the sampled cells, and a field legend. Verify a running
   and stopped clock, both teams, and populated and dark penalty rows.

The reader rectifies the board once per sample, measures the bright strokes and
dark gaps, and accepts an exact seven-segment pattern with sufficient contrast.
An invalid time, a lone colon, or competing interpretations give a null.
Each frame stands alone. An LED exposure that drops an entire segment can form
a different legal digit. Glare, blur, compression and a loosely fitted layout
can produce missed or incorrect readings. The tool reports observations and
does not infer goal or penalty events.

The native profile parser accepts JSON up to 64 KiB, up to 64 fields and 512
distinct cells on a board up to 4096 pixels per side. A cell spans at most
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
perspective, file-decode and timestamp regressions.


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
