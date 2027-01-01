---
name: scoreboard-layout-from-video
description: Create, check and bundle a scoreboard reading layout (configs/scoreboard-layouts/<arena>.json) for an arena's seven-segment scoreboard from a recording of a game there. Use when asked to add a scoreboard layout for a new rink, to repair one that reads wrong or not at all, or to find out why Program's scoreboard readings are missing or wrong for a board.
---

# Scoreboard layout from a video

Program reads an arena's scoreboard through a layout: a JSON file of digit boxes on the upright
board (`docs/scoreboard-readings.md`). This skill takes a recording of a game at a rink and ends
with a layout that Program's own reader reads without a wrong value, and, when asked, with that
layout bundled in both repositories.

The reader reads seven-segment digits and lamps. A dot-matrix display, a broadcast graphic or a
period shown by indicator lamps needs another recognizer: say so, leave that display out of the
layout, and stop if the board has nothing else.

## What a layout is held to

These come from the owner and from the layouts made so far. A layout that breaks one is not done.

1. **One lattice for each display.** The digits of a display are one size at one pitch: the same
   width, height and top edge, the same step between neighbours, a gap at the separator. A tens
   digit is the ones box moved one step left. Rows that are built alike (the two scores, the
   penalty rows) are the same boxes moved. Boxes fitted one at a time to the frames at hand read
   those frames and fail in playback; that is how the first Vallco layout was rejected.
2. **Examples of every numeral.** For each digit position, know which numerals the footage showed
   there and that each one read. What the footage never showed (a score of 10, a second penalty
   row) is placed by the lattice, tested with a pasted digit, and named as never seen.
3. **Measured on what Program reads.** The board inside the game's saved corners of the stitched
   picture, as a Program run makes it. Not a camera's own frame: the rejected Vallco layout read
   the camera frames held out for it and failed in Program. And not one camera's picture through
   the calibration either: on a Dublin Iceland game its digits stand 5 to 7 pixels from the
   stitched picture's all over the board, and a layout fitted on it lost half the clock's readings.
4. **No wrong value.** A reading that is missing is tolerable and has to be explained. A reading
   that is wrong is not.
5. **Every choice from a measurement.** Red light, the search radius, dead segments and where a box
   stands are each decided by counting reads both ways, and the counts go into the document.

## Before starting

- Run every command from the repository's root. Below, `S` is
  `skills/hstream/scoreboard-layout-from-video/scripts`.
- `python3 -c "import cv2, numpy, av, yaml"` must work. Where the system's Python lacks PyAV, use
  the one that has it for every command.
- Run the helpers' check once: `python3 $S/selftest.py`. It draws a board, runs every helper on it
  and takes a minute or two.
- Work in a sibling worktree (`AGENTS.md`). Keep boards and copies on local disk outside the
  checkout and outside the game: a private copy of a game is up to 5 GB (its `_hockeymon/` without
  workflows, experiments and the pins of its published outputs), and a few hundred boards are
  100 MB. The drafts, pictures and readings the examples below write go there too.
- Look for the game's scoresheet: a photograph of the official sheet beside the recordings
  (`GAME-scoresheet.png`), or ask the owner for one. It names the rink, which is what the layout is
  called, and it lists every goal and every penalty by period and clock time, so it says where the
  scores change and when each penalty row is lit before a board has been looked at. The recording
  itself seldom names the rink: an action camera indoors has no GPS fix
  (`exiftool -ee -n -GPSLatitude -GPSMeasureMode` gives 0 for every sample).
- The owner's game directory is only ever read. The helpers that need a game read it or copy it;
  never start `hstream-cli` or the desktop on it yourself. A killed run leaves a game claimed.
- Read the layout rules: [references/layout-format.md](references/layout-format.md), and
  `sed -n '/^## Set up another board/,/^## Checks on arena footage/p' docs/scoreboard-readings.md`.
- The skill's helpers leave no bytecode behind. Run the repository's own scripts
  (`scripts/read_scoreboard.py`) with `python3 -B`, so that they leave none in the checkout either.
- Program runs need an NVIDIA GPU and `bazelisk build --config=opt --cpu=k8
  //src/apps/hstream-cli:hstream-cli`. The survey needs `hstream-web-job`, from the installed package
  or `//src/apps/hstream-ui:hstream-web-job`.

The usual case is a game: a directory of two cameras' chapters with `_hockeymon/`, calibrated, with
its scoreboard corners selected in Program. [One video](#one-video-instead-of-a-game) has its own
short path at the end.

The helpers, each with `--help`:

| Script | What it does |
| --- | --- |
| `game_boards.py` | boards of a game at sampled times, on the CPU: for looking |
| `program_window.py` | a stretch of Program on a private copy: its boards and its readings |
| `compare_boards.py` | how far one directory's boards stand from another's |
| `lit_runs.py` | where the light is in a rectangle of a picture |
| `check_layout.py` | whether a layout parses and each display is one lattice |
| `box_census.py` | what every field and digit box read over directories of boards |
| `explain_board.py` | why one board reads what it reads, box by box |
| `paste_test.py` | whether a box that never lit would read a digit |
| `check_readings.py` | what a stretch's readings do that a board does not |
| `sample_boards.py` | boards of one video with its corners given |

## 1. Survey the recording

```sh
python3 $S/game_boards.py ~/Videos/GAME --out /tmp/GAME-survey --every 60
```

One board a minute of the whole recording, on the CPU, four at a time: a few minutes for a long
game. It writes `boards/`, contact sheets `sheet-NN.png` with each board's time, `max.png`,
`mean.png` and `min.png` (what each pixel did over the samples) and `grid.png` (`max.png` enlarged
under a coordinate grid). Times are seconds into the recording, not into a playback that starts
later.

On a busy machine the job behind it gives up on frames ("Camera preview timed out"). Each such time
is tried once more at the end; the last lines name the times that still gave no board, as a
`--times` list to run again into another directory when the machine is quiet. Holes of a few
minutes in a survey hide a score or a penalty: fill them before the timeline is written down. A
survey that fails outright, or is told to end, leaves nothing in `--out`.

These boards are for looking. Each part of the board comes from one camera, and Program reads the
stitched picture, which blends the two where they overlap (step 2 says how far apart the two are).

Look at the sheets and write down, before drawing a box:

- which displays exist (scores, shots, period, game clock, penalty rows with or without player
  numbers), and which of them ever lit;
- the clock's formats: minutes and seconds with a colon, and what the last minute shows (tenths,
  with a decimal lamp or without one, in which positions, which digit goes dark);
- the LEDs' colour, any reflection or object that lies across digits, any lamp that is not a digit;
- the timeline: when each period ends, when each penalty runs, when the score changes;
- the corner outline. On `grid.png` read the margin between the display's cabinet and the picture's
  edge on all four sides. A layout holds for games whose corners mark the same outline, so the
  corners should follow the cabinet itself. A margin that is wide on one side and not the other, or
  a beam or banner inside the corners, is something to tell the owner before fitting anything.
  Write the outline and the four margins into the document.

With a scoresheet the timeline is checked, not guessed. Write down each goal (period, clock time,
side) and each penalty (period, side, time in, time out), find each of those clock times between
two boards of the contact sheets, and note the recording time beside it. The two must agree: a
score changes at its goal's time, and a penalty row is lit from time in to time out, showing the
penalty's length at time in. What the sheet has and the board does not is worth a line too:
coincident penalties are not put on the clock, and a penalty that ends on a goal goes dark early.
Clock times that the boards do not pass through in order are a misreading of yours, or a digit
with a weak segment (step 4): at All Seasons Red a 9 looks like a 5, and 9:39 follows 10:09.

`grid.png` is the board enlarged two to four times behind a margin. Read a place from its lines:
one every 10 board pixels, labelled every 50 along the top and the left. The picture's own pixel
coordinates are not the board's.

If lamps appear twice on `grid.png`, the board moved inside the corners during the game. The search
radius takes that up; just do not measure boxes on a picture that shows them twice.

## 2. Get the boards Program reads

Choose three to five stretches of two or three minutes from the timeline: the clock running in
minutes, a last minute, each penalty row lit, a period break. Take the penalties from the
scoresheet when there is one, a stretch from a little before each time in: a row is measured and
counted only while it is lit, each side's row needs a penalty of its own, and the sheet's times
are what step 6 holds the row's readings to. For each:

```sh
python3 $S/program_window.py ~/Videos/GAME --work /tmp/GAME-work --start 1860 --seconds 180 --boards
```

It copies the game once under `--work` (links to the recordings, a copy of `_hockeymon/`), runs
Program on the copy, pauses it every half second and saves the board the run's own reader has: the
stitched picture inside the saved corners, untoned, at the size the corners give. No layout is
needed yet. A stretch of 180 s takes from a little over a minute on a free GPU to four minutes on
a busy one and gives about three boards for every two seconds the run takes, 100 to 360, in
`/tmp/GAME-work/runs/t001860/` with the same summary pictures as the survey. All boards have one
size. For a new arena that size is the layout's `size`.

The copy is made on the first run and not refreshed. When the owner selects the corners again or
calibrates again, the next run says that the game's settings were saved again: start a new `--work`
directory and take the stretches again, or the survey and the stretches show two different games.

Run one stretch at a time. A run that fails, passes its `--wall-limit` or is interrupted is ended
as Stop ends it. If one was killed outright, its claim stays in the copy and the next run removes
it once it has seen that the process is gone.

These are the boards a layout is measured and counted on. Then find out what the survey's are
worth:

```sh
python3 $S/game_boards.py ~/Videos/GAME --out /tmp/GAME-same --like /tmp/GAME-work/runs/t001860/boards
python3 $S/compare_boards.py /tmp/GAME-work/runs/t001860/boards /tmp/GAME-same/boards
```

The first samples the survey's source at the times of twelve of Program's boards; the second pairs
them and says how far each ninth of the board stands from Program's, by its fine detail and by its
light. "Within a pixel everywhere" (exit status 0): the survey's boards stand where Program's do
and may join the census in step 4, where a board a minute of the whole game shows more numerals
than a few stretches. "Up to N pixels apart", and parts that have "no one place" or "no clear
place" (exit status 2), is the answer where the cameras overlap on the board, not a failure: a
blend keeps one camera's detail and mixes in the other's light, so a part's detail can stand still
where its digits have moved. Use the survey for looking only, and take more stretches to see the
numerals you need.

## 3. Measure the lattice

Measure on one stretch's pictures, because the board can stand elsewhere in the next. On its
`max.png` a digit position shows every segment it lit, so a position that showed several numerals
is a full 8. Find a display's row on `grid.png`, then:

```sh
python3 $S/lit_runs.py /tmp/GAME-work/runs/t001860/max.png --rect 130,170,260,100 --threshold 60,90,120
```

It prints the runs of lit columns and rows in that rectangle at each level, in the picture's own
pixels, and draws a rectangle of up to 100 pixels across as text. A digit cell goes from the left
edge of its left strokes to the right edge of its right strokes, and from the top of its top bar to
the bottom of its bottom bar: the whole cell, lit or not. A stroke fades into its glow, so the
level decides its width. Without `--threshold` the picture chooses one level; that is often too
low for bright digits, whose runs then merge. Raise the level until neighbouring strokes come
apart, and take an edge where one more step of the level moves it by a pixel, not by several. If a
reflection or a cable is in the rectangle, name a tighter one.

- **Digits.** Take one width and height for the display from the positions that show a full 8, and
  one step from their left edges. A position that only ever showed a 1 has its right strokes alone:
  give it the display's box, placed by the step. The measured extent is the largest box; one up to
  half a stroke narrower each side reads as well or better, and the census decides (step 4). Where
  two digits stand a few pixels apart the narrower box is the one to take: a box as wide as the
  digit takes its neighbour's glow for a stroke once it is a pixel or two off (All Seasons Red:
  clock digits 34 wide at a pitch of 38, boxes of 30).
- **A board that moves during the stretch.** A camera on a pole sways, and the board with it: where
  step 4 finds the lamps at offsets several pixels apart within one stretch, `max.png` shows every
  stroke widened by that much. Measure such a display on single boards.
- **Lamps.** A lamp box sits on the lamp's bright core, in the gap the separator leaves, and is
  smaller than the glow around it: the game clocks of Vallco, Dublin Iceland, both Sharks Ice
  layouts and City National have colon boxes 6 or 7 pixels wide and 7 or 15 tall beside digits 24
  to 41 wide. Measure a lamp on a single board, with a rectangle on the gap alone and a high level.
  The game clock's lamp boxes steer every field: a box as wide as the glow reaches the next
  stroke, and a box much smaller than the core fits at several places.
- **A number whose tens never lit** has no step to measure. Take the box width plus the gap of the
  display most like it, in proportion, and say that it is an estimate; `paste_test.py` (step 4)
  shows how many pixels either side it holds.
- **A display that never lit at all** (a second penalty row) is placed from its printed label by
  the lit twin's offset from its own label, or one row step below its twin. Say that it is a guess.
- **Tenths.** The usual game clock is `mm:ss` plus `ss.t` on the first three boxes with the fourth
  as `blank_digits`. One way to tell two formats apart is enough: where a dark digit does it, do not
  also name the colon as `dark_dots`, which sits between two lit digits and is seldom dark.

Write the layout from those few numbers (a size, a top edge, a first x and a step for each display)
by a short script you keep, so that a change of one number moves a whole display. Write each field
on one line as the bundled files do, into `/tmp/GAME-work/draft.json`. Then:

```sh
python3 $S/check_layout.py /tmp/GAME-work/draft.json
```

It parses the file as the readers do and prints each display's box size, top edge and steps. Every
fault it prints is a break of rule 1. Notes about like displays that differ want a reason or a fix.

## 4. Take the census

Run each command of this step on every directory of Program's boards, and on the survey's when
step 2 found them within a pixel. The board's far positions and the last minutes are in different
stretches.

```sh
python3 $S/box_census.py /tmp/GAME-work/runs/*/boards --layout /tmp/GAME-work/draft.json
```

It reads every board as a still and reports, for each field, how many boards read and what they
read, and for each digit box the numerals it read, how often it was blank or unread, how often each
segment was lit, and the commonest patterns that are no numeral. `--fields game_clock,home_score`
keeps the report to those fields. Work through it in this order.

**The lamps first.** Give the first draft a `clock_registration_radius` of 12. The lines under the
header say on how many boards the game clock's lamps were found and at which offsets. They should
be found on every board whose clock shows a lamp, but for a board caught while a digit changes
(Vallco's bundled layout: 210 of 211), at offsets that sit together. A last minute without a
decimal lamp shows none: Dublin Iceland's are found on 54 of the 115 boards of a stretch that ends
in one. If the offsets are not
centred near 0,0, move the layout there. If boards at one end of the game find no lamps, the board
moved further than the radius: raise it a few pixels above the largest offset. If a line beginning
`!` lists offsets far from the rest, a digit stroke was taken for a lamp: the lamp boxes are the
wrong shape (step 3), or this board's last minute shows no lamp, and then the radius has to stay
well under the distance from the colon to the nearest stroke (Dublin Iceland: 10 pixels, radius 3).
The lamps can also stop being found as the radius grows: a wider search takes in something that
scores like the lamp, and a lamp without a clear lead is not followed. At All Seasons Red that is
a spot on the tenths digit's left stroke, 17 pixels right of the decimal point and 14 above it,
from a radius of 11 on, with the lamps up to 7 pixels from the layout's place: its radius is 10,
the largest that lost no board. Take a radius that covers the largest offset with two or three
pixels to spare, and check that the census finds the lamps on as many boards as at a smaller one.
Do not read the digit boxes until the lamps are right: a false lock moves every field.

**Then the digit boxes.**

- **A box that is often unread** while its neighbours read is misplaced or holds something else.
  Ask why one such board reads as it does:
  `python3 $S/explain_board.py BOARD.png --layout /tmp/GAME-work/draft.json --fields game_clock`
  It says where the lamps were found, which lamp boxes are lit, and what each digit box read or
  which strokes it showed. To see the boxes drawn on the board (a new name each time: `--inspect`
  refuses a file that exists):
  `python3 -B scripts/read_scoreboard.py BOARD.png --whole-board --layout /tmp/GAME-work/draft.json --inspect /tmp/GAME-work/look-1.png`
- **The numbers from `lit_runs.py` are a first guess.** Change one number of a display at a time in
  your script, by a pixel or two (the lamp boxes' size, a display's top edge, height, first x), and
  keep what reads more boards. Run the shift test below after every gain: the count alone will push
  a box edge inside the digit, where a 7 turns into a 1 as soon as the board moves.
- **A line beginning `!` that names a segment** ("show a numeral without f") is a dead segment, if
  the box is right: the segment never lit, or lit on a few boards only, while the boards that did
  not read show numerals short of it. Check that the segment is dark on every numeral that needs
  it, name it in `dead_segments` in every format that has the digit, and take the census again.
  Without the `!`, read the "lit and unread as" list: "4 without g" many times over is the same
  evidence.
- **A segment that is weak, not dead.** A numeral that reads on some boards and is "without a" on
  the others, or, once the segment is named, `! segment a is named dead and was lit on 344 boards`,
  is a segment at about half the light of the digit's others. The reader takes a segment for lit
  from half of the brightest and for unlit up to 0.44 of it, so such a segment flips from board to
  board, and the digit does not only fail to read: it reads as the numeral without the segment, a
  9 as a 5, a 7 as a 1. Name it in `dead_segments`, which reads the digit by its other segments
  whatever that one does, and say what it costs. Two numerals that differ in that segment alone are
  then left between each other: a clock in minutes and seconds reads through that while it counts
  down from a value that is one numeral, and a number or a clock in tenths publishes nothing while
  it shows either. All Seasons Red has three: its home score reads nothing at 1 and at 7.
- **One stray segment while the digit is dark** ("lit and unread as: f") is a lamp of the board
  inside the cell, not a digit. It gives no value; name it in the document.
- **Never read: 6 7 8 9** on a tens position is expected. On a ones position the sample is too thin
  there: take a stretch that shows those numerals before calling the position checked.
- **A running clock in tenths** changes its last digit ten times a second, so a still shows it
  mid-change about half the time, unread or as another numeral. Its unread boards show numerals
  short of a segment that works (a 3 turning into a 2 is an 8 without f): that is the change, not
  a dead segment and not the box. Count the tenths digit on boards where the clock stands; a
  running one is for step 6.
- **Red LEDs.** Something white across red digits or across a dark box beside them (a reflection, a
  cable, a painted line) stops reads by all the light and is nothing in red light. Try
  `"illumination": "red"` and keep it only if the census reads more boards with it than without:
  Dublin Iceland needs it, and a board without such light in front of it gains nothing from it.

**Then move the digit boxes two pixels each way:**

```sh
python3 $S/box_census.py /tmp/GAME-work/runs/*/boards --layout /tmp/GAME-work/draft.json --shift 2
```

Another game's corners put the digits a pixel or two from where this game's lamps say they are.
Where the reader found the lamps it follows the board, so there the test moves the digit boxes
against the lamps; where it found none it moves the whole board, but for a row that follows a colon
of its own, whose digit boxes it moves against that colon. A field may be lost. `appeared` counts
reads of a field that reads only with its boxes moved: nothing wrong is published. The report
lists the first five, too few to say which way most lie: when there are many, try the display a
pixel each way in your script and keep what the plain census reads on more boards. The `changed`
column must be zero, with one exception that the report marks: a clock in tenths caught while a
digit changes shows two numerals at once (a 4 turning into a 3 looks like a 9), and a moved box
then reads the other one. Look at each such board with `explain_board.py` and `lit_runs.py` before
letting it pass: the bundled Vallco layout has one in the 1,128 moved reads of a last-minute
stretch, and Dublin Iceland's one in 7,256 over four stretches. Any other `changed` is a box edge
inside a digit: a layout that will publish wrong values.

**For each number whose tens box never lit:**

```sh
python3 $S/paste_test.py /tmp/GAME-work/runs/t001860/boards --layout /tmp/GAME-work/draft.json --field home_score
```

It copies the lit ones digit into the tens box, and beside it, and reads the field. Its `numerals
pasted:` line lists the numerals it pasted; boards that show a 0 are left out, because a 0 beside a
0 reads 0 whether or not the copy is seen. So are boards whose ones digit is left between two
numerals by a segment named dead: to paste those, give it a copy of the draft that does not name
the segment, and say so. A tens digit shows a 1 before anything else: if no 1 is
among the numerals pasted, give it the boards of a stretch whose ones digit is a 1, or say that a 1
in the tens box was not tried. Every numeral should read at the box and for a few pixels either
side, and none as another value there. Put the box in the middle of the range that reads. With a
wide `--span` the far rows stop reading the copy: on Vallco's home score (pitch 52) fewer than half
the boards read it from 9 pixels right of the box, the rest `unread` or `not seen`, and one board
of 546 reads another value from 16 pixels right. A row whose four counts add up to fewer boards
than the first line names leaves the others out: on those the copy would begin outside the board,
and it is not tried (Vallco's home score from 14 pixels left: at 17 left 229 read it, 109 do not
and 208 are not tried). That is the far end of the table, not a fault of the box.

## 5. Look at boards yourself

```sh
python3 $S/box_census.py /tmp/GAME-work/runs/t001860/boards --layout /tmp/GAME-work/draft.json --list
```

prints what each board read; boards that follow each other with the same readings share a line,
and `--fields` shortens the lines. Read about forty boards by eye from that stretch's contact
sheets against it: at least ten with a penalty lit and ten from a last minute. A sheet shows a
board at reduced size. Where you and the reader differ, draw the one digit as text
(`python3 $S/lit_runs.py BOARD.png --rect X,Y,W,H` with the digit's box grown by 4 pixels) before
believing your eye: a rounded bar end passes for a stroke, and a digit with a dead segment does not
look like its numeral. In the earlier layouts every such difference was the eye's or a digit caught
changing, but this is the only check that catches a misread that is constant.

## 6. Read the stretches through the filter

A still is one read. Program publishes what the reads around a frame agree on. Start only when
steps 4 and 5 are clean on every directory, and run the same stretches with the draft:

```sh
python3 $S/program_window.py ~/Videos/GAME --work /tmp/GAME-work --layout /tmp/GAME-work/draft.json \
  --start 1860 --seconds 180 --boards --tag draft-1860
python3 $S/check_readings.py /tmp/GAME-work/runs/draft-1860/readings.jsonl
```

Ten readings a second by default. Run one stretch with `--per-second 3` too: that is what a user
gets. A layout changed after a stretch has not been through Program: run the stretch again.

`check_readings.py` counts, for each field, the readings with and without a value and the longest
run without one, and lists what a board does not do: a clock that rises or falls faster than time,
a score or period that goes down or jumps, a number shown for one reading. Go through every line:

- A clock set at a new period and a penalty that starts are game events.
- "rose 1 tenths ... (a clock in tenths that stopped)" is the filter's known limit: for a moment
  after a clock in tenths stops, the reading is a tenth or two below the board ("What stays unknown"
  in `docs/scoreboard-readings.md`). Report it; no box is at fault.
- A value on the first readings of a stretch that the next ones do not continue is a digit caught
  changing on the run's first frame.
- Anything else is a wrong reading. The boards of that stretch are in its `boards/`: find the board
  at that time and ask `explain_board.py` what each box read.

For a run of readings without a value, look at that stretch's boards inside the run with
`explain_board.py`. It says whether the lamps were found, which lamp was dark and which digit did
not read. If the stills read, the board was moving or a digit was changing for those frames: say
which, with the run's length. If you cannot tell, say "stills read, not explained".

With a scoresheet, hold the readings to it. Each goal: the score's reading changes while the game
clock reads the goal's time. Each penalty: its row's first reading is the penalty's length beside
the game clock at time in, and its last is beside time out. In between a penalty clock runs with
the game clock, so over the stretch penalty minus game clock is one number, the sheet's time out:
a reading that leaves it by more than a second is wrong, also where `check_readings.py` has
nothing to say because the row neither rose nor jumped.

A display that reads on half of the stills needs a closer look before it stays in the layout:
boards half a second apart do not show a digit that flips between two numerals from one frame to
the next, and the filter lets a clock move on by a second on one read. Take every frame of a
second in which the display stands still and count what it reads:

```sh
python3 $S/game_boards.py ~/Videos/GAME --out /tmp/GAME-second \
  --times "$(python3 -c "print(','.join(f'{4221.25 + i * 1001 / 60000:.3f}' for i in range(60)))")"
python3 $S/box_census.py /tmp/GAME-second/boards --layout /tmp/GAME-work/draft.json --fields away_penalty_1_clock
```

One value is the display's. A second value on some of the frames is a wrong reading waiting for
the filter: move or narrow the boxes until it is gone on every such second, also a pixel either
way, or leave the display out and say why. All Seasons Red's away penalty clock read 0:05 on 11 of
60 frames of a standing 0:06 with boxes whose left edge was two pixels further in than the ones it
has, and its home penalty clock is not in the layout.

`0 readings`, or the log line "Scoreboard readings wait for a frame the stitcher left untoned at
their corners", means the run never read the board: the copy has no corners, or the stitcher was
not given them.

## Done when

- `check_layout.py` prints 0 faults.
- On Program's boards the census shows the lamps found on every board whose clock shows a lamp,
  boards caught while a digit changes aside, every lit position reading the numerals it showed, no
  unexplained dead segment, and the positions never seen listed.
- With the digit boxes two pixels off, no field reads another value on any directory but for
  tenths digits caught changing, each looked at; pasted tens digits read.
- About forty boards agree with your eye.
- The stretches read with the final draft have no finding that is not a game event or the tenths
  limit, and their unread runs are counted and explained.
- With a scoresheet, each goal and each penalty of it that the board showed is in the readings at
  the sheet's time, or the difference is explained.

Do not score a whole game frame by frame unless asked. Say what was not checked: a display that
never lit, a format the footage did not reach, a backend or a second game not tried.

## Hand over

Give the owner the layout file, what the board shows, the corner outline, each display's box size
and pitch, the numerals seen at every position, the counts of the checks above, and what was never
seen. Until it is bundled a game uses the draft by its absolute path: **Arena layout → Custom
JSON…** on the desktop, or `rink.scoreboard.readings.layout=/abs/draft.json`.

When asked to bundle it, follow [references/bundling.md](references/bundling.md): the file under
`configs/scoreboard-layouts/`, its tests, its section of the document, the web repository's copy,
and the two pull requests, native first.

## Repairing a layout that exists

The same steps, with the file as the draft. A bundled layout may have another `size` than the
game's boards (Vallco: 480 x 366, boards 516 x 394). The reader maps the corners onto whatever the
layout says; `box_census.py`, `explain_board.py` and `paste_test.py` resample the boards to it and
say so, and `lit_runs.py` measures in the boards' pixels, so multiply by the ratio of the sizes.
Start at step 2 and the census: it says which boxes fail before anything is measured.

## One video instead of a game

For a Program export with the real board drawn, a stitched archive or a fixed camera. Write the
four corners of the board in that video's coded pixels, top left, top right, bottom right, bottom
left, as `{"size":[W,H],"corners":[[x,y],[x,y],[x,y],[x,y]]}` in `/tmp/GAME-video/board.json`. Take a
frame to find them on, and look at the result before sampling:

```sh
mkdir -p /tmp/GAME-video /tmp/GAME-work
ffmpeg -nostdin -v error -noautorotate -ss 600 -i VIDEO -frames:v 1 -pix_fmt rgb24 /tmp/GAME-video/frame.png
python3 -B scripts/read_scoreboard.py /tmp/GAME-video/frame.png --geometry /tmp/GAME-video/board.json --inspect /tmp/GAME-video/clean.png
python3 $S/sample_boards.py VIDEO --geometry /tmp/GAME-video/board.json --out /tmp/GAME-survey --every 60
```

`sample_boards.py` decodes as `scripts/read_scoreboard.py` does and writes what the other samplers
write; sample the dense stretches with `--start`, `--end` and `--every 2.13` (not a whole number of
tenths, or every sample meets a running tenths clock at the same instant of its change). Steps 3
to 5 are the same on these boards. For step 6 cut a stretch and read it offline:

```sh
ffmpeg -nostdin -v error -ss 600 -t 180 -i VIDEO -map 0:v:0 -c copy /tmp/GAME-video/clip.mp4
python3 -B scripts/read_scoreboard.py /tmp/GAME-video/clip.mp4 --geometry /tmp/GAME-video/board.json --layout /tmp/GAME-work/draft.json \
  --per-second 10 > /tmp/GAME-video/readings.jsonl
python3 $S/check_readings.py /tmp/GAME-video/readings.jsonl
```

The times of these readings count from the clip's first frame. For the board behind a finding,
sample the clip itself at that time:
`python3 $S/sample_boards.py /tmp/GAME-video/clip.mp4 --geometry /tmp/GAME-video/board.json --out /tmp/GAME-clip --times T`
(`--times` takes several, `T1,T2`; `--out` is a new directory each time).
The offline reader takes minutes for a stretch of a 4K video. A layout made this way fits Program
only if the video shows the board as Program's reader samples it: a Program export with the real
board drawn does, a camera chapter of a two-camera game does not.

## Traps

- **The board sits where the two cameras overlap.** Program blends the cameras there, and the
  survey takes one of them: its boards are not the stitched ones. `compare_boards.py` says so;
  measure on Program's boards.
- **An unlit digit is not dark.** Its neighbour's glow and things in front of the board reach it.
  The reader's rule for a dim digit beside a lit one handles that; a box drawn too wide does not.
- **A digit changes over about five frames.** A single frame can show both numerals (a 5 turning
  into a 4 reads 9). Stills from such a frame are not evidence against a layout; the filter drops
  them.
- **Tenths are rare.** One board a minute lands in a last minute a few times a game. Take a stretch
  there on purpose.
- **A penalty row that never lit in this game** is still a row of the board. Map it by the lattice
  of the row that did, and say it was never seen.
- **Corners chosen on another outline.** The clock, the scores and the period read and the rows at
  the board's ends do not: a row looks only 8 pixels for its own colon.
- **Recorded readings are opt-in.** Program prints `HSTREAM_SCOREBOARD_READING` only with
  `rink.scoreboard.readings.log=true`; `program_window.py` sets it.
- **A layout cannot read two boards.** Two sheets of one arena with different displays are two
  layouts.
- **A busy machine.** The survey's job times frames out, and a Program stretch takes twice as long.
  Neither changes a board; both cost time and, for the survey, leave holes to fill.
- **The first run of a new build.** It prepares the detector's engine for a few minutes before any
  video. A build from before the timed run's no-progress watchdog left that time out of its minute
  can end there with "Timed run saw no video-time progress" and no reading. The engine is kept: run
  the stretch again.
- **A chapter that is not the camera's own.** A lost chapter replaced by its low-resolution proxy,
  scaled up, shows the board blurred and a few pixels from its place for as long as it lasts. Leave
  it out of the measuring and count it apart: what it reads says little about the layout. At All
  Seasons Red 577 s of such a chapter gave the scores and the period right wherever they read, and
  one wrong clock for 0.4 s.
