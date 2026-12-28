# Look-ahead camera

The Program camera follows the play as it comes. It cannot know that a rush is about to turn round, so at every
frame it chooses between standing still and keeping up; `docs/play-tracker-camera.md` describes how. In the three
recorded games measured below it stands still for 27 to 31% of active play and stops 26 to 45 times a minute.

A recorded run has the play's whole course. With `rink.camera.look_ahead.enabled`, a Program run that replays a
recording's tracks plans its camera over that recording before the first frame, and the planned frame takes the
follower's place. The plan holds still where one frame fits the play for two seconds or more, leaves a hold early
enough to arrive at an even speed, and keeps the recording's average zoom.

## Turning it on

It takes two passes over a game. The first is an ordinary Program run with telemetry capture
(`docs/telemetry-database.md`); it need not write a video. The second replays that recording:

* Desktop: Program → Detection, set **Observation source (next run)** to **Historical detections and tracks**,
  keep **Latest unplanned** or choose an explicit **Recording version**, and check **Plan the camera over this
  recording** in the **Look-ahead camera (next run)** row below it. Latest skips any recording with a
  `lookahead` or `lookahead_…` label, a duplicate generation or a merged database. All remain explicitly selectable, with
  planned runs marked **Lookahead**. The checkbox
  is enabled for that source alone. Save Preset keeps it with the game while that
  source is selected. With another source the choice is sent and saved as off, so a game's saved settings do not
  ask a run that replays nothing for a planned camera. The box keeps its state on the screen until the game is
  saved: a save that completes shows what it wrote, an unchecked box. After a save whose durability goes
  unconfirmed the box stays as it is; the file holds what was written, and the next save writes what the
  screen shows then, where the window could tell that the file was replaced (Limits). Settings written by hand
  with the key on beside another source load with the box checked and off, and nothing unsaved; the next save of
  the game, for whatever change, writes the key as off.
* Command line, added to a calibrated Program invocation:

  ```sh
  --require-telemetry-replay --options=telemetry.reuse.mode=tracks \
  --options=telemetry.reuse.database=game_telemetry-1.db \
  --options=rink.camera.look_ahead.enabled=true
  ```

The key is off in `configs/baseline.yaml`. It takes a YAML boolean, or the `1` and `0` the native properties are
written with; the runner and the desktop read it with one function (`LookAheadEnabled`), and the desktop refuses
any other value by the key's name when it loads the settings. A run that leaves it off makes no query and
attaches nothing; its play tracker looks for a planned box among each frame's user metadata, finds none and shows
the follower's.

A run that asks for the planned camera and cannot have it stops before its graph is built, with the reason:

* no recording, or one replayed for detections only: the plan needs `telemetry.reuse.mode: tracks`, because the
  recorded play target belongs to the recorded tracks;
* rink-aware framing is on (`docs/camera-experiments.md`): both decide the Program frame, so one has to be off. The
  desktop refuses that Play, and that job export, itself;
* the play tracker has a typed `plugin-private-config` among its `properties`: that string takes the place of its
  private settings, where the application switches the planned camera on and where rink framing's switch is read;
* the recording has no camera rows, no camera arena, more than one arena, a Program frame that changes shape, or
  a camera box that is not one: a value that is no number, a play target of less than no width or height, or a
  Program frame of none. A play target of no width or no height is a box ([The plan](#the-plan)).

`ResolveLookAheadLaunch` (`src/libs/tracking/LookAheadCamera.cpp`) makes the first three decisions from the
effective configuration, and reads the play tracker's switch and rink framing's as they are written, a boolean or
`1` or `0`. Rink framing's switch is one of the play tracker's private settings, whose names the play tracker
takes with `_` or `-`, so it is found under each spelling. Calibration, the player scan and the other
preparation passes plan no camera; the key still has to be a boolean, or `1` or `0`, for them to start.

One refusal does not depend on the key. A typed `plugin-private-config` that names the play tracker's own switch
for a planned camera, `look-ahead-camera` under any of its four spellings, stops every launch, a calibration too,
and one with the play tracker switched off: the element applies that string after its private settings, so the
switch would be set whatever the launch decided. A value written as a list or a map is read as the YAML it is
written as, in its style and on its lines: the text the element is handed for it, with one pair of the
application's after it.

## What the run does

`PipelineApplication::configureInstances` (`src/apps/hstream-cli/PipelineApp.cpp`) opens the recording as for any
replay and then calls `TelemetryReplay::PlanCamera`. It prints one record when the plan is made:

```text
HSTREAM_LOOK_AHEAD_CAMERA status=planned run=45f6309b-9bd4-454a-8f78-33565e307b86 ms=1035
```

`PlanCamera` (`src/libs/recording/TelemetryReplay.cpp`) reads two camera boxes for every frame of the recorded run
(`fast` and `program`, `docs/telemetry-database.md`) and the run's camera arena, and keeps one planned frame per
recorded frame number. That is 20 bytes a frame, 6 MB for a game. Reading the rows is most of the time, and
it depends on the drive: for three minutes of recording on a network drive the whole call took 1.0 s in one run
and 5.0 s in another. For a whole game of 316,226 frames, in a 2.4 GB database on the same drive,
`look_ahead_camera_plan` took 41 s from start to finish in one run and 47 s in another. The desktop shows "Planning the camera over the
recording" under model preparation while it runs.

The whole recording is planned, whatever part of it the run plays, so a clip from the middle of a game has the
camera the whole game's plan gives it, from the first frame at which the run has players.

During playback `gst-telemetry-replay`, in the place of the tracker, attaches each frame's planned box to the
frame as `hm::planned_camera` user metadata (`src/libs/common/PlannedCameraMeta.h`). The play tracker steps as
always, on the replayed tracks, and then `DsPlayTrackerProcessFrame` (`src/gst-plugins/gst-playtracker/
PlayTrackerCtx.cpp`) replaces its Program box with the planned one. Everything after it reads the Program box as
before: the cropper, the scoreboard, the overlays and the telemetry. A new recording of such a run stores the
planned frame as `program` and the follower's own as `program-native`, which is how the rink guide's adjustment is
stored, so a recorded run can be compared with itself.

The play tracker is told that the run plans its camera (`look-ahead-camera` among its private properties; the
application sets it, and removes one a configuration carries, under each of the four spellings the play tracker
reads, `_` for either `-`; a typed private string that names it is refused, as above). Once the policy has had
players to step with, a frame that arrives without a planned box ends the run by name; it never falls back to the
follower part of the way through a video. Before its first players the policy does not step and shows no box,
with a plan or without, and the cropper shows its centred frame as in any run. In a run from a recording's start
the recording has no play target for those frames either. A run that begins in the middle of a recording, at a
moment with no player in view, has a planned frame for each of those frames and does not show it: it cuts to the
planned camera at its first players, where the live camera would start too. A policy of one box
takes no plan: its one box is the play target the plan was made from, and the run ends with "The look-ahead camera
requires separate fast and follower camera boxes".

A managed run that plans its camera publishes under the output label `lookahead` (`docs/output-labels.md`):
`game-program_8k_output-with-audio--lookahead-18.mp4`, with its other archives, its telemetry database and its
scoreboard timeline named the same way, and `--lookahead_<label>` where the run has an output label of its own.
The number is the game's next, as for any run, so the files of a game stay in the order they were made whether
their camera was planned or followed. The play tracker marks the run's manifest when it starts with its switch
(`publication::SetCameraPlanned`), and publication names the files from the mark.

## The plan

The play target is the recording's `fast` camera box: the native policy's own estimate of where the play is, with
its cluster choice and breakaway detection (`docs/play-tracker-camera.md`). The plan replaces only the follower,
the stage that turns that target into a frame.

That box can be empty. It shrinks at its own speed, and where a step would take one edge past the other the
engine leaves it on that edge, with no width, until it grows again (`LivingBox::next_position`). Its height
has a floor in a Program run's settings; a recording from settings without one could hold a target of no
height, and the plan takes that the same way. Of 31 recordings one had such frames: two, one after the other,
where the box had come down from 641 px wide in 21 frames, and it was 2 px wide again at the next. The plan
takes an empty target as it takes a narrow one. The width the target needs comes from its other side, or is
the narrowest the plan comes to, and its centre is where the box is: the planned frame goes through those two
frames at the pace it has before and after them.

`PlanLookAhead` (`src/libs/tracking/LookAheadCamera.cpp`) plans the zoom, then the pan and the tilt for that zoom.
Each axis goes through the same four steps (`look_ahead::PlanAxis`).

1. A corridor: at each frame, the values the axis may take and still frame the play. For the zoom it is the width
   the target needs (its box scaled, grown to the frame's shape) less `zoom_tight` to plus `zoom_wide`. For the pan
   it is the centres within `hold` frame widths of where the target's centre will be `lead_seconds` later, that
   also keep `contain` of the target's box in the frame, inside the arena. Where the rules disagree the box wins
   over the hold zone, and the arena over both.
2. Holds. Every stretch of at least `min_hold_seconds` that one level fits is pinned to that level. Two holds with
   too little time between them for a move at `pan_speed` or `zoom_speed` each give up part of their ends, at most
   `hold_give` of their length, so the move between them is a ramp at that speed.
3. The shortest path through what is left (`look_ahead::TautString`): level where it can be, a straight glide
   where it cannot. The path knows no speed. A play that moves faster than the axis may is followed by a leg that
   is too fast, and a glide that is level in pixels is faster in frame widths where the frame narrows along it.
   `look_ahead::LimitSpeed` brings such a leg inside `pan_max_speed` or `zoom_max_speed` by spreading it over
   the time before and after it: the path leaves earlier and arrives later, at the fastest speed for the leg's
   own time and, before and after it, midway between the fastest speed and the path's own speed there, which is
   half the fastest speed beside a level path. The play runs ahead of the frame for a moment. The time comes
   from what is beside the leg, a hold included.
4. An ease, a Hann window `ease_seconds` wide, so a move starts and stops without a jerk. It changes a hold only
   within half a window of its ends. Then the fastest speed once more, for the little the ease moved past it,
   and for the pan and the tilt the arena's edge.

So a hold stays exactly level but for half a window at each end, unless a leg beside it was too fast. On the
three games below, of the holds longer than the ease's window the fastest speed takes the end of 51 to 94 of a
game's 501 to 746 for the zoom and of 36 to 78 of its 608 to 712 for the pan, at most 2.2 s of one hold, and for
the tilt of four of 615 in one game and of none in the other two. Of the frames in those holds further than
half a window from an end, 0.6 to 1.4% are off their level for the zoom and 0.1 to 0.3% for the pan. A probe
that repeats `PlanAxis`'s pinning measured that, outside the tree.

No step of the plan that comes out is faster than the fastest speed: between any two frames the zoom changes by
at most `zoom_max_speed` in the logarithm of the width a second, and the centre moves by at most `pan_max_speed`
frame widths a second, the frame width of a step being the mean of its two frames' widths. `look_ahead_camera_test`
checks that on every plan it asks for, and on the same play seen in a mirror. An earlier version narrowed the
corridor to what the fastest speed could
follow and applied no speed to the path: on the three games below its pan passed the cap on 137 to 344 frames
of a game, by up to 2.9%. With the speed applied to the path, narrowing the corridor as well changed no measure
of the table below by more than half a point, and it is gone.

A frame held still must not be bought with a wider shot, so the plan keeps the recorded camera's zoom.
`CalibrateLookAheadScale` looks, by bisection, for the target scale at which the geometric mean of the planned
widths equals that of the recorded `program` widths times `zoom`, over the frames of active play (at least
`active_play_tracks` tracked players, eight, which leaves intermissions out; every frame, in a recording that has
none). Over a whole game it finds one: the three games below are within 0.1%. A short recording can have none,
which [Limits](#limits) says more of. A recording whose
camera rows stop and start again is several stretches, each planned by itself: one scale serves them all, and the
frames that count are counted wherever they are. No planned frame is narrower than the narrowest recorded one
times `zoom`. That is a floor: on two of the three games below the narrowest planned frame is 6 and 13% wider
than it.

A recording made with rink-aware framing or with an earlier plan is planned the same way: its `fast` rows are the
native policy's in both.

## Settings

All under `rink.camera.look_ahead` in `configs/baseline.yaml`, which has no compiled-in fallback;
`ResolveLookAheadSettings` names the key it refuses: a value outside its range, a speed of nothing, a move's speed
above the fastest, and a fastest zoom above twice the fastest pan, with which a frame at the arena's edge could
not stay inside it within the pan's speed. Speeds are in frame widths a second and times in seconds, so none of
them goes through the motion scaling of `docs/camera-motion-scaling.md`.

| Key | Baseline | What it is |
| --- | --- | --- |
| `enabled` | `false` | Plan the camera for a run that replays tracks. |
| `hold` | 0.12 | The frame's centre stays within this share of its width (height, for the tilt) of where the target's centre will be `lead_seconds` later. Larger: longer holds, a play further off centre. |
| `contain` | 1.0 | The share of the target's box, about its centre, that the frame keeps where it is wide enough to. 0 removes the rule. |
| `zoom_tight`, `zoom_wide` | 0.15, 0.35 | How much narrower and wider than the play needs the frame may be. |
| `min_hold_seconds` | 2.0 | The shortest stretch that is held still. |
| `hold_give` | 0.4 | The share of its length a hold gives up, at either end, to the move that joins it to the next hold. |
| `pan_speed`, `pan_max_speed` | 0.25, 0.45 | Frame widths a second: the move between two holds that leave it no room, and the most between any two frames. The tilt has the pan's. |
| `zoom_speed`, `zoom_max_speed` | 0.2, 0.35 | The same for the zoom, in the logarithm of the width a second. The fastest is at most twice the pan's. |
| `ease_seconds` | 0.5 | Width of the easing window. |
| `lead_seconds` | 0.25 | The pan and tilt aim where the target will be this much later. |
| `zoom` | 1.0 | The planned camera's average width as a share of the recorded camera's. 0.9 is 10% tighter. |
| `active_play_tracks` | 8 | The recorded camera's width is averaged over the frames with at least this many tracked players. |

Only `enabled` has a control: in the desktop, and in the browser with HockeyMONWeb's companion change. The rest
are configuration, read at the next launch; the generated web contract leaves them out.

## Measurements

Planned against recorded, over active play, on the telemetry of three whole games at 59.94 fps, with the
baseline's settings: `look_ahead_camera_plan` made each plan. Still means that the frame's centre
and width change by less than a thousandth of a pixel from one frame to the next. A rush is a frame in which at
least half the skaters move the same way along the rink faster than 3% of its length a second, and its leader is
the skater furthest that way.

| Recorded → planned | `blackhawks-e1` | `caha-sdia-oilers` | `tv-14-2-p1` |
| --- | --- | --- | --- |
| Frames | 316,226 | 268,587 | 297,671 |
| Still, share of active play | 30.3% → 45.4% | 27.1% → 54.5% | 30.6% → 47.3% |
| In holds of two seconds or more | 10.5% → 36.1% | 6.2% → 45.4% | 8.9% → 38.4% |
| Stops a minute | 26.1 → 11.9 | 27.3 → 11.4 | 45.0 → 10.6 |
| Zoom reversals a minute | 12.1 → 6.1 | 12.8 → 5.1 | 11.7 → 5.8 |
| Pan acceleration, RMS (frame widths/s²) | 0.932 → 0.221 | 0.922 → 0.220 | 0.987 → 0.234 |
| Rush leader inside the frame | 78.6% → 93.5% | 83.7% → 94.6% | 77.0% → 91.0% |
| Tracked players inside the frame | 83.8% → 83.4% | 84.6% → 84.2% | 80.6% → 80.1% |
| Mean frame width (px) | 5,925 → 5,928 | 4,454 → 4,459 | 5,718 → 5,716 |
| Fastest pan, of `pan_max_speed` | 1.000 | 1.000 | 1.000 |
| Fastest zoom, of `zoom_max_speed` | 1.000 | 1.000 | 1.000 |
| Fastest tilt, of `pan_max_speed` | 1.000 | 0.730 | 0.539 |

The last three rows are each plan's fastest step, measured on the frames the tool prints. Those are the frames
a run shows: `PlanCamera` keeps each planned frame in single precision, and that rounding moves a step by a few
hundred-thousandths of the fastest speed. Before they are rounded to three places the largest of the nine numbers
is 1.000035.

The leader is in the frame more often because the path leaves a hold before the rush needs it to, and aims a
quarter of a second ahead. The share of players in the frame is the same at the same zoom: the gain is in how the
frame moves, not in what it shows.

The measures are computed outside the tree, by the scripts the planner was prototyped with, from each game's
published database. Two more games were tried and their databases cannot be replayed, so they cannot be planned:
one has lost a camera file, and the other's camera files changed after capture.

One game end to end, `blackhawks-e1`, through the application: a first pass recorded three minutes of telemetry
from 00:07:00, and a second replayed two minutes of it with the key on and recorded again. The plan took 1.1 s. By
the second run's own database its Program frame was still for 60.9% of the time, against 38.3% for the follower in
the same run (`program-native`), with a pan acceleration of 0.211 against 0.728 and a mean width of 6,828 px
against 6,945. The frames that run recorded are the ones `look_ahead_camera_plan` gives for the first pass's
recording, within 0.002 px.

To see a game's plan without a run:

```sh
bazelisk run --config=opt //src/libs/recording:look_ahead_camera_plan -- DATABASE GAME_ID [RUN_ID] > plan.csv
```

It prints `frame,left,top,width,height` for every recorded frame, from the rows a run reads and with the bundled
baseline's settings; a run plans with its own configuration's. A database that holds more than one run needs the
run named.

## Limits

* Recorded games only. A live game has no future to read. A bounded delay would give a live camera a few seconds
  of it; that is not built.
* The play target is the recording's. A change to the follower's tuning, the breakaway detector or the player
  filters since the recording does not reach the plan: record again to plan from a retuned target. The follower's
  own sliders have no effect on a planned frame.
* A replay cannot seek (`docs/telemetry-reuse.md`), so neither can a run with a planned camera.
* A `zoom` the arena cannot give is not refused. The arena bounds every frame, so past some value the plan is as
  wide as the arena lets it be throughout and its mean stays under the one asked for: at `zoom` 4, by 49 to 61%
  on the three games. From 0.8 to 1.25 the planned mean is within 0.1% of the one asked for.
* The planned mean width is not continuous in the target's scale: a hold takes one end or the other of the widths
  its doors share, and the mean jumps at the scale where one changes ends. On a recording of seconds the jump can
  pass over the width asked for, and the plan is then that much narrower or wider than the recorded camera: of
  4,000 ten-second windows of each of the three games planned as recordings of their own, 23 to 55 missed by 0.1%
  or more, the furthest by 8.4 to 13.4%; of 600 windows of three minutes, none to 11, the furthest by 0.8%. A whole
  game is within 0.1%.
* A runner from before the planned camera ignores the key, as it ignores any key it does not know: a job exported
  for the planned camera and run by such a runner publishes the follower's camera. A deployment installs the
  desktop and its runner together.
* Reading a game's camera rows cannot be cancelled once it has begun; Stop is answered when it ends.
* Two ways out of a save leave the window's controls unmarked though the game's settings are replaced, or can
  be: a publish that reports failure whose file the window then cannot read back, which may have replaced the
  file or not, and an inventory that cannot be refreshed right after a publish that did replace it, which the
  window reports as saved with the inventory not updated. The window marks none of its controls saved then, as
  before the planned camera, and takes the file to hold what it held. The next save can leave the key as that
  save wrote it; the box shows the file's value again once a save completes, and a change made after that is
  written.
* The shortest path is found by a walk that starts again at every bend. A stretch along which the path follows
  a floor or a ceiling that curves one way throughout costs time that grows with the square of its length. A
  game's corridor bends both ways every few seconds. Nothing bounds the time for a recording whose corridor does
  not.
* Camera Experiments shows a recording's planned frame as the recorded Program camera, and its trials still
  compute the follower. It has no control that plans a trial.
* AMD. The planner, the metadata, the replacement element and the play tracker build for both backends, and their
  tests run on both. The call that makes the plan is in the NVIDIA application, and the AMD launcher refuses
  `rink.camera.look_ahead.enabled` by name (`AmdProgramAdmission`) until the one application takes that call:
  `docs/gpu-backend-one-application-plan.md`.
* HockeyMON's Python runner does not read `telemetry.reuse` and has no planner. The desktop refuses a reuse launch
  on that backend, and the runner does nothing with the key.

## Tests

`look_ahead_camera_test` holds the planner: the shortest path against a relaxation reference on 300 random
corridors, the holds, what they give to the move between them and the speed of that move, the limit on the
path that comes out, what it does to a leg that is too fast and to a hold beside one, and the ease of what it
bends, the ease's window, a play that stays near, a slow drift followed in holds, a rush either way the frame
keeps up with and one faster than its cap, a frame that narrows or widens along a rush, a play that spreads or
draws together at once on samples that are not evenly spaced, the tilt in an arena that is not the frame's
shape, frames of 4:3, 1:1 and 2.39:1, the arena's edge while the frame stands, and each of its four edges while
the frame widens, a play that fills its frame, the share of the play's box the frame holds, the box against the
hold zone, the zoom calibration over the samples that count in one stretch and in several, one play read at
sixty and at ten samples a second and begun at other times, a thousand samples a second, a tilt at its cap, a
frame of one pixel, inputs that are no input, the settings against the real baseline, what a launch needs to
plan, the play tracker's typed private string that refuses one, and the switch a launch takes out of the play
tracker's settings under each of its spellings.
Every plan the test asks `PlanLookAhead` for goes through one helper, which checks the frame's shape, the
arena and the three fastest speeds, then plans the same play seen in a mirror, left for right and top for
bottom, under the same check, and requires the mirrored plan to be the play's own plan seen in the mirror,
frame for frame, within a millionth of a pixel: a move to the left and a tilt upwards take other passes of the
speed limit, and of the holds, than their opposites. The mirror keeps a frame's size, so a zoom in has cases of
its own: a frame that narrows along a rush, and a play that draws together.
`telemetry_replay_test` plans from a fixture database: it holds the plan to the recorded zoom over active play,
to the settings' number of players, to the narrowest recorded frame, a recording of two stretches to one
scale, a recording whose Program frame is 4:3 to that shape, a run that starts three seconds into its
recording to the plan of each of its own frames, a play that stands, plays in two corners of the arena, a play
that drops faster than the tilt may, a play target that is empty for a few frames, and each refusal. Every plan
it makes goes through one helper, which
reads the recording's rows for itself and checks: a planned frame for each recorded frame that has a play
target, and for no other; each planned frame finite, inside the recording's arena and of the recorded Program
frame's shape; the recorded play target's box inside its planned frame; and, from one planned frame to the
next, no pan, tilt or zoom faster than the settings' fastest on the recording's own times. Two plans are not
held to the box along one way, because their play moves faster than the camera may: the recording at a
thousand frames a second, across the arena, and the recording whose play drops, down it.
`planned_camera_meta_test`,
`telemetry_replay_element_test` and `planned_camera_live_test` follow a planned box from the reader to the
Program box the play tracker publishes, the run that stops when one is missing, the run that begins without
players, and the policy of one box that takes none. `playtracker_priv_init_test` holds the play tracker's
property. `telemetry_replay_controls_test` holds the checkbox, its launch option, its saved key, in the order
the window loads and saves, and the spellings it reads, `hstream_ui_test` the Play and the job export that are
refused beside rink framing, the stitched-only job that is not, settings written by hand that the window
saves as off, and the save after one whose durability went unconfirmed, `program_job_dialog_test` the Program
submission that is refused, and
`amd_program_admission_test` the AMD refusal.
