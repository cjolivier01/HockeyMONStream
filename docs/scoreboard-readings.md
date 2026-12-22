# Scoreboard readings in Program

HStream can read the arena board while it processes a game. It uses the selected
scoreboard corners in the stitched view, or the image from the synchronized
independent scoreboard camera. The readout includes home and away scores,
period, shots on goal, the game clock and each team's penalty numbers and clocks.

## Choose a display

In the Program scoreboard controls, select the arena layout and the display
for the next Play. **Real board** shows the perspective-corrected camera image.
**Generated graphic** draws a broadcast graphic with the scores, clock, period, shots
and penalties. **Real board and graphic** shows them together. **Hide scoreboard** keeps the ice
clear. A selected layout continues producing readings with the artwork hidden.
The usual scoreboard position, scale and Show Scoreboard settings still apply.
At large scales the generated graphic fits within both the picture and the
GPU drawing budget, including room for penalty rows.

The bundled layouts are `eagles` and `city-national`. The game configuration
can select one for recorded or live playback. For example, in
`_hockeymon/config.yaml`:

```yaml
rink:
  scoreboard:
    display: both
    readings:
      layout: city-national
      sample_ms: 100
```

The defaults preserve the real inset and leave recognition off. A layout can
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
has the value `{"display":"7:43","milliseconds":463000}`. Both supplied layouts read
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

The two supplied layouts describe specific physical boards. Both read home
and away scores and shots, period, game clock, and two penalty rows per side.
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
   share positions. Both supplied layouts include examples.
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
