---
name: scoreboard-layout-from-video
description: Create, check and bundle a scoreboard reading layout (configs/scoreboard-layouts/<arena>.json) for an arena's seven-segment scoreboard from a recording of a game there. Use when asked to add a scoreboard layout for a new rink, to repair one that reads wrong or not at all, or to find out why Program's scoreboard readings are missing or wrong for a board.
---

# Scoreboard layout from a video

Program reads an arena's scoreboard through a layout: a JSON file of digit boxes on the upright
board (`docs/scoreboard-readings.md`). This skill takes a recording of a game at a rink and ends
with a layout that Program's own reader reads without a wrong value, and, when asked, with that
layout bundled in both repositories.

The reader reads seven-segment digits and lamps. A dot-matrix display, a broadcast graphic or a row
of period lamps needs another recognizer: say so and stop.

## What a layout is held to

These come from the owner and from four earlier layouts. A layout that breaks one is not done.

1. **One lattice for each display.** The digits of a display are one size at one pitch: the same
   width, height and top edge, the same step between neighbours, a gap at the separator. A tens
   digit is the ones box moved one step left. Rows that are built alike (the two scores, the
   penalty rows) are the same boxes moved. Boxes fitted one at a time to the frames at hand read
   those frames and fail in playback; that is how the first Vallco layout was rejected.
2. **Examples of every numeral.** For each digit position, know which numerals the footage showed
   there and that each one read. What the footage never showed (a score of 10, a second penalty
   row) is placed by the lattice, tested with a pasted digit, and named as never seen.
3. **Measured on what Program reads.** The board inside the game's saved corners of the stitched
   picture, not a camera's own frame. A layout fitted on camera frames read 50 of 52 held-out camera
   frames, and in Program as few as 1 of 6 readings in a window.
4. **No wrong value.** A reading that is missing is tolerable and has to be explained. A reading
   that is wrong is not.
5. **Every choice from a measurement.** Red light, the search radius, dead segments and where a box
   stands are each decided by counting reads both ways, and the counts go into the document.

## Before starting

- `python3 -c "import cv2, numpy, av, yaml"` must work. Where the system's Python lacks PyAV, use
  the one that has it for every command below.
- Run the helpers' check once. It draws a board and runs them on it:
  `python3 skills/hstream/scoreboard-layout-from-video/scripts/selftest.py`
- Work in a sibling worktree (`AGENTS.md`) and keep boards and copies on local disk, not in the
  checkout.
- The owner's game directory is only ever read. The two helpers that need a game read it or copy
  it; never start `hstream-cli` or the desktop on it yourself. A killed run leaves the game claimed.
- Read "Set up another board" in `docs/scoreboard-readings.md` and
  [references/layout-format.md](references/layout-format.md) before writing a box.

`S` below is `skills/hstream/scoreboard-layout-from-video/scripts`.

## 1. Get boards as the reader samples them

**A game of two cameras** (the usual case: a directory of camera chapters with `_hockeymon/`). The
game must be calibrated and have its scoreboard corners selected in Program. Then:

```sh
python3 $S/game_boards.py ~/Videos/GAME --out /tmp/GAME-survey --every 60
```

It runs the layout editor's own frame source headless, on the CPU (`hstream-web-job`, from the
installed package or `bazelisk build --config=opt --cpu=k8 //src/apps/hstream-ui:hstream-web-job`):
both cameras at one time of the recording, through the saved calibration, inside the saved corners.
About four seconds a board. Times are seconds into the recording, not into a playback that starts
later.

**One video that shows the board** (a Program export with the real board drawn, a stitched archive,
a fixed camera). Write the four corners of the board in that video's coded pixels, top left, top
right, bottom right, bottom left, as `{"size":[W,H],"corners":[[x,y],[x,y],[x,y],[x,y]]}`. Take a
frame to find them on, and look at the result before sampling:

```sh
ffmpeg -nostdin -v error -noautorotate -ss 600 -i VIDEO -frames:v 1 -pix_fmt rgb24 frame.png
python3 scripts/read_scoreboard.py frame.png --geometry board.json --inspect clean.png
python3 $S/sample_boards.py VIDEO --geometry board.json --out /tmp/GAME-survey --every 60
```

Do not rectify a camera chapter of a two-camera game for this: the stitched picture places the
board differently, and rows at the board's ends stop reading.

Both helpers write `boards/` (one PNG a sample), `sheet-NN.png` (contact sheets with times),
`max.png`, `mean.png`, `min.png` (what each pixel did over the samples) and `grid.png` (`max.png`
enlarged under a coordinate grid). All boards have one size: that size is the layout's `size`.

**Decide the corner outline now.** A layout holds for games whose corners mark the same outline.
Look at a board: the corners should follow the display's own cabinet, not a beam or a banner beside
it. If they do not, tell the owner before fitting anything, and write the outline into the document.

Sample in two passes:

- A survey of the whole recording, one board a minute.
- Dense stretches the survey points to: the last minute of a period (two seconds apart, to catch
  the tenths format), each penalty, each score change.

## 2. Say what the board shows

Look at the contact sheets and write it down before drawing a box:

- which displays exist (scores, shots, period, game clock, penalty rows with or without player
  numbers), and which of them ever lit;
- the clock's formats: minutes and seconds with a colon, and what the last minute shows (tenths,
  with a decimal lamp or without one, in which positions, which digit goes dark);
- the LEDs' colour, and any reflection or object that lies across digits;
- how far the board moves between samples.

## 3. Measure the lattice

On `max.png` a digit position shows every segment it ever lit, so a position that showed several
numerals is a full 8. Find a display's row on `grid.png`, then measure it:

```sh
python3 $S/lit_runs.py /tmp/GAME-survey/max.png --rect 130,170,260,100
```

It prints the runs of lit columns and rows in that rectangle and draws it as text. A digit cell
goes from the left edge of its left strokes to the right edge of its right strokes, and from the
top of its top bar to the bottom of its bottom bar: the whole cell, lit or not.

- Take one width and height for the display from the positions that show a full 8, and one step
  from their left edges. A position that only ever showed a 1 has its right strokes alone: give it
  the display's box, placed by the step.
- Lamp boxes fit the lamp and stand in the gap the separator leaves. A lamp box wide enough to
  touch a neighbouring digit's stroke takes that stroke for a lamp.
- Where one board differs from the next by a few pixels, measure on a subset that does not move, or
  on single boards, and let the search radius take up the movement.
- A box the footage never lit stands one step from its neighbour, inside the dark window the
  display has for it.

Write the layout from those few numbers (a size, a top edge, a first x and a step for each display),
by a short script you keep, so that a change of one number moves a whole display. Then:

```sh
python3 $S/check_layout.py draft.json
```

It parses the file as the readers do and prints each display's box size, top edge and steps. Every
fault it prints is a break of rule 1. Notes about like displays that differ want a reason or a fix.

## 4. Take the census

```sh
python3 $S/box_census.py /tmp/GAME-survey/boards --layout draft.json
```

It reads every board as a still and reports, for each field, how many boards read and what they
read, and for each digit box the numerals it read, how often it was blank or unread, how often each
segment was lit, and the commonest patterns that are no numeral. Read all of it:

- **A box that is often unread** while its neighbours read is misplaced or holds something else.
  Look at such a board with the boxes drawn:
  `python3 scripts/read_scoreboard.py BOARD.png --whole-board --layout draft.json --inspect look.png`
- **"show a numeral without f, which never lit"** is a dead segment, if the box is right. Check that
  the segment is dark on every numeral that needs it, then name it in `dead_segments`, in every
  format that has the digit, and run the census again.
- **Never read: 6 7 8 9** on a tens position is expected. On a ones position it means the sample is
  too thin there: sample more before calling the position checked.
- **Lamp offsets.** Give the first draft a `clock_registration_radius` of 16. The line under the
  census's header then says where the game clock's lamps were found, and their range over the
  whole recording is how far the board moves. Set the radius above that range and well under the
  distance from the colon to the nearest digit stroke: on a board whose last minute shows no lamp,
  a stroke passes for a colon, and the radius has to stay small (Dublin Iceland: 10 pixels, radius 3).
- **Red LEDs.** Try `"illumination": "red"` when a reflection lies across red digits, and keep it
  only if the census reads more boards with it than without. It helped one board and hurt another.

Then move every board two pixels each way:

```sh
python3 $S/box_census.py /tmp/GAME-survey/boards --layout draft.json --shift 2
```

A field may be lost when the board moves. The `changed` column must be zero: a moved board that
reads another value is a layout that will publish wrong values.

For each number whose tens box never lit:

```sh
python3 $S/paste_test.py /tmp/GAME-survey/boards --layout draft.json --field home_score
```

It copies the lit ones digit into the tens box, and beside it, and reads the field. Every numeral
should read at the box and for a few pixels either side, and none as another value.

## 5. Look at boards yourself

Read about forty boards by eye from the contact sheets, against what the census read for them: at
least ten with a penalty lit and ten from a last minute. Where you and the reader differ, enlarge
the board. In the earlier layouts every such difference was the eye's or a digit caught changing,
but this is the only check that catches a misread that is constant.

## 6. Read stretches through the filter

A still is one read. Program publishes what the reads around a frame agree on, so the last check is
on video. Pick three or four stretches of two to five minutes: one with the clock running, one
last minute, one with a penalty, one across a period break.

For a game, on a host with an NVIDIA GPU:

```sh
bazelisk build --config=opt --cpu=k8 //src/apps/hstream-cli:hstream-cli
python3 $S/program_window.py ~/Videos/GAME --work /tmp/GAME-work --layout "$PWD/draft.json" \
  --start 972 --seconds 180
python3 $S/check_readings.py /tmp/GAME-work/runs/t000972/readings.jsonl
```

`program_window.py` makes a private copy of the game under `--work` (links to the recordings, a
copy of `_hockeymon/`) and runs Program on the copy with the draft and ten readings a second. It is
the only way a draft meets the stitched picture, the GPU reader and the filter together. Run one
stretch with `--per-second 1` too: that is what a user gets.

For a single video, cut the stretch and read it offline:

```sh
ffmpeg -nostdin -v error -ss 600 -t 180 -i VIDEO -map 0:v:0 -c copy clip.mp4
python3 scripts/read_scoreboard.py clip.mp4 --geometry board.json --layout draft.json --per-second 10 > readings.jsonl
python3 $S/check_readings.py readings.jsonl
```

`check_readings.py` counts, for each field, the readings with and without a value and the longest
run without one, and lists what a board does not do: a clock that rises or falls faster than time,
a score or period that goes down or jumps, a number shown for one reading. Go through every line. A
clock set at a new period and a penalty that starts are game events. Anything else is a wrong
reading: find the board, find the box.

`0 readings`, or the log line "Scoreboard readings wait for a frame the stitcher left untoned at
their corners", means the run never read the board: the copy has no corners, or the stitcher was
not given them.

## Done when

- `check_layout.py` prints 0 faults.
- The census shows every lit position reading the numerals it showed, no unexplained dead segment,
  and the positions never seen listed.
- Moved two pixels, no field reads another value; pasted tens digits read.
- About forty boards agree with your eye.
- The stretches through the filter have no finding that is not a game event, and their unread runs
  are counted and explained.

Do not score a whole game frame by frame unless asked. Say what was not checked: a display that
never lit, a format the footage did not reach, a backend or a second game not tried.

## Hand over

Give the owner the layout file, what the board shows, each display's box size and pitch, the
numerals seen at every position, the counts of the checks above, and what was never seen. Until it
is bundled a game uses the draft by its absolute path: **Arena layout → Custom JSON…** on the
desktop, or `rink.scoreboard.readings.layout=/abs/draft.json`.

When asked to bundle it, follow [references/bundling.md](references/bundling.md): the file under
`configs/scoreboard-layouts/`, its tests, its section of the document, the web repository's copy,
and the two pull requests, native first.

## Traps

- **The board sits where the two cameras overlap.** Program blends the cameras there and
  `game_boards.py` shows one of them. Digits can stand a few pixels apart in the two pictures. Fit
  on the boards, then trust only the Program stretches.
- **An unlit digit is not dark.** Its neighbour's glow and things in front of the board reach it.
  The reader's rule for a dim digit beside a lit one handles that; a box drawn too wide does not.
- **A digit changes over about five frames.** A single frame can show both numerals (a 5 turning
  into a 4 reads 9). Stills from such a frame are not evidence against a layout; the filter drops
  them.
- **Tenths are rare in a survey.** One board a minute lands in a last minute a few times a game.
  Sample those minutes on purpose.
- **A penalty row that never lit in this game** is still a row of the board. Map it by the lattice
  of the row that did, and say it was never seen.
- **Corners chosen on another outline.** The clock, the scores and the period read and the rows at
  the board's ends do not: a row looks only 8 pixels for its own colon.
- **Recorded readings are opt-in.** Program prints `HSTREAM_SCOREBOARD_READING` only with
  `rink.scoreboard.readings.log=true`; `program_window.py` sets it.
- **A layout cannot read two boards.** Two sheets of one arena with different displays are two
  layouts.
