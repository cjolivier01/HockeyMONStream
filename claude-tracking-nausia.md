# Program camera that holds still: handoff

Session "tracking-nausia". Written 2026-12-07; the study ran 2026-12-06.

Revisions this refers to:

- hstream master `e97806bda` for the study. The camera code and its settings are unchanged through `22ea6a75a`.
- HockeyMON pinned at `64635db7` for the study.
- Branch `fix-camera-scaling` at `2d890b20f`, with HockeyMON `73303d12`, for the pull-request section.

This file is untracked in the primary checkout and is not meant to be committed.

## Where things stand

- This session did research and replay measurements only. It changed nothing in any repository.
- The hold-until-threshold behaviour the user wants already exists in the camera engine. Its settings defeat it.
- Zooming out is not an acceptable way to gain stillness or coverage; see the request. Compared at the same average zoom as today, on master, settings alone take the picture from still 29% of the time to about 45%, and a latched zoom (a small engine change) to about 50%, each for about one point of leading-skater coverage.
- The 60% first reported came with framing about 14% wider. It does not meet that constraint and is not the result to use.
- Since the study, the unit-scaling part of the recommendations was implemented and is open for review:
  - hstream: https://github.com/cjolivier01/HockeyMONStream/pull/569 (branch `fix-camera-scaling`, worktree `/home/colivier/src/hstream-camera-scaling`)
  - Companion PR: https://github.com/cjolivier01/HockeyMON/pull/259
  - Companion PR: https://github.com/cjolivier01/HockeyMONWeb/pull/198
- That work does not change the pan and zoom hold thresholds. It also changes how the camera behaves on the user's 59.94 fps games in ways measured below, which should be looked at on video before it merges.
- The debug overlay was then redesigned and the breakaway detector's settings made live, also open for review: https://github.com/cjolivier01/HockeyMONStream/pull/575, https://github.com/cjolivier01/HockeyMON/pull/260 and https://github.com/cjolivier01/HockeyMONWeb/pull/200. See Implemented, below.
- Still open: choosing hold thresholds at today's zoom, exposing them, the latched zoom, a soft stop, and look-ahead.

The branch carries its own short handoff, `docs/nausiating-tracking-handoff.md`, and `docs/camera-motion-scaling.md`. They describe the scaling work. This file carries the study's evidence, the replay harness, and the measurements of how the scaling interacts with the study.

## The request

The user's words, lightly trimmed: the play tracker "seems to zoom in and out and pan around mostly continuously ... this gives really good play coverage, ie the puck is rarely out of the camera box and we get decent zooming-in, but it can be a little nauseating. What is keeping it from kind of locking into a position or zoom until some threshold is met ... so that the picture can remain still some of the time, but also wouldn't want starts and stops to be too jerky." They asked for research only that day, and whether the behaviour is already written and "just configured badly".

A constraint the user added on 2026-12-07, after seeing the first results: "obviously zooming out can track the play better -- I could just zoom out enough so that the entire rink fits in the shot, in which case, the play would always be 'on camera'. But you wouldn't be able to see much detail, and parents wouldn't be able to see their kid's actions as clearly. So zooming in a lot less is not an acceptable solution."

So every setting has to be judged at the same zoom as today. A wider frame buys both coverage and stillness for nothing, and a comparison that lets the zoom drift proves nothing.

## How the camera works

The engine is HockeyMON's `hockeymon/csrc/play_tracker/`, pinned by `WORKSPACE.bazel`. hstream configures and steps it. Both GPU backends share it.

1. Each frame, the tracked players the camera is given are clustered (k-means with 2 and with 3 clusters). The union of the largest clusters is the raw target (`PlayTracker.cpp`).
2. The breakaway detector (`PlayDetector.cpp`) can move the target toward the leading skater and push the first box's speed.
3. The fast box (`current_roi`) chases the raw target under speed and acceleration limits. It has no hold logic.
4. The follower box (`current_roi_aspect`) is the 16:9 Program frame. It chases the fast box scaled by 1.45, and it has the hold logic:
   - Pan, "sticky translation" (`TranslatingBox.cpp`): freeze once the frame centre is near its target, release once the target is far enough away.
   - Zoom, "sticky sizing" (`ResizingBox.cpp`): a dead band around the current size, with a grow threshold and a shrink threshold. There is no latch: once outside the band the box moves only as far as the band's edge.
   - Both: acceleration limits, braking on a direction change, and a time-to-destination cap (speed is at most distance divided by N frames).
5. Settings flow from `configs/baseline.yaml` `rink.camera.*`, through `src/libs/tracking/ProgramCameraMapping.cpp` into a native tracker YAML, then `create_play_tracker_config()` and `adjust_config()` in `src/libs/tracking/ProgramCameraConfig.cpp`.

## Why it never settles (master)

Measured on four full games recorded at 59.94 fps. "One game" below means `caha-jr-gulls`.

1. **The zoom dead band is tiny, and the slider shrinks it.** The grow threshold is fixed at 5% of width (10% of height). The shrink threshold is 8% (10%) times a multiplier set by `rink.camera.zoom_in_aggressiveness` (`DsPlayTrackerZoomInThresholdMultiplier` in `src/gst-plugins/gst-playtracker/PlayTrackerRuntimeConfig.cpp`):

   | Slider | Shrink threshold, width / height |
   |---|---|
   | 0 | 16% / 20% |
   | 25 (shipped default) | 8% / 10% |
   | 64 | 4.3% / 5.3% |
   | 84 | 2.3% / 2.9% |
   | 100 | 0.8% / 1.0% |

   The user's saved games have the slider at 64, 76, 82, 84, 86 and 100 (four games). The play's extent wanders more than a few percent every few seconds, so zoom reverses 15 to 19 times a minute. The slider is the only zoom control in the UI (`src/libs/tracking/CameraControlSpecs.h`), so asking for a tighter picture removes the hold. Tightness itself is `rink.camera.follower_box_scale_width/height` (1.45) and `follower_box_min_height_ratio` (0.2), which no UI exposes.

2. **The pan hold stops short and stops dead.** The freeze distance is the frame width divided by `sticky_size_ratio_to_frame_width` (10), capped at the box's maximum speed times `sticky_translation_gaussian_mult` (5). The release distance is that times 1.33 (`unsticky_translation_size_ratio` 0.75, inverted when below 1). The test uses the two-dimensional distance, so the vertical offset that zooming creates uses up part of it. Measured on one game: the pan froze about 4% of the frame width from its target and released at about 5%, 54 times a minute. So the camera stops while the play is still moving and restarts almost at once. The freeze also sets the speed to zero in one frame: a typical pan accelerates for 0.6 s and then drops from 70 to 74% of its peak speed to nothing. That is the jerk.

3. **The breakaway detector fires on 31 to 33% of all frames** in every game, switching on and off about 78 times a minute on one game. Its threshold, `rink.camera.breakaway_detection.min_considered_group_velocity`, is 3 pixels per frame.

4. **Nothing in the native path scaled for frame rate or canvas size.** All timing was in frames and several limits in raw pixels. HockeyMON's Python configurator rescales; the native one did not. PR 569 addresses this.

5. **Ruled out:** the raw clustering target jumps by more than 10% of the frame width about 450 times a minute, but the fast box absorbs that. Median-filtering the target before the fast box (0.25 to 2 s) changed nothing.

## What settings do when the zoom is allowed to change (master)

This table does not hold the zoom equal. Every row after the first is wider, so none of them is acceptable as it stands. It is kept because it shows which setting does what. The next section is the one to use.

Mean of four games, active play only (frames with at least 8 camera input tracks, which drops intermissions):

| Settings | Fully still | In holds of 2 s or more | Stops and starts per min | Zoom reversals per min | Pan stop jolt | Frame width | Play region fully in frame | Median player off-frame |
|---|---|---|---|---|---|---|---|---|
| As recorded (slider 64 to 100) | 29% | 6% | 38 | 17 | 0.21 | 1.00x | 85% | 1.6% |
| Slider at 25 | 36% | 11% | 36 | 13 | 0.21 | 1.03x | 86% | 1.5% |
| Slider at 0 | 44% | 19% | 35 | 9 | 0.20 | 1.07x | 89% | 1.4% |
| Slider at 0, pan freeze 2% / release 16% | 44% | 24% | 27 | 9 | 0.11 | 1.07x | 85% | 1.5% |
| Hold settings | 60% | 48% | 19 | 3.6 | 0.09 | 1.14x | 85% | 1.5% |

"Hold settings" throughout this file means the first set tried, which frames about 14% wider:

- pan freeze at 2% of the frame width and release at 16%: `sticky_size_ratio_to_frame_width: 50`, `unsticky_translation_size_ratio: 8`
- zoom band: grow at +15% width (+20% height), shrink at 35% (40%), with the slider at 25 so its multiplier is 1

Reading the columns:

- Fully still: no pan and no zoom at all between consecutive frames. A looser "not visibly moving" threshold gave the same numbers.
- Pan stop jolt: the speed the picture loses in the last frame of a pan, 90th percentile, in frame widths per second.
- Play region fully in frame: the fast box as recorded on master lies horizontally inside the frame.
- Median player off-frame: the median horizontal position of the camera's input players is outside the frame.

More on the hold settings:

- Per game they gave 55 to 63% still and 40 to 51% of the time in holds of 2 s or more.
- Zoom speed (RMS) fell from 15.0 to 7.2% per second, and the time spent zooming from 62% to 21%. Pan speed (RMS) barely moved, 12.9 to 11.8% of the frame per second, because most of it is real play tracking.
- Significant pans fell from about 20 a minute to about 9. They became longer (1.4 s, 19 to 26% of the frame against 0.8 s and 10%) and ended from about 20% of peak speed instead of 70%.
- With the freeze at 2% the camera stops only once the play has nearly stopped. At a steady speed the frame trails its target by the time-to-destination times that speed, so it reaches a small freeze zone only when the play is slow. During a rush it keeps tracking.
- A hold needs slack around the play, which is where the wider frame comes from. Keeping today's tightness (box scale 1.25 instead of 1.45) still gave 56% still, but the play region was fully in frame 74% of the time. Scale 1.35 gave 58% still, 8% wider, 81%.
- Zoom band variants with the same pan settings: grow 20/25 with shrink 25/30 gave 55% still at 1.05x width and 80% in frame; grow 10/15 with shrink 35/40 gave 60% at 1.16x and 87%. Growing early protects coverage and shrinking lazily costs nothing, so the band should be asymmetric.

## At the same zoom as today (master)

Each row is replayed with the follower box scale chosen per game so that the average zoom equals the recording's: the geometric mean of the frame width over active play, within 0.2%. The share of time the frame is at least as tight as the recording's median stays at 50 to 52%. Mean of four games:

| Settings | Fully still | In holds of 2 s or more | Zoom reversals per min | Leading skater in frame on rushes | Median player off-frame | Play region fully in frame | Box scale |
|---|---|---|---|---|---|---|---|
| As recorded | 29% | 6% | 17 | 88.1% | 1.6% | 85% | 1.45 |
| Pan hold only (freeze 2%, release 16%) | 28% | 8% | 17 | 86.6% | 1.7% | 82% | 1.45 |
| Zoom band +10% / -15%, pan as shipped | 45% | 20% | 8 | 87.3% | 1.7% | 83% | 1.38 |
| Zoom band +10% / -15%, pan release 12% | 43% | 23% | 8 | 86.6% | 1.8% | 84% | 1.38 |
| Zoom band +15% / -20%, pan release 12% | 47% | 30% | 6 | 86.4% | 1.9% | 82% | 1.37 |
| Zoom band +15% / -35%, pan release 16% | 56% | 43% | 4 | 83.8% | 2.1% | 73% | 1.24 |
| Latched zoom 20% / 20%, pan release 12% | 49% | 35% | 8 | 87.1% | 1.8% | 82% | 1.42 |
| Latched zoom 25% / 25%, pan release 12% | 51% | 38% | 7 | 86.7% | 1.9% | 81% | 1.41 |
| Latched zoom 25% / 25%, pan release 16% | 54% | 42% | 7 | 85.5% | 1.9% | 77% | 1.40 |

The coverage columns are explained in the next section. What the table shows:

- At equal zoom, stillness is not free. A hold needs slack around the play, and at a fixed zoom that slack comes out of the margin at the frame's edges. The price here is one to four points of leading-skater coverage.
- A zoom band of +10% / -15% with the box scale lowered from 1.45 to about 1.38 gives 43 to 45% still for about one point. That is settings only.
- A latched zoom gives the best trade: about 50% still, and 35 to 38% of the time in holds of 2 s or more, for about one point. It needs an engine change, listed under the open code changes.
- A wide shrink threshold is the worst trade at equal zoom. It keeps the frame wide for long stretches, so the box scale has to drop to 1.24 to compensate, and coverage pays for it.
- The pan hold with a 16% release costs coverage and adds no stillness by itself, because zoom is what keeps the picture moving. A 12% release costs less. Its real benefit is the softer stop.
- The box scale that restores today's zoom depends on the slider the game was recorded with. 1.38 is the mean over these four games, which were at 64 to 100.

A latched zoom here means: hold the frame size until the size the target needs differs from it by more than a threshold, then travel all the way to the needed size under the existing speed and acceleration limits, and hold again. The shipped dead band instead stops at the band's edge, which leaves the frame as far off as the threshold allows. This is the literal form of "lock into a zoom until some threshold is met". The numbers come from a scratch copy of `ResizingBox.cpp` in which the sticky-sizing block was replaced by the logic below, driven by the recorded fast box. It is a prototype to show the logic, with file-level state for a single box, and is not in the appendix harness:

```cpp
const float aspect = 16.0f / 9.0f;
float max_w = std::min(config_.max_width, config_.max_height * aspect);
float min_w = std::max(config_.min_width, config_.min_height * aspect);
float need_w = std::clamp(std::max(dest_width, dest_height * aspect), min_w, max_w);
float need_h = need_w / aspect;
const float ratio = need_w / current_w;
if (!latch_moving) {
  if (ratio > 1.0f + latch_grow || ratio < 1.0f - latch_shrink) latch_moving = true;
} else if (std::abs(ratio - 1.0f) < 0.01f) {
  latch_moving = false;
}
state_.size_is_frozen = !latch_moving;
dw = need_w - current_w;
dh = need_h - current_h;
```

## How "in view" is measured

Nothing in the pipeline knows where the puck is. The detectors find people (player, goalie, official) and telemetry stores only those. Every coverage number in this file is a stand-in built from player boxes, and each has a weakness:

| Measure | What it is | Weakness |
|---|---|---|
| Play region fully in frame | The fast box recorded on master lies horizontally inside the frame | It is the camera's own target, so it cannot show that the target is right. Against a camera that changes the fast box or is slower, it partly measures "differs from master". |
| Median player off-frame | The median horizontal position of the camera's input players is outside the frame | The middle of the pack is not the puck. It is least sensitive on rushes and long passes, where the puck leads. |
| Leading skater in frame on rushes | On frames where at least half the tracked players move the same way along the rink at more than 3% of its length per second, the furthest of those movers in the direction of travel is horizontally inside the frame | It does not depend on any camera, but it is still a guess: the lead skater is often, not always, with the puck. |

All three are horizontal only. The third was added when the first two were questioned. Rush frames are 22% of active play. Mean of four games:

| Camera | Leading skater in frame, share of rush time | Rush time out of frame for 1 s or longer |
|---|---|---|
| Master, as recorded | 88% | 6% |
| Master with the hold settings (14% wider) | 88% | 7% |
| PR 569 units, same settings | 71% | 22% |
| PR 569 units with the hold settings (11% wider) | 70% | 23% |

The equal-zoom table above has the leading-skater measure for settings at today's zoom. Wherever this file says coverage is kept, it means the frame contains the camera's own target, the middle of the pack and the leading skater about as often. It does not mean the puck stays in view as often. The user's judgement from watching is the only evidence about the puck, and nothing here can confirm that a setting preserves it.

To measure it properly, mark the puck (or just the point of play) on a sample of frames in panorama coordinates and score camera paths against the marks in replay. Clicks on an existing Program video map back through that run's recorded crop box, though only where the old camera saw the puck.

## PR 569 and what it changes

What the three open pull requests implement, from the branch's documents and diff:

- A reference in the baseline, `rink.camera.motion_reference`: 6800 x 2337.5 pixels at 30 fps.
- Camera tuning is resolved in those reference units and converted once (`MotionScale` and `ScaleCameraMotion` in HockeyMON) using the unpadded bounding box of the rink mask and the delivered frame rate. With `sx` and `sy` the rink's width and height over the reference and `f` the frame rate over 30: distances scale by `sx` or `sy`, speeds by `sx/f`, accelerations by `sx/f^2`, frame counts by `f`.
- This covers both boxes' speed and acceleration limits, braking and time-to-destination frame counts, stop thresholds, and the breakaway detector's threshold, histories and catch-up.
- Zoom bands and framing ratios are dimensionless and are untouched. So is the zoom slider.
- NVIDIA and AMD both; new replay checkpoints are schema 2; live edits are converted once.

Of this session's suggestions it covers two: frame-rate-aware timing, and scaling the pixel thresholds including the breakaway one. It leaves the rest: the pan and zoom hold thresholds, separating tightness from the zoom slider, the soft stop, exposing the keys, a replay tool and look-ahead.

### Measured effect on the same four games

Replayed with the branch's HockeyMON code. Mean of four games, active play:

| Camera | Fully still | In holds of 2 s or more | Zoom reversals per min | Leading skater in frame on rushes | Median player off-frame | Play region fully in frame | Zoom against today |
|---|---|---|---|---|---|---|---|
| Master, as recorded | 29% | 6% | 17 | 88.1% | 1.6% | 85% | 1.00 |
| PR 569 units, same settings | 26% | 9% | 10 | 70.8% | 1.2% | 62% | 1.02 |
| PR 569 units, zoom band +10% / -15% and pan release 12%, at today's zoom | 38% | 26% | 5 | 67.4% | 1.4% | 61% | 1.01 |
| Master, zoom band +10% / -15% and pan release 12%, at today's zoom | 43% | 23% | 8 | 86.6% | 1.8% | 84% | 1.00 |

So the scaling makes motion gentler (zoom speed down about 40%, the pan stop jolt halved from 0.21 to 0.10, stops and starts down from 38 to 23 a minute) but does not make the camera hold. A zoom band and pan hold still add stillness on top of it.

Three things to check before it merges:

1. **The camera becomes about half as fast and trails twice as long on 59.94 fps games.** For `caha-jr-gulls` (rink mask 13810 x 4338, so `sx` 2.03, `sy` 1.86, `f` 2.0):

   | Follower box limit | Master | PR 569 |
   |---|---|---|
   | Maximum pan speed | 73.9 px/frame | 34.6 px/frame |
   | Pan acceleration | 1.0 px/frame^2 | 0.51 px/frame^2 |
   | Time-to-destination | 20 frames (0.33 s) | 40 frames (0.67 s) |

   The same time-to-destination applies to the fast box, and the two are in series. In replay the play region recorded on master was fully in frame 62% of the time instead of 85%. It stuck out by 5 to 8% of its own width on average (1.0 to 1.5% on master) and by 54 to 67% at the 99th percentile (20 to 30%). Doubling the speed and acceleration ratios did not bring it back, because the trailing comes from the time-to-destination cap. The median-player measure did not get worse. The leading-skater measure, which does not depend on any camera's target, agrees with the first: 71% of rush time in frame against 88%, and 22% of rush time in stretches of a second or more out of frame against 6%.

   This is the scaling doing what it was designed to do: a 60 fps game now behaves as a 30 fps game would have. But the coverage the user likes was produced by the old, twice-as-fast behaviour at 60 fps. Two of the three coverage measures show the loss and one does not. None of them sees the puck, so video has to confirm it. If today's responsiveness is wanted under the new units, the reference frame counts would need halving (for example `time_to_dest_speed_limit_frames: 10`) and the speed ratios doubling. That was not tested.

2. **The widest shot gets narrower.** `ScaleCameraMotion` sets each box's maximum height to the reference height times `sy`, which is the rink mask's height, where master used the full canvas height. At 16:9 that lowers the maximum frame width:

   | Game | Maximum frame width, master | PR 569 |
   |---|---|---|
   | `caha-jr-gulls` | 9138 | 7712 |
   | `caha-sdia-oilers` | 5317 | 4482 |
   | `caha-reign-1` | 10985 | 9474 |
   | `naphl-vipers` | 10971 | 9684 |

   On `caha-sdia-oilers`, a short canvas, the frame sat at that new maximum for more than half the game (its median width equals the cap) and the play region was fully in frame 52% of the time. Whether the cap is intended is a question for review. The branch's documents say crop bounds stay separate from motion geometry but do not mention maximum size.

3. **The breakaway detector still fires as often.** Its threshold is scaled by `sx/f`, which is about 1 on these games (a rink twice the reference width at twice the frame rate), so it is still about 3 pixels per frame, and the detector fired on 31 to 38% of frames. The scaling fixed the units, not the level.

Limits of these PR measurements:

- The harness mirrors `create_play_tracker_config()` at the branch head from reading the diff and calls the branch's own `ScaleCameraMotion`.
- Built against the new HockeyMON with identity units, it reproduces the four recordings exactly, as the old pin does.
- The scaled path is not validated against a real run, because no recording made with the branch build exists yet. The first thing to do is record a short run with it and check that the replay reproduces its `cameras` table.

## Braking, and the debug overlay (2026-12-07)

The user asked for a review of the play-tracking debug drawing and for a visual per setting. Trying to draw the brake turned up engine behaviour worth knowing first. Measured on the same four games, master units:

- The Program frame's brake on direction change never engages: 0 frames in four games. The frame's speed is capped at distance over the time-to-destination frames, so it is already slow by the time its target crosses to the other side, and the pan freeze stops it before that. `stop_on_dir_change_delay`, `cancel_stop_on_opposite_dir`, `stop_cancel_hysteresis_frames` and `stop_delay_cooldown_frames` therefore do nothing today. The zoom equivalents engage on 0.000% of frames as well.
- What happens instead is a hard stop. The Program frame loses more than 3 px/frame of pan speed in a single frame 31 to 53 times a minute (median 10 to 14 px/frame), almost all of it from the pan freeze. Zoom does it 6 to 8 times a minute, because a reversal below one sixth of the maximum speed sets the speed to zero outright.
- When a brake does run, it does not brake. Its per-frame deceleration goes through the acceleration limit (`adjust_speed` in `TranslatingBox.cpp` clamps it to `max_accel` times the position scale), so the speed barely falls, and what is left is zeroed when the frame count runs out. The fast box's overshoot brake runs 9 to 10 times a minute with an entry speed over 3 px/frame. On its last frame the box still has a median 73 to 79% of that speed, which is then dropped in one frame. The brake only triggers above one sixth of the maximum speed, and at shipped values that is already more than the acceleration limit can remove in the configured frames.
- `rink.camera.breakaway_detection.post_nonstop_stop_delay_count` is mapped onto the follower box, but the catch-up ("nonstop") window is only ever set on the fast box, so it never triggers.
- The outlier removal in clustering, which is hard-coded on, switches about 300 times a minute.
- The edge speed scale (`dynamic-acceleration-scaling`) holds the Program frame below half its speed and acceleration for 24 to 43% of each game.

What is drawn today all comes from `DsPlayTrackerDrawCpuToDisplayMeta` in `src/gst-plugins/gst-playtracker/PlayTrackerCtx.cpp`. The preview's Play layer and Camera Experiments reuse it.

- The pan freeze and release circles are drawn 1.41 times too large (`scale_ratio` is the square root of 2 at 1:1). They are centred on the frame but compared by eye with the fast box's centre, where the engine tests the clamped, edge-corrected target.
- The wanted size is a dashed box re-centred on the frame, beside grow and shrink boxes on both axes. Mostly one axis decides at a given moment: width for 89 to 98% of a game, height for the rest. That is not a rule of the engine, though; see the correction under Implemented below. While width governs, height is past its shrink threshold 86 to 99% of the time with nothing happening, and the drawing shows it anyway. While height governs, the height thresholds are the ones that control the zoom.
- The thick corners follow the engine's zoom-frozen flag. While height governs, that flag is set in only 14 to 20% of the frames where the size is actually still, so the corners go missing.
- Marker sizes are in panorama pixels (5 px dots, a 30 px breakaway ring) and disappear in the Stitched view. Line widths are screen pixels.
- The Play layer's snapshot carries rectangles, lines, arrows and circles only, so labels cannot reach the preview.
- Speed, what limits it, braking, cooldowns, the catch-up window, size clamps and the cancel flags are not drawn at all.

A proposal with a visual per setting, and animations rendered from the replayed state, went to the user in the session. The mock-ups are in `/tmp/camstudy-handoff/overlay-proposal/` (open `index.html`) and their scripts in `/tmp/camstudy-handoff/draw/` (`camdump.cpp` writes 66 state columns per frame, `render.py` draws). Neither survives a reboot. In short:

- the zoom dead band as translucent strips on the axis that sets the frame size (left and right edges, or top and bottom), with the wanted edge as a line
- the translucent cluster boxes kept as they are; the user finds them useful
- the pan freeze and release zones at true size, with the one that matters lit
- a speed arrow scaled by the time-to-destination frames, so its tip sits on the target when that setting is the limit
- a bar for every hard stop
- the brake's promised ramp as one tick per frame, with the actual speed beside it
- the breakaway vote as an arrow per skater and a bar with the required share marked

### Implemented (2026-12-07)

The overlay redesign and live breakaway controls merged into hstream master on 2026-12-07, and so did the unit scaling of PR 569. Whether the two companion PRs below have merged is for `gh pr view`.

- hstream: https://github.com/cjolivier01/HockeyMONStream/pull/575 (merged)
- Companion PR: https://github.com/cjolivier01/HockeyMON/pull/260 (engine API; branch `play-overlay-controls`, worktree `/home/colivier/src/hm-play-overlay`). hstream master pins a commit of this branch by hash: `04ec3893`, which has HockeyMON master with the scaling merged into it, and `6db5d844` once the follow-up below merges. The branch has to stay until the PR is merged.
- Companion PR: https://github.com/cjolivier01/HockeyMONWeb/pull/200 (browser contract; branch `play-controls`, worktree `/home/colivier/src/HockeyMOMWeb-play-controls`)
- Follow-up in hstream: branch `play-overlay-followup`, worktree `/home/colivier/src/hstream-play-overlay`; see "After the two merges" below.

What they do:

- `src/gst-plugins/gst-playtracker/PlayTrackerOverlay.*` builds the Play tracking layer; `docs/play-tracking-overlay.md` in that branch lists every mark and the setting it shows. The same drawing reaches the Program and Stitched previews, the browser preview and Camera Experiments. Camera positions are unchanged: the same boxes to nine significant digits on 18,001 replayed frames.
- The marks read the engine's values on each frame, so a live control changes the drawing on the next frame. Settings that are not live still need a restart; the table at the end of that document says which.
- The breakaway detector's five decision settings are live sliders on the Motion tab, in Camera Experiments and in the browser: skater speed (`min_considered_group_velocity`), group share (`group_ratio_threshold`), catch-up gain (`group_velocity_speed_ratio`), speed-limit scale (`scale_speed_constraints`) and nonstop frames (`nonstop_delay_count`). With the HockeyMON runner they apply at the next Play. No default changed.
- The engine gained `PlayTracker::set_breakaway_detection`, the vote behind each breakaway decision, and each box's report of what it steered toward (`ILivingBox::get_trace`, `get_sticky_translation_distance`).

A correction to what this file said above about zoom. It is not true that only one axis's thresholds matter. The engine grows the frame when either axis wants more than its grow threshold, and shrinks it only when both axes want less than their shrink thresholds; and the thresholds differ by axis (grow 5% of the width, 10% of the height; shrink 8% and 10%, before the slider scales them). After each axis steps at its own speed the engine restores 16:9 by growing the short side, so the axis that asks for the larger frame sets the size. On one recorded game an overlay that chose the axis from the wanted frame's shape marked the wrong axis on 10.9% of the frames where the size was changing. The overlay now draws the grow threshold on the axis nearer to growing and the shrink threshold on the axis holding the size up. That is one axis most of the time, as the figures above say.

Other things measured while doing it, on one game of 300 s at 59.94 fps:

- The frame's size changes on 66% of frames.
- The engine has a resize speed it cannot apply, because the size is at a limit, on 2.7% of frames.
- The Program frame loses most of its pan speed within one frame 41 times a minute, and the play region 83 times a minute.

How it was checked, and where the evidence is: `~/.hstream-parity/pr/play-overlay/` holds the logs named in the pull request (x86, ROCm on `rocky`, Jetson on `stubby`, the live X11 run on `mini`, the mutation script `hs-mutations.py` and its logs). Real preview captures of the new layer from the live run are in `e2e-966d69265-gb/` there; they show a real game and were not posted.

Found on the way and left alone:

- `//scripts:run_detector_precision_test` fails on master: `run.sh` defaults to the hockey-roles detector and the test's copy of the tree lacks that config.
- The x86-to-Jetson cross-build fails in 19 places on master on `meshy`; its sysroot's TensorRT headers do not match. The native build on `stubby` is fine.
- On untouched web master on `meshy`, 25 tests fail in a whole-suite run and 21 of them when run alone. One more, `should_bind_cached_verdict_to_its_supported_run[kind]`, is a race that errors about one run in four there.
- The private game copy `~/.hstream-parity/games-ui/caha-jr-gulls` stalls in rink-mask preparation in the live X11 check ("Cannot replace a completed stitched-output generation outside a pending calibration epoch"); not checked against master.
- `PlayDetector::update_tracks` adds to a `cumulative_velocity` it never initializes; nothing reads it.
- The review tool ran out of quota during round 1 on 2026-12-07 (it resets 2026-12-10); later rounds used other reviewers.

Not done, and worth considering next: switches for the overlay's parts, a hold track in the Camera Experiments timeline, live controls for the pan zones, the zoom band and the box scale, and live breakaway settings for the HockeyMON runner.

### After the two merges (2026-12-07)

PR 575 and PR 569 were written side by side and met on master. Four things followed.

- master stopped building. PR 575 had pinned the camera engine to its own branch, cut before the scaling, and the merge of PR 569 kept that pin. Commit `81e3934d3` pins the engine branch with HockeyMON master merged into it.
- The five live breakaway controls did not use the scaled units. Startup converts the skater speed, the catch-up gain and the nonstop frames for the rink width and the frame rate; a slider moved during playback, or a Camera Experiments trial, applied the number as typed. On the 59.94 fps games studied here that is twice the gain startup uses and half the nonstop frames. The skater speed came out about right there only because its two factors cancel: the rink is about twice the reference width and the frame rate about twice the reference rate. The follow-up converts a live change as startup does, and a test holds startup, live changes, sparse updates and a restored checkpoint to the same values on a rink and frame rate that differ from the reference.
- The overlay under scaled motion. The pan freeze test now divides a vertical offset by the rink's height factor over its width factor, so the two pan zones are ellipses on almost every game; master drew them as outlines with no fill. The follow-up fills the zone that matters, draws the ellipses with half the lines, puts the edge-speed marker across the rink mask's bounds, and counts the marks that last or reach a number of frames in the cadence of the settings, so they last as long and reach as far at any frame rate.

- The live desktop check failed on master. It moves the overshoot speed ratio slider to 1.25, and the scaling's conversion of that ratio refused anything above one, so the whole live update was refused; a configured ratio above one would also have stopped a scaled tracker from starting. The slider goes to two. The engine now converts any nonnegative ratio (`6db5d844` on the engine branch), and the follow-up pins it.

An ellipse costs more to draw than a circle, and Camera Experiments keeps every frame's marks: on the replayed 300 s passage the play marks take about 7.1 KB a frame with elliptical zones against 4.4 KB with circles (7.8 KB on master before the follow-up). Its 128 MiB bound on a drawing set is therefore reached sooner on recordings made with scaled motion.

The follow-up also has the fixes a second review of PR 575 asked for after it had merged: the legacy drawing surface failed a frame on a mark thinner than one output pixel; Camera Experiments lost the drawing's history at every recorded checkpoint and did not draw a replaced crop; a brake that follows a catch-up window was drawn from the wrong place; a skater that counts toward a breakaway could have no arrow.

## Settings to try

These are the settings-only row of the equal-zoom table. None of them was run through the real pipeline; they are replay results.

| What | Key | Value | Where it can be set today |
|---|---|---|---|
| Pan freeze at 2% | `rink.camera.sticky_size_ratio_to_frame_width` | 50 | canonical key: `~/.config/hstream-ui/defaults.yaml` or `--options=` |
| Pan release at 12% | `rink.camera.unsticky_translation_size_ratio` | 6 | same |
| Zoom slider | `rink.camera.zoom_in_aggressiveness` | 25, so its multiplier is 1 | UI slider; saved per game, so the game's value wins over defaults |
| Zoom grow threshold | `size-ratio-thresh-grow-dw`, `size-ratio-thresh-grow-dh` | 0.10, 0.15 | native keys only, on the `current_roi_aspect` entry of the tracker YAML |
| Zoom shrink threshold | `size-ratio-thresh-shrink-dw`, `size-ratio-thresh-shrink-dh` | 0.15, 0.20 | same |
| Tightness, to keep today's zoom | `rink.camera.follower_box_scale_width`, `follower_box_scale_height` | about 1.38 in place of 1.45 | canonical key, no UI |
| Breakaway level | `rink.camera.breakaway_detection.min_considered_group_velocity` | about 12 | canonical key |

Notes:

- The box scale has to be set together with the zoom band. The band alone makes the frame wider; the lower scale takes that back. Check the result against the zoom of an existing recording of the same game.
- The native zoom keys are read by `create_resizing_config()` and applied by `set_config_from_yaml()`, and the slider's multiplier is applied to the shrink pair afterwards. I read that path but did not run it end to end. The user's defaults point at a tracker file under `~/.config/hstream-ui/_hockeymon/hstream-ui/`, and the desktop writes a fresh copy from the configured base whenever tracker controls are saved, so whether hand-added keys survive a save is untested.
- The breakaway value of 12 is for master on a canvas about 15,000 pixels wide; there the tested value was the arena width divided by 1232. Under PR 569 the key is in reference units, and on these games the same number applies because `sx/f` is about 1. Raising it added about 6 points of stillness and cut pan motion by about 30% on master. It also changes what the camera aims at on a rush, and that cannot be judged without puck data.

## Code changes still open

Smallest first. Each touches the shared engine or configuration, so both GPU backends get it. The baseline must stay byte-identical with HockeyMON's copy, and UI changes need the Qt and web sides together.

1. Expose the zoom band and the box scale as baseline keys with a mapping in `ProgramCameraMapping.cpp`, as UI controls, and as Camera Experiments tuning (`DsPlayTrackerRuntimeTuning`), so they can be compared on real video. Make the slider change tightness instead of the dead band, or add a separate control.
2. A latched zoom in `ResizingBox.cpp`: hold, then travel to the size the target needs, then hold. It gave the best trade at equal zoom. The prototype logic is in the equal-zoom section. This is a HockeyMON change and a repin, and its thresholds need exposing like the band's.
3. Brake into the pan freeze instead of zeroing the speed. The engine already brakes over a set number of frames on direction changes (`begin_stop_delay` in `TranslatingBox.cpp`), and the published system closest to ours decelerates to rest the same way. Also a HockeyMON change.
4. Test the pan hold on horizontal distance, or per axis, so a zoom cannot release the pan. HockeyMON PR 259 changed the unequal-axis comparison; check what it does now before touching it.
5. Set the breakaway level, after looking at rushes on video.
6. Keep the replay as a tool in the repository, reporting the zoom beside every result. A whole game replays in about a second, so tuning can be scored. `ReplaySession::RunTrial` and `rink_camera_comparison` in `src/libs/playtracker_replay/` are the existing pieces.
7. Larger, and an architectural change: look-ahead. The published systems that viewers preferred plan 1 to 2 seconds ahead, and look-ahead is the one approach that can hold without slack, because it knows when it will have to move. Here the crop is decided in the same pass as detection and a stitched frame is about 300 MB, so frames cannot be buffered. It would need a second render pass that crops along a path computed offline from the telemetry the first pass already writes. Decide after seeing the settings on video.

An earlier version of this file advised against the latched zoom, citing the user study's preference for smooth zoom over stepped zoom. That was a misreading. The study's stepped zoom switches focal length instantly by field zone; a latched zoom moves under the same eased limits as today. Measured without holding the zoom equal it looked no better than a wide band; at equal zoom it is better.

## What the literature says

Read in full or in abstract during this session:

- Grundmann, Kwatra, Essa, CVPR 2011, https://research.google/pubs/auto-directed-video-stabilization-with-robust-l1-optimal-camera-paths/ : "the L2 optimized camera path always has some small non-zero motion", while an L1 path is made of static, constant-speed and ease-in/out segments. A smoothing filter cannot produce stillness; something has to decide to hold.
- MediaPipe AutoFlip path solver, https://github.com/google/mediapipe/blob/master/mediapipe/examples/desktop/autoflip/quality/kinematic_path_solver.proto : `min_motion_to_reframe` with separate lower and upper thresholds, `reframe_window`, `max_velocity`, in degrees and seconds. The same shape as our freeze and release.
- Unity Cinemachine, https://docs.unity3d.com/Packages/com.unity.cinemachine@2.3/manual/CinemachineAimComposer.html : a dead zone where "the camera ignores any movement of the target", a soft zone, damping, look-ahead.
- Gaddam et al., ACM TOMM 2015, http://home.simula.no/~paalh/publications/files/tomm2015-cameraman.pdf : soccer, a crop from a stitched panorama, 47 viewers. A dead-zone camera that decelerates to rest scored 4.00 with smooth zoom and 1.77 with stepped zoom; a camera with 1 second of look-ahead and smoothing, which also stays static instead of creeping, scored 5.87 and 4.36. In a second study both look-ahead versions beat an expert operator. Only the look-ahead camera had future data.
- Carr, Mistry, Matthews, ACM MM 2013, https://la.disneyresearch.com/wp-content/uploads/Hybrid-Robotic-Virtual-Pan-Tilt-Zoom-Cameras-for-Autonomous-Event-Recording-Paper.pdf : hysteresis "produces a dramatic improvement in purposeful camera movement", but "incorporating hysteresis into a zero latency system is difficult because switching from one state to another may generate a discontinuous plan". They run it on a 1 to 2 second delay with a polynomial ease in and out.
- Chen, Bao, Zhao, So, Ergonomics 2016, https://pubmed.ncbi.nlm.nih.gov/26280175/ : for expanding and contracting motion, frequency made no difference to sickness at constant speed; speed did. Score comfort by speed, speed changes and reversals.
- Diels and Howarth, Human Factors 2013, https://doi.org/10.1177/0018720812469046 : sickness "peaked between 0.2 and 0.4 Hz" for the same kind of motion. The 2016 result above qualifies it.
- Bubka et al. 2007, https://pubmed.ncbi.nlm.nih.gov/17484340/ : expanding motion (zooming in) is more provocative than contracting. Bubka et al. 2006, https://pubmed.ncbi.nlm.nih.gov/16909874/ : changing speed is worse than steady speed.

Reported by a literature sweep and not opened by me:

- Chen, Le, Carr, Yue, Little, CVPR 2016: "fluid movements that maintain adequate framing are preferable to erratic motions that constantly pursue perfect composition."
- Genius Sports, CVPRW 2020: a basketball system that is "almost steady" in half-court play; raters praised the steadiness and criticised "lagging behind in long passes". That is the thing to watch for on a test clip.
- BBC WHP 169: viewers of HDTV sports reported nausea as the picture alternated between sharp when stationary and smeared when panning.

Not found: any study comparing zoom oscillation directly with lateral pan.

## Not established

- Puck coverage. Telemetry has no puck, so all three coverage measures are player-based.
- What the breakaway detector contributes on real rushes.
- How any of this looks. No clip was rendered.
- Games at 30 fps. All four are 59.94 fps.
- The PR 569 path of the harness against a real run of that build.

## Suggested order of work

1. Record a short run with the PR 569 build and check that the replay reproduces it.
2. Render a few minutes of one game copy three ways: master, PR 569, and the zoom band with the lower box scale. Check first that the third is as zoomed in as the first. Watch rushes for trailing and the widest shots for the new size cap. Never run against a real game directory; an abort locks it.
3. Decide the two PR questions above (trailing, maximum size) before or alongside the merge.
4. Then the open code changes in order.

## Reproducing the measurements

Sources are in the appendix: `camreplay.cpp`, `extract.py`, `camstudy.py`. They were rebuilt and rerun from a clean directory before this file was written. Scratch copies and the extracted data are in `/tmp/camstudy-handoff` and `/tmp/camstudy`, which will not survive a reboot.

Recordings used, all read with `mode=ro&immutable=1`:

| Game | Database | Length | Canvas | Slider |
|---|---|---|---|---|
| `caha-jr-gulls` | `~/Videos/caha-jr-gulls/caha-jr-gulls_telemetry-1.db` | 77 min | 15256 x 5140 | 84 |
| `caha-sdia-oilers` | `~/Videos/caha-sdia-oilers/caha-sdia-oilers_telemetry-1.db` | 75 min | 11363 x 2991 | 64 |
| `caha-reign-1` | `~/Videos/caha-reign-1/caha-reign-1_telemetry-4.db` | 80 min | 15939 x 6179 | 100 |
| `naphl-vipers` | `~/Videos/naphl-vipers/naphl-vipers_telemetry-7.db` | 96 min, 12% intermission | 13589 x 6171 | 82 |

Steps:

```sh
# 1. Extract, 2 to 3 minutes per game.
python3 extract.py ~/Videos/caha-jr-gulls/caha-jr-gulls_telemetry-1.db games/caha-jr-gulls

# 2. Build against the HockeyMON a checkout has fetched. The symlink is bazel-<checkout directory name>.
HM=$(readlink -f ~/src/hstream/bazel-hstream/external/hm)
PT=$HM/hockeymon/csrc/play_tracker; KM=$HM/hockeymon/csrc/kmeans
g++ -O2 -std=c++17 -DNDEBUG -fopenmp -w -I"$HM" -I"$KM" camreplay.cpp \
  "$PT"/{BoxUtils,LivingBox,LivingBoxImpl,ResizingBox,TranslatingBox,PlayTracker,PlayDetector,PlayerSTrack}.cpp \
  "$KM"/{kmeans,omp_kmeans,seq_kmeans,wtime}.cpp -o camreplay

# PR 569 units: the branch checkout's HockeyMON, MotionScale.cpp and -DHM_MOTION_SCALE.
HM=$(readlink -f ~/src/hstream-camera-scaling/bazel-hstream-camera-scaling/external/hm)
PT=$HM/hockeymon/csrc/play_tracker; KM=$HM/hockeymon/csrc/kmeans
g++ -O2 -std=c++17 -DNDEBUG -fopenmp -w -DHM_MOTION_SCALE -I"$HM" -I"$KM" camreplay.cpp \
  "$PT"/{BoxUtils,LivingBox,LivingBoxImpl,ResizingBox,TranslatingBox,PlayTracker,PlayDetector,PlayerSTrack,MotionScale}.cpp \
  "$KM"/{kmeans,omp_kmeans,seq_kmeans,wtime}.cpp -o camreplay569

# 3. Run. The first prints how closely the replay matches the recording.
python3 camstudy.py ./camreplay games/caha-jr-gulls
python3 camstudy.py ./camreplay569 games/caha-jr-gulls --scaled
```

What to expect:

- `caha-jr-gulls` on master units: "fast max 0.0000 px, program max 0.0088 px, frames over 1 px: 0". Then 27.0% still as recorded; 44.3% for "zoom band, box scale 1.38" at zoom 1.00; 60.5% for "hold settings (wider)" at zoom 0.88.
- The other games match to 0.016 px and 0.13 px. `caha-reign-1` is an older recording: 0.4% of its frames differ by more than a pixel, and its statistics are identical.
- `caha-jr-gulls` with `--scaled`: 21.2% still with the recorded settings.
- The `leaderIn%` column for `caha-jr-gulls`: 89.7 as recorded, 88.3 for the zoom band at today's zoom, 76.2 with `--scaled` and the recorded settings.
- The `zoom` column is the average zoom against the recording. Compare rows only where it is 1.00.

Limits of the harness:

- `-DNDEBUG` is required; production builds are optimised and the engine asserts otherwise.
- It replays one seek and reset segment, assumes the GoPro camera profile, and does not model absolute motion overrides or rink-aware framing.
- `camstudy.py` changes only the follower box's hold keys and its scale. The latched zoom is not in it. `camreplay` applies the time-to-destination and resizing keys to both boxes, as the canonical mapping does.

## Tried and not worth repeating

All on master units, mostly one game:

- Widening the pan freeze zone (to a quarter of the frame, cap lifted): fewer pan reversals, but the stop jolt rose from 0.19 to 0.53 and stillness barely moved. Shrink the freeze and widen the release instead.
- Slowing the follower (time-to-destination 40 or 60 frames, half the speed and acceleration): softer stops but less stillness, because moves take longer.
- Median-filtering the cluster target: no gain, with or without the hold settings.
- The first "hold settings" (zoom band +15% / -35%, pan release 16%): the best numbers when the zoom is allowed to drift, the worst trade at equal zoom.

## Appendix: harness sources

### camreplay.cpp

```cpp
// camreplay: offline replay of the Program camera policy (scratch study tool, not part of any build).
//
// Drives the pinned HockeyMON PlayTracker (cluster -> fast box -> follower box) with the camera
// inputs a run recorded in its telemetry database (table replay_tracks), configured the way
// src/libs/tracking/ProgramCameraConfig.cpp create_play_tracker_config()/adjust_config() does.
//
// usage: camreplay TRACKS.f32 OUT.f32 key=value ...
//   TRACKS.f32  float32 rows: sample, left, top, right, bottom, tracking_id (by sample, then ordinal)
//   OUT.f32     float32 rows of 16 per sample:
//               cluster l,t,r,b | fast l,t,r,b | program l,t,r,b | breakaway | tracks | pan frozen | zoom frozen
#include "hockeymon/csrc/play_tracker/LivingBoxImpl.h"
#include "hockeymon/csrc/play_tracker/PlayTracker.h"
#ifdef HM_MOTION_SCALE  // HockeyMON at or after 73303d12 (hstream PR 569): reference units + MotionScale
#include "hockeymon/csrc/play_tracker/MotionScale.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using namespace hm;
using namespace hm::play_tracker;

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: camreplay TRACKS.f32 OUT.f32 key=value ...\n");
    return 2;
  }
  // Defaults are the shipped baseline (zoom aggressiveness 25 is zoom_mult 1).
  std::map<std::string, double> p = {
      // Required: arena box and sample range of the recording.
      {"arena_l", 0}, {"arena_t", 0}, {"arena_r", 0}, {"arena_b", 0}, {"first_sample", 0}, {"last_sample", 0},
      // Only with -DHM_MOTION_SCALE and scaled=1: unpadded rink-mask box, source fps and the baseline reference.
      {"scaled", 0}, {"rink_l", 0}, {"rink_t", 0}, {"rink_r", 0}, {"rink_b", 0}, {"fps", 0},
      {"ref_w", 6800}, {"ref_h", 2337.5}, {"ref_fps", 30},
      // adjust_config(): camera "GoPro" is 200. hstream never sets fps-speed-scale, so it is 1.
      {"camera_max_speed", 200}, {"fps_scale", 1},
      {"max_speed_ratio_x", 1}, {"max_speed_ratio_y", 1}, {"max_accel_ratio_x", 1}, {"max_accel_ratio_y", 1},
      // Canonical keys that ProgramCameraMapping copies to BOTH boxes.
      {"ttd_frames", 20}, {"ttd_stop", 0.25},
      {"rs_stop_delay", 4}, {"rs_cancel", 1}, {"rs_cancel_hyst", 10}, {"rs_cooldown", 2},
      {"rs_ttd_frames", 10}, {"rs_ttd_stop", 0.25},
      // Follower (Program) box only.
      {"stop_delay", 10}, {"cancel", 1}, {"cancel_hyst", 2}, {"cooldown", 2}, {"post_nonstop", 6},
      {"sticky_ratio", 10}, {"gauss_mult", 5}, {"unsticky", 0.75},        // pan freeze / release
      {"scale_w", 1.45}, {"scale_h", 1.45}, {"min_height_ratio", 0.2},    // framing tightness
      {"grow_dw", 0.05}, {"grow_dh", 0.1}, {"shrink_dw", 0.08}, {"shrink_dh", 0.1}, {"zoom_mult", 1},  // zoom band
      {"dyn_accel", 1}, {"angle", 0},
      // Player selection and the breakaway detector.
      {"ignore_largest_count", 1}, {"ignore_oversized", 0}, {"oversized_percent", 100}, {"min_tracked", 4},
      {"min_group_velocity", 3}, {"group_ratio", 0.5}, {"group_speed_ratio", 0.3}, {"scale_constraints", 3},
      {"nonstop", 2}, {"overshoot_stop_delay", 6}, {"overshoot_scale", 0.7},
  };
  for (int i = 3; i < argc; ++i) {
    const char* eq = std::strchr(argv[i], '=');
    const std::string key = eq ? std::string(argv[i], eq - argv[i]) : std::string(argv[i]);
    if (!eq || !p.count(key)) {
      std::fprintf(stderr, "camreplay: unknown or malformed argument %s\n", argv[i]);
      return 2;
    }
    p[key] = std::atof(eq + 1);
  }
  const BBox arena(p["arena_l"], p["arena_t"], p["arena_r"], p["arena_b"]);
  const long first = p["first_sample"], last = p["last_sample"];
  if (arena.right <= arena.left || arena.bottom <= arena.top || first <= 0 || last < first) {
    std::fprintf(stderr, "camreplay: arena_l/t/r/b, first_sample and last_sample are required\n");
    return 2;
  }
  const bool scaled = p["scaled"] != 0;
  // PR 569 resolves tuning against the reference rink and converts it afterwards; before it, the arena box.
  const BBox tuning = scaled ? BBox(0, 0, p["ref_w"], p["ref_h"]) : arena;
  const float scale = scaled ? 1.0f : float(p["fps_scale"]);
  const float csx = std::max(tuning.width() / float(p["camera_max_speed"]), 12.0f);
  const float csy = std::max(tuning.height() / float(p["camera_max_speed"]), 12.0f);
  const float cax = 1.0 / scale, cay = 1.0 / scale;
  auto shared = [&](AllLivingBoxConfig& c) {
    c.max_speed_x *= float(p["max_speed_ratio_x"]);
    c.max_speed_y *= float(p["max_speed_ratio_y"]);
    c.max_accel_x *= float(p["max_accel_ratio_x"]);
    c.max_accel_y *= float(p["max_accel_ratio_y"]);
    c.max_speed_w *= float(p["max_speed_ratio_x"]);
    c.max_speed_h *= float(p["max_speed_ratio_y"]);
    c.max_accel_w *= float(p["max_accel_ratio_x"]);
    c.max_accel_h *= float(p["max_accel_ratio_y"]);
    c.max_width = tuning.width();
    c.max_height = tuning.height();
    c.arena_box = arena;
    c.arena_angle_from_vertical = p["angle"];
    c.time_to_dest_speed_limit_frames = p["ttd_frames"];
    c.time_to_dest_stop_speed_threshold = p["ttd_stop"];
    c.resizing_stop_on_dir_change_delay = p["rs_stop_delay"];
    c.resizing_cancel_stop_on_opposite_dir = p["rs_cancel"] != 0;
    c.resizing_stop_cancel_hysteresis_frames = p["rs_cancel_hyst"];
    c.resizing_stop_delay_cooldown_frames = p["rs_cooldown"];
    c.resizing_time_to_dest_speed_limit_frames = p["rs_ttd_frames"];
    c.resizing_time_to_dest_stop_speed_threshold = p["rs_ttd_stop"];
  };

  PlayTrackerConfig cfg;
  cfg.no_wide_start = true;
  cfg.min_tracked_players = p["min_tracked"];
  cfg.ignore_largest_bbox = p["ignore_largest_count"] != 0;
  cfg.ignore_largest_bbox_count = p["ignore_largest_count"];
  cfg.ignore_oversized_bboxes = p["ignore_oversized"] != 0;
  cfg.oversized_bbox_percent = p["oversized_percent"];
  cfg.ignore_outlier_players = true;
  cfg.ignore_left_and_right_extremes = false;
  cfg.play_detector.fps_speed_scale = scale;
  cfg.play_detector.min_considered_group_velocity = p["min_group_velocity"];
  cfg.play_detector.group_ratio_threshold = p["group_ratio"];
  cfg.play_detector.group_velocity_speed_ratio = p["group_speed_ratio"];
  cfg.play_detector.scale_speed_constraints = p["scale_constraints"];
  cfg.play_detector.nonstop_delay_count = p["nonstop"];
  cfg.play_detector.overshoot_stop_delay_count = p["overshoot_stop_delay"];
  cfg.play_detector.overshoot_scale_speed_ratio = p["overshoot_scale"];
  {
    AllLivingBoxConfig c;  // fast box ("current_roi"): follows the raw cluster box
    c.name = "current_roi";
    c.max_speed_x = csx * 1.5 / scale;
    c.max_speed_y = csy * 1.5 / scale;
    c.max_accel_x = cax * 1.1 / scale;
    c.max_accel_y = cay * 1.1 / scale;
    c.max_speed_w = csx * 1.5 / scale / 1.8;
    c.max_speed_h = csy * 1.5 / scale / 1.8;
    c.max_accel_w = cax * 1.1 / scale;
    c.max_accel_h = cay * 1.1 / scale;
    c.min_height = 10;
    c.stop_resizing_on_dir_change = false;
    c.stop_translation_on_dir_change = false;
    c.sticky_sizing = false;
    c.sticky_translation = false;
    c.dynamic_acceleration_scaling = 0;
    shared(c);
    cfg.living_boxes.push_back(c);
  }
  {
    AllLivingBoxConfig c;  // follower box ("current_roi_aspect"): the 16:9 Program frame
    c.name = "current_roi_aspect";
    c.max_speed_x = csx / scale;
    c.max_speed_y = csy / scale;
    c.max_accel_x = cax / scale;
    c.max_accel_y = cay / scale;
    c.max_speed_w = csx / scale / 1.8;
    c.max_speed_h = csy / scale / 1.8;
    c.max_accel_w = cax / scale;
    c.max_accel_h = cay / scale;
    c.min_height = tuning.height() * p["min_height_ratio"];
    c.stop_resizing_on_dir_change = true;
    c.stop_translation_on_dir_change = true;
    c.sticky_sizing = true;
    c.sticky_translation = true;
    c.dynamic_acceleration_scaling = p["dyn_accel"];
    c.stop_translation_on_dir_change_delay = p["stop_delay"];
    c.cancel_stop_on_opposite_dir = p["cancel"] != 0;
    c.cancel_stop_hysteresis_frames = p["cancel_hyst"];
    c.stop_delay_cooldown_frames = p["cooldown"];
    c.post_nonstop_stop_delay_count = p["post_nonstop"];
    c.sticky_size_ratio_to_frame_width = p["sticky_ratio"];
    c.sticky_translation_gaussian_mult = p["gauss_mult"];
    c.unsticky_translation_size_ratio = p["unsticky"];
    c.scale_dest_width = p["scale_w"];
    c.scale_dest_height = p["scale_h"];
    c.size_ratio_thresh_grow_dw = p["grow_dw"];
    c.size_ratio_thresh_grow_dh = p["grow_dh"];
    c.size_ratio_thresh_shrink_dw = p["shrink_dw"] * p["zoom_mult"];
    c.size_ratio_thresh_shrink_dh = p["shrink_dh"] * p["zoom_mult"];
    c.fixed_aspect_ratio = 16.0 / 9.0;
    shared(c);
    cfg.living_boxes.push_back(c);
  }

  if (scaled) {
#ifdef HM_MOTION_SCALE
    const BBox rink(p["rink_l"], p["rink_t"], p["rink_r"], p["rink_b"]);
    ScaleCameraMotion(cfg, MotionScale::FromReference(rink, p["fps"], p["ref_w"], p["ref_h"], p["ref_fps"]), rink, arena);
#else
    std::fprintf(stderr, "camreplay: scaled=1 needs a build with -DHM_MOTION_SCALE against the newer HockeyMON\n");
    return 2;
#endif
  }

  FILE* in = std::fopen(argv[1], "rb");
  if (!in) {
    std::perror("camreplay: open tracks");
    return 1;
  }
  std::vector<float> data;
  float buf[6000];
  size_t got;
  while ((got = std::fread(buf, sizeof(float), 6000, in)) > 0)
    data.insert(data.end(), buf, buf + got);
  std::fclose(in);
  const size_t rows = data.size() / 6;

  PlayTracker tracker(arena, cfg);
  std::vector<float> out;
  out.reserve(size_t(last - first + 1) * 16);
  size_t r = 0;
  for (long s = first; s <= last; ++s) {
    std::vector<size_t> ids;
    std::vector<BBox> boxes;
    while (r < rows && long(data[6 * r]) < s)
      ++r;
    for (; r < rows && long(data[6 * r]) == s; ++r) {
      boxes.emplace_back(data[6 * r + 1], data[6 * r + 2], data[6 * r + 3], data[6 * r + 4]);
      ids.push_back(size_t(data[6 * r + 5]));
    }
    const float count = ids.size();
    const PlayTrackerResults res = tracker.forward(ids, boxes);
    const BBox& c = res.final_cluster_box;
    const BBox& f = res.tracking_boxes.at(0);
    const BBox& g = res.tracking_boxes.at(1);
    const auto follower = tracker.get_live_box(1);
    const bool breakaway = res.play_detection && res.play_detection->breakaway_target_bbox.has_value();
    const float row[16] = {
        c.left, c.top, c.right, c.bottom, f.left, f.top, f.right, f.bottom, g.left, g.top, g.right, g.bottom,
        float(breakaway), count, float(follower->get_translation_state().translation_is_frozen),
        float(follower->get_resizing_state().size_is_frozen)};
    out.insert(out.end(), row, row + 16);
  }
  FILE* o = std::fopen(argv[2], "wb");
  if (!o) {
    std::perror("camreplay: open output");
    return 1;
  }
  std::fwrite(out.data(), sizeof(float), out.size(), o);
  std::fclose(o);
  return 0;
}
```

### extract.py

```python
#!/usr/bin/env python3
"""Copy what the camera replay needs out of a published telemetry database, read-only.

usage: extract.py GAME_telemetry-N.db OUT_DIR
Writes OUT_DIR/data.npz (recorded fast and program boxes, frame times, camera input tracks) and
OUT_DIR/meta.json (run configuration, arena box, rink-mask box). Takes 2-3 minutes for a full game over NFS.
"""
import json, os, sqlite3, sys
import numpy as np

db, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
con = sqlite3.connect(f"file:{db}?mode=ro&immutable=1", uri=True)  # no locks, no journal: safe on a published file
cur = con.cursor()
run, effective, samples = cur.execute("select run_id, effective_config, sample_count from runs").fetchone()
cams = {
    role: np.array(cur.execute(
        "select sample_id, left, top, width, height from cameras where run_id=? and role=? order by sample_id",
        (run, role)).fetchall(), dtype=np.float64)
    for role in ("fast", "program")
}
frames = np.array(cur.execute(
    "select sample_id, pts_ns, track_count from frames where run_id=? order by sample_id", (run,)).fetchall(), dtype=np.float64)
arena = cur.execute(
    "select arena_left, arena_top, arena_right, arena_bottom, count(*) from replay_frames where run_id=? group by 1,2,3,4",
    (run,)).fetchall()
tracks = np.array(cur.execute(
    "select sample_id, left, top, right, bottom, cast(tracking_id as integer) from replay_tracks "
    "where run_id=? order by sample_id, ordinal", (run,)).fetchall(), dtype=np.float64)
roles = [r[0] for r in cur.execute("select distinct role from cameras where run_id=?", (run,))]
rink = None
try:  # unpadded rink-mask bounds in canvas pixels: what PR 569 scales camera units by
    import cv2
    width, height, mask = cur.execute("select width, height, mask from geometries where run_id=?", (run,)).fetchone()
    image = cv2.imdecode(np.frombuffer(mask, np.uint8), cv2.IMREAD_UNCHANGED)
    ys, xs = np.nonzero(image if image.ndim == 2 else image[..., 0])
    sx, sy = width / image.shape[1], height / image.shape[0]
    rink = [float(xs.min() * sx), float(ys.min() * sy), float((xs.max() + 1) * sx), float((ys.max() + 1) * sy)]
except Exception as error:  # the replay of master does not need it
    print("rink-mask box not extracted:", error)
np.savez_compressed(os.path.join(out, "data.npz"), fast=cams["fast"], program=cams["program"], frames=frames, tracks=tracks)
json.dump(dict(db=db, run=run, effective=effective, arena=arena, rink=rink, roles=roles, samples=samples),
          open(os.path.join(out, "meta.json"), "w"), indent=1)
print(os.path.basename(db), "samples", samples, "camera roles", roles, "arena", arena, "rink", rink, "tracks", tracks.shape)
```

### camstudy.py

```python
#!/usr/bin/env python3
"""Replay extracted games through camreplay and print stillness and coverage for a few settings.

The zoom column is the average zoom relative to the recording. Compare rows only at the same zoom.

usage: camstudy.py CAMREPLAY_BINARY GAME_DIR [GAME_DIR ...] [--scaled]
GAME_DIR holds data.npz and meta.json from extract.py. --scaled replays with PR 569's unit conversion and needs a
binary built with -DHM_MOTION_SCALE against the newer HockeyMON.
"""
import json, os, subprocess, sys, tempfile
import numpy as np, yaml

def zoom_multiplier(aggressiveness):  # DsPlayTrackerZoomInThresholdMultiplier in PlayTrackerRuntimeConfig.cpp
    return 2.0 - aggressiveness / 25.0 if aggressiveness <= 25 else 1.0 - (aggressiveness - 25) / 75.0 * 0.9

def runs(mask):  # starts and lengths of consecutive True stretches
    d = np.diff(np.concatenate([[0], mask.astype(np.int8), [0]]))
    starts = np.where(d == 1)[0]
    return starts, np.where(d == -1)[0] - starts

def turning_points(x, threshold):  # direction reversals, ignoring wiggles smaller than threshold
    count, extreme, direction = 0, x[0], 0
    for v in x:
        if direction >= 0:
            if v > extreme:
                extreme = v
                if direction == 0 and v - x[0] >= threshold: direction = 1
            if direction == 0 and x[0] - v >= threshold:
                direction, extreme = -1, v
                continue
            if direction == 1 and extreme - v >= threshold:
                count, direction, extreme = count + 1, -1, v
        if direction < 0:
            if v < extreme: extreme = v
            elif v - extreme >= threshold: count, direction, extreme = count + 1, 1, v
    return count

class Game:
    def __init__(self, directory, binary, scaled=False):
        self.dir, self.binary = directory, binary
        z = np.load(os.path.join(directory, "data.npz"))
        self.meta = json.load(open(os.path.join(directory, "meta.json")))
        P, F, frames, tracks = z["program"], z["fast"], z["frames"], z["tracks"]
        assert (np.diff(P[:, 0]) == 1).all(), "recording has seek or reset gaps; replay one segment at a time"
        box = lambda a: np.stack([a[:, 1], a[:, 2], a[:, 1] + a[:, 3], a[:, 2] + a[:, 4]], 1)
        self.recorded, self.fast = box(P), box(F)
        self.first, self.last, self.n = int(P[0, 0]), int(P[-1, 0]), len(P)
        seconds = frames[:, 1] / 1e9
        self.fps = (len(seconds) - 1) / (seconds[-1] - seconds[0])
        cfg = yaml.safe_load(self.meta["effective"])["play-tracker"]
        follower = [b for b in cfg["live-boxes"] if b.get("name") == "current_roi_aspect"][0]
        assert all(b.get("hstream-motion-overrides") is None for b in cfg["live-boxes"]), "absolute motion overrides are not modelled"
        assert len(self.meta["arena"]) == 1, "arena changed during the run"
        arena = self.meta["arena"][0]
        self.aggressiveness = int(cfg.get("zoom-in-aggressiveness", 25))
        g = follower.get
        self.params = dict(
            arena_l=arena[0], arena_t=arena[1], arena_r=arena[2], arena_b=arena[3], first_sample=self.first, last_sample=self.last,
            ttd_frames=g("time-to-dest-speed-limit-frames"), ttd_stop=g("time-to-dest-stop-speed-threshold"),
            rs_stop_delay=g("resizing-stop-on-dir-change-delay"), rs_cancel=int(bool(g("resizing-cancel-stop-on-opposite-dir"))),
            rs_cancel_hyst=g("resizing-stop-cancel-hysteresis-frames"), rs_cooldown=g("resizing-stop-delay-cooldown-frames"),
            rs_ttd_frames=g("resizing-time-to-dest-speed-limit-frames"), rs_ttd_stop=g("resizing-time-to-dest-stop-speed-threshold"),
            stop_delay=g("stop-translation-on-dir-change-delay"), cancel=int(bool(g("cancel-stop-on-opposite-dir"))),
            cancel_hyst=g("cancel-stop-hysteresis-frames"), cooldown=g("stop-delay-cooldown-frames"),
            post_nonstop=g("post-nonstop-stop-delay-count"), sticky_ratio=g("sticky-size-ratio-to-frame-width"),
            gauss_mult=g("sticky-translation-gaussian-mult"), unsticky=g("unsticky-translation-size-ratio"),
            scale_w=g("scale-dest-width"), scale_h=g("scale-dest-height"), dyn_accel=float(g("dynamic-acceleration-scaling", 1.0)),
            angle=float(g("arena-angle-from-vertical", 0.0)), zoom_mult=zoom_multiplier(self.aggressiveness),
            max_speed_ratio_x=cfg["max-speed-ratio-x"], max_speed_ratio_y=cfg["max-speed-ratio-y"],
            max_accel_ratio_x=cfg["max-accel-ratio-x"], max_accel_ratio_y=cfg["max-accel-ratio-y"],
            min_height_ratio=cfg["follower-box-min-height-ratio"],
            ignore_largest_count=int(cfg.get("ignore-largest-bbox-count", 1)) if cfg.get("ignore-largest-bbox", True) else 0,
            ignore_oversized=int(bool(cfg.get("ignore-oversized-bboxes", False))), oversized_percent=cfg.get("oversized-bbox-percent", 100),
            min_group_velocity=cfg["min-considered-group-velocity"], group_ratio=cfg["group-ratio-threshold"],
            group_speed_ratio=cfg["group-velocity-speed-ratio"], scale_constraints=cfg["scale-speed-constraints"],
            nonstop=cfg["nonstop-delay-count"], overshoot_stop_delay=cfg["overshoot-stop-delay-count"],
            overshoot_scale=cfg["overshoot-scale-speed-ratio"])
        if scaled:
            rink = self.meta["rink"]
            self.params.update(scaled=1, rink_l=rink[0], rink_t=rink[1], rink_r=rink[2], rink_b=rink[3], fps=self.fps)
        self.tracks_file = os.path.join(directory, "tracks.f32")
        if not os.path.exists(self.tracks_file):
            tracks.astype(np.float32).tofile(self.tracks_file)
        index = tracks[:, 0].astype(np.int64) - self.first
        keep = (index >= 0) & (index < self.n)
        self.track_frame, t = index[keep], tracks[keep]
        self.track_x = (t[:, 1] + t[:, 3]) / 2
        self.count = np.bincount(self.track_frame, minlength=self.n).astype(np.int64)
        order = np.lexsort((self.track_x, self.track_frame))
        starts = np.concatenate([[0], np.cumsum(self.count)])
        middle = (starts[:-1] + (self.count - 1) // 2).clip(0, max(len(self.track_x) - 1, 0))
        self.median_player_x = self.track_x[order][middle]
        # Rush frames and their leading skater: a stand-in for where a rush is heading that does not depend on any camera.
        rink = self.meta.get("rink")
        length = rink[2] - rink[0] if rink else (arena[2] - arena[0]) / 1.08
        ids = t[:, 5].astype(np.int64)
        by_track = np.lexsort((self.track_frame, ids))
        xs, fs, ids = self.track_x[by_track], self.track_frame[by_track], ids[by_track]
        k = int(round(self.fps * 0.5))                              # speed over the last half second
        speed = np.full(len(xs), np.nan)
        same = (ids[k:] == ids[:-k]) & (fs[k:] - fs[:-k] == k)
        speed[k:][same] = (xs[k:][same] - xs[:-k][same]) / 0.5      # pixels per second along the rink
        moving = 0.03 * length                                      # over 3% of the rink length per second
        right, left = speed > moving, speed < -moving
        timed = np.bincount(fs, weights=~np.isnan(speed), minlength=self.n)
        to_right = (np.bincount(fs, weights=right, minlength=self.n) >= 0.5 * timed) & (timed >= 6)
        to_left = (np.bincount(fs, weights=left, minlength=self.n) >= 0.5 * timed) & (timed >= 6) & ~to_right
        furthest_right = np.full(self.n, -np.inf); np.maximum.at(furthest_right, fs[right], xs[right])
        furthest_left = np.full(self.n, np.inf); np.minimum.at(furthest_left, fs[left], xs[left])
        self.rush = to_right | to_left
        self.leader_x = np.where(to_right, furthest_right, np.where(to_left, furthest_left, np.nan))

    def replay(self, **overrides):
        """N x 16: cluster 0:4, fast 4:8, program 8:12, breakaway 12, tracks 13, pan frozen 14, zoom frozen 15."""
        params = dict(self.params); params.update(overrides)
        out = tempfile.mktemp(suffix=".f32")
        subprocess.run([self.binary, self.tracks_file, out] + [f"{k}={v}" for k, v in params.items()], check=True)
        result = np.fromfile(out, dtype=np.float32).reshape(-1, 16).astype(np.float64)
        os.unlink(out)
        return result

    def metrics(self, program, min_tracks=8, eps=1e-3):
        """Over active play (frames with at least min_tracks camera input tracks)."""
        active = self.count >= min_tracks
        l, t, r, b = program.T
        w, cx, cy = r - l, (l + r) / 2, (t + b) / 2
        dcx, dcy, dw = np.diff(cx), np.diff(cy), np.diff(w)
        a1 = active[1:]
        minutes = a1.sum() / self.fps / 60
        still = (np.abs(dcx) < eps) & (np.abs(dcy) < eps) & (np.abs(dw) < eps) & a1
        starts, lengths = runs(still)
        seconds = lengths / self.fps
        pan_starts, _ = runs(np.abs(dcx) < eps)
        ok = (pan_starts > 0) & a1[np.minimum(pan_starts, len(a1) - 1)]
        stop = np.abs(dcx[pan_starts[ok] - 1]) / w[pan_starts[ok]] * self.fps
        overhang = np.maximum(0, l - self.fast[:, 0]) + np.maximum(0, self.fast[:, 2] - r)
        return {
            "still%": still.sum() / a1.sum() * 100,                       # no pan and no zoom between frames
            "hold2s%": lengths[seconds >= 2].sum() / a1.sum() * 100,      # time inside still stretches of 2 s or more
            "stops/min": len(lengths) / minutes,
            "zoomRev/min": turning_points(np.log(w)[active], 0.02) / minutes,
            "panRev/min": turning_points((cx / np.median(w))[active], 0.02) / minutes,
            "medWidth": float(np.median(w[active])),
            "panStop": float(np.percentile(stop, 90)) if len(stop) else float("nan"),  # speed lost in a pan's last frame, frame-widths/s
            "zoomRMS%/s": float(np.sqrt((np.diff(np.log(w))[a1] ** 2).mean()) * self.fps * 100),
            "panRMS%/s": float(np.sqrt(((dcx / w[:-1])[a1] ** 2).mean()) * self.fps * 100),
            "playIn%": (overhang[active] <= 1).mean() * 100,              # recorded fast box horizontally inside the frame
            "playerOff%": (np.abs(self.median_player_x - cx)[active] / w[active] > 0.5).mean() * 100,
            # leading skater of a rush horizontally inside the frame, share of rush frames
            "leaderIn%": ((self.leader_x >= l) & (self.leader_x <= r))[self.rush & active].mean() * 100,
        }

HOLD = dict(sticky_ratio=50, unsticky=8, zoom_mult=1, grow_dw=0.15, grow_dh=0.20, shrink_dw=0.35, shrink_dh=0.40)
BAND = dict(zoom_mult=1, grow_dw=0.10, grow_dh=0.15, shrink_dw=0.15, shrink_dh=0.20)   # zoom band +10% / -15%
PAN = dict(sticky_ratio=50, unsticky=6)                                                 # pan freeze 2%, release 12%

def average_width(game, program):  # geometric mean frame width over active play: the average zoom
    return float(np.exp(np.log((program[:, 2] - program[:, 0])[game.count >= 8]).mean()))

def at_recorded_zoom(game, **settings):
    """Replay with the follower box scale chosen so the average zoom equals the recording's.

    Zooming out buys coverage and stillness for free, so settings are only comparable at the same zoom."""
    target, low, high = average_width(game, game.recorded), 1.0, 1.7
    for _ in range(12):
        scale = (low + high) / 2
        program = game.replay(scale_w=scale, scale_h=scale, **settings)[:, 8:12]
        width = average_width(game, program)
        if abs(width / target - 1) < 0.002:
            break
        low, high = (low, scale) if width > target else (scale, high)
    return scale, program

if __name__ == "__main__":
    scaled = "--scaled" in sys.argv
    args = [a for a in sys.argv[1:] if a != "--scaled"]
    for directory in args[1:]:
        game = Game(directory, args[0], scaled)
        print(f"\n{os.path.basename(game.meta['db'])}: {game.n} frames at {game.fps:.2f} fps, zoom aggressiveness {game.aggressiveness}"
              + (", PR 569 units" if scaled else ""))
        base = game.replay()
        if not scaled:
            error = np.abs(base[:, 8:12] - game.recorded).max(axis=1)
            print(f"replay vs recording: fast max {np.abs(base[:, 4:8] - game.fast).max():.4f} px, "
                  f"program max {error.max():.4f} px, frames over 1 px: {(error > 1).sum()}")
        rows = [("as recorded", game.recorded), ("replay, recorded settings", base[:, 8:12])]
        scale, program = at_recorded_zoom(game, **BAND)
        rows.append((f"zoom band, box scale {scale:.2f}", program))
        scale, program = at_recorded_zoom(game, **BAND, **PAN)
        rows.append((f"zoom band + pan hold, {scale:.2f}", program))
        rows.append(("hold settings (wider)", game.replay(**HOLD)[:, 8:12]))
        keys = list(game.metrics(game.recorded))
        recorded_width = average_width(game, game.recorded)
        print(f"{'':28s}{'zoom':>8s}" + "".join(f"{k:>12s}" for k in keys))
        for name, program in rows:
            m = game.metrics(program)
            zoom = recorded_width / average_width(game, program)    # 1.00 is the recording's zoom; below 1 is zoomed out
            print(f"{name:28s}{zoom:8.2f}" + "".join(f"{m[k]:12.2f}" for k in keys))
```
