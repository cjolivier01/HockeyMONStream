# How the Program camera decides where to point

This is the decision logic of the play-tracker camera: the three boxes, what
moves each one, and which setting governs which behaviour. It exists because
the same mechanisms keep getting rediscovered from the source, and because
several of them are not where you would look for them.

Two neighbouring documents cover different ground. `docs/play-tracking-overlay.md`
describes what the debug overlay draws, which is the fastest way to see these
rules acting on a real frame. `docs/camera-motion-scaling.md` covers the
conversion from reference units to a particular rink and frame rate. Values
live in `configs/baseline.yaml` under `rink.camera`; this page names settings
but does not restate their numbers.

The engine is HockeyMON's, pinned as `@hm`
(`hockeymon/csrc/play_tracker/`). The application resolves its configuration
in `src/libs/tracking/ProgramCameraConfig.cpp` and
`src/libs/tracking/ProgramCameraMapping.cpp`.

Camera subject selection first ranks all tracked people by bounding-box area.
The referee/goalie switches then remove their roles, and the largest-count filter
uses only the still-eligible members of the original largest N. It does not
replace an excluded ref with a smaller skater. Size filtering preserves three
eligible subjects before the independent percentage filter. NVIDIA, AMD and
Camera Experiments share this selection through `CameraRoleFilter.h` and
HockeyMON's `PlayerSizeFilter.h`; see [player size filtering](player-size-filtering.md).

## The three stages

Each frame produces three boxes in order, and each is the next one's
destination.

**The cluster**, from `PlayTracker::forward`. k-means over the tracked boxes'
centres at k=2 and k=3, the largest cluster from each, one horizontal outlier
dropped when there are more than three boxes, and the union of the two
results. Fewer than four tracked ids and the target becomes the whole arena
instead — `min_tracked_players` is compiled in at `PlayTracker.h:23` and
cannot be configured. The breakaway detector may replace this target outright;
see below.

**The fast box** (`current_roi`), chasing the cluster. No pan hold, no zoom
dead band, no fixed aspect, and 1.5x the speed and 1.1x the acceleration of
the follower. This is the box the breakaway detector commands.

**The follower** (`current_roi_aspect`), chasing the fast box, scaled by
`follower_box_scale_width`/`_height` about its centre and locked to 16:9. Its
output is the Program crop: results are attached in reverse order so the last
box carries `class_id == kPlayBoxClassIdBase`, which is what `playcropper`
selects.

`adjust_config` in `ProgramCameraConfig.cpp` treats the last box differently
from the rest — that one function is where the follower acquires its dead
bands, its 16:9 constraint, its edge-dependent speed scaling and its minimum
height. Everything a live-box YAML map sets is re-applied afterwards, so any
key present there overrides what `adjust_config` derived.

Within a box, zoom is decided before pan, both from the same destination.

A run that replays a recording's tracks can show a camera planned over the whole
recording instead of the follower (`rink.camera.look_ahead.enabled`). The cluster
and the fast box are then what they are without it, and the planned frame takes
the follower's place in the results after the step; the follower still steps, and
its box is recorded as `program-native`. Nothing on this page about the
follower's motion applies to a planned frame. See
[look-ahead camera](look-ahead-camera.md).

## Translation: two independent speed limits

This is the part most often got wrong. `TranslatingBox` caps the camera's
speed **twice**, and for ordinary distances the second one is what binds.

The **ceiling** is `max_speed_x`, derived from the arena width and the camera
profile and then multiplied by `max_speed_ratio_x`.

The **time-to-destination cap** is `|distance| / time_to_dest_speed_limit_frames`
(`TranslatingBox.cpp:264-298`). It is the tighter of the two whenever the
distance is under `frames x max_speed_x`. With the shipped follower settings
that is about 612 reference pixels, **9% of the reference rink width** — and
since the pan hold radius is at most 255 reference pixels, 42% of that,
*every* approach into the hold is governed by the cap and never by the
ceiling.

The practical consequence: in that range, changing `max_speed_x` or its ratio
changes nothing at all. Changing `time_to_dest_speed_limit_frames` changes
everything. Both products are frame-rate independent, because the frame count
scales by `f` and the speed by `1/f`.

Three guards on the cap are worth knowing. It is skipped when the setting is
zero, when the distance is zero, and — importantly — when the velocity's sign
disagrees with the distance's. A box that is braking or overshooting is never
clamped by it, which is why it does not interfere with a stop. There is **no
nonstop guard**: the cap applies during a breakaway catch-up exactly as at any
other time. (The resize copy of this code does have an extra condition; the
translation one does not.)

`time_to_dest_stop_speed_threshold` is a snap-to-zero: close enough and slow
enough, the speed becomes exactly zero rather than creeping.

## The pan hold

The follower freezes when its destination is near enough, and unfreezes at a
larger radius. Both radii come from `get_sticky_translation_sizes`:

```
sticky = min( box_width / sticky_size_ratio_to_frame_width ,
              max_speed_x / translation_step * sticky_translation_gaussian_mult + edge_term )
release = sticky * (1 / unsticky_translation_size_ratio)      when that ratio is below 1
```

The distance is Euclidean after dividing the vertical offset by
`translation_y_scale`, so one radius governs both axes. The edge term is small
and grows linearly toward the arena ends; the function computing it is named
"gaussian" but is linear.

Two things follow that surprise people.

**Raising the speed widens the hold.** `max_speed_x` is a term of the freeze
radius. Raise it and the camera both moves faster and sits still over a larger
offset. That only applies while the speed term is the binding half of the
`min`; below a follower width of about 2550 reference pixels the box-width
term wins and the speed has no effect on the hold at all. Both regimes are
reachable in normal play.

**A box against an arena edge can freeze with the play far away.** The
per-axis edge zeroing clears `total_diff` as well as the speed, so the hold
radius is then compared against the remaining axis alone.

## Direction-change braking

When the requested direction opposes the current velocity, the follower brakes
rather than reversing. The sequence: skip entirely while in a nonstop window;
require no brake already running and no cooldown; require the speed to be at
least one sixth of the ceiling, below which the box counts as stopped. Then
either a timed brake over `stop_translation_on_dir_change_delay` frames with a
fixed per-frame decrement, or, if that is zero, immediate damping.

A running brake can be cancelled by an opposite input, optionally only after
`cancel_stop_hysteresis_frames` *consecutive* such frames; cancelling starts
`stop_delay_cooldown_frames` before another brake may trigger. While braking,
the decrement replaces the input-derived acceleration entirely.

All five of these keys are mapped to the **follower only**. The fast box uses
the engine defaults, which means it only ever takes the immediate-damping
branch, and a brake placed on it by the breakaway detector cannot be cancelled
early.

## Zoom

Thresholds are fractions of the *current* box, recomputed every frame, and the
rule between the axes is asymmetric:

| what crosses its threshold | result |
|---|---|
| width, either direction | resizes |
| height, growing | resizes |
| height, shrinking, width unchanged | **frozen** |
| neither | frozen |

So growth needs one axis, either of them; **shrink needs the width axis**. A
height-only shrink demand is discarded. This comes from `prioritize_width_thresh`,
which is always true on this path.

`zoom_in_aggressiveness` scales **only the two shrink thresholds**, and only on
the follower. It does not affect how readily the camera zooms out. The four
`size_ratio_thresh_*` values themselves are struct defaults — they are not in
`configs/baseline.yaml` and no configuration can reach them.

How tight the frame gets is `follower_box_scale_width`/`_height`, not the
aggressiveness slider. The **Frame size vs play** control edits both axes
together in Program and Camera Experiments. This control always reaches the
follower, independently of the motion target selectors; the fast box keeps its
configured scale. Program applies it to the running tracker. Experiments
recalculate the prepared trajectory and refresh the current sample through a
new presentation generation, retaining playback position. A paused experiment refreshes
the same inspected frame. Larger ratios widen the requested view; arena and
minimum-size constraints still apply. Live ratios survive native checkpoints.
`follower_box_min_height_ratio` sets the tightest zoom,
and through 16:9 also the narrowest box, and through the box-width term also
the smallest possible pan hold.

The 16:9 constraint only ever *grows* a box: the deficient axis is enlarged and
neither is reduced. A box that then exceeds the arena is shrunk on both axes by
one common factor, preserving the aspect.

## What breakaway detection actually does

The detector tracks each player's velocity from the box anchor point and
decides whether a qualifying share of them is moving the same way along x.
Only `dx` is tested.

When it fires, two things happen, and the second is the one that matters:

**The target moves.** The destination becomes the cluster box re-centred
between its own centre and the extreme qualifying player in the direction of
travel. `breakaway_edge_bias` picks the point: 0 leaves it on the cluster, 1
puts it on that player, and 0.5 is the midpoint this used before the value was
configurable. The box keeps the cluster's size either way — the bias moves the
target, it does not resize it.

That last point bounds what the setting can do. When the tracked group is
spread wider than the follower can display, the frame cannot hold both ends,
and moving its centre only trades which end is lost. Raising the bias does not
help there and is measurably slightly worse.

**One box gets a speed command — the fast box.** Every method of the adjuster
interface targets `living_boxes_.at(0)`. The 16:9 follower that becomes the
Program crop is never addressed directly; it reacts only by chasing the fast
box. Which command depends on whether the fast box's centre has already passed
that extreme player: if not, a catch-up acceleration of
`group_velocity.dx * group_velocity_speed_ratio` plus a nonstop window; if so,
an overshoot brake over `overshoot_stop_delay_count` frames, or multiplicative
damping by `overshoot_scale_speed_ratio` when that count is zero.

There is no neutral case. On every frame where a group is detected, the fast
box is either accelerated or braked.

Note that the shipped `overshoot_stop_delay_count` is non-zero, which makes
`overshoot_scale_speed_ratio` dead unless something tunes the count to zero at
runtime.

## Units

`ScaleCameraMotion` is applied exactly once, last. `docs/camera-motion-scaling.md`
owns the detail; the short version is that pixel distances and speeds are
reference-rink units and get converted, frame counts are reference frames and
get converted, and ratios and thresholds expressed as fractions are
dimensionless and do not.

Two deliberate exceptions: `max_width`/`max_height` are **image** pixels and are
only clamped, because the widest shot is bound by the picture rather than by
the ice; `min_width`/`min_height` do convert, because how tight the camera may
zoom is a fraction of the ice.

## Couplings worth knowing before changing a value

1. `max_speed_x` widens the pan hold as well as raising the speed — but only
   above a follower width of about 2550 reference pixels.
2. Below about 612 reference pixels of travel, the time-to-destination cap
   governs and `max_speed_x` is irrelevant.
3. `zoom_in_aggressiveness` touches shrink only. Zoom-out readiness is not
   configurable at all.
4. `breakaway_edge_bias` reaches the camera only on frames where the vote
   passes. The vote is re-decided every frame with no memory, so on a passage
   where it fires intermittently the bias applies to that fraction of frames
   and the speed caps average the rest away.
5. `scale_speed_constraints` relieves the speed clamp, but nothing reads the
   speed before the box's own step re-clamps it the same frame. Only its
   acceleration half survives — roughly a 4x kick toward an unchanged ceiling.
6. `post_nonstop_stop_delay_count` is mapped to the follower, but nonstop
   windows are only ever set on the fast box, so the shipped value is inert
   unless runtime tuning is explicitly applied to the fast box.
7. The fast box has no cancellable braking: those keys are follower-only.
8. `dynamic_acceleration_scaling` scales both the acceleration and speed
   ceilings down near the arena ends, with a one-frame 4x escape hatch when the
   demanded move exceeds a quarter of the arena width.
9. `max_speed_y` hits a floor of 12 at the reference height, so the camera
   profile does not affect vertical speed. Note also that a *larger* profile
   number gives a *slower* camera — it is a divisor.
10. Enlarging the follower's destination by `follower_box_scale_*` and then
   clamping it edge-wise pulls its centre inward near the arena ends.
11. `follower_box_min_height_ratio` sets three things at once: tightest zoom,
    narrowest box through 16:9, and smallest possible pan hold.
12. Too few tracked players sends the camera to the **rink** rectangle, not the
    padded crop arena.

## Oddities found while writing this

Recorded so they are not rediscovered as bugs, and so a future change knows
what it is standing on. None is fixed here.

- `min_tracked_players` and the four `size_ratio_thresh_*` are compiled-in
  defaults, which the repository guidelines forbid: no configuration can reach
  them.
- `clamp_box(start_bbox, arena_box)` in `PlayTracker::forward` discards its
  result and has no effect.
- `max_lost_track_age` is converted and serialized but never read.
- `arena_angle_from_vertical` is consumed as radians while its source default
  looks like degrees. In practice the configurator zeroes it whenever NONA
  leveling is applied, which disables the correction, so this is latent.

## How to measure a change

Do not reason about these interactions; replay them. `RinkCameraComparison.cpp`
already does this headlessly through `ReplaySession`, which reads the recorded
launch configuration out of the database rather than mirroring it.

A scratch harness that compiles the pinned engine's `play_tracker` sources plus
`kmeans` with g++ and mirrors `create_play_tracker_config` works too, and is
how the figures in `configs/baseline.yaml`'s camera comments were measured. Be
careful what you claim for it. Against the December 8 recording its per-frame
error on the Program box is a median of 1.9 pixels, 21 at the 90th percentile
and 1091 at worst, with two thirds of frames over a pixel. That is not a
defect: the camera is a closed loop, so one pixel of difference flips a pan
hold or a zoom band and the trajectories separate before re-converging. It
does mean a replay cannot be used to claim what a real run did frame by
frame. Aggregate statistics over a whole game are stable, and a differential
sweep — one binary, one setting changed — is sound regardless. Earlier
revisions of this page claimed a fraction of a pixel; that figure came from a
different run and binary pairing and did not survive rechecking.

Two traps when reading those databases: put `run_id` in every `WHERE` clause
or a range scan over a 2 GB file takes minutes, and remember that archive time
zero is `playback.start_seconds` into the recording, so reproducing a moment
seen in an archive needs that offset added.

Useful measures, all computable from the recorded `program` camera and the
tracked boxes: mean frame width as the zoom, the share of frames with no
movement as stillness, pan velocity as a percentage of frame width per second
split between settled play and rushes, the share of frames clipping the main
group of players, and how far the camera sits ahead of that group along the
rush direction. Coverage figures are player-based stand-ins — the telemetry
has no puck, so none of them measures whether the puck was in frame.

## Keeping this current

Update this page in the same change that alters the stages, what drives each
box, which box a setting reaches, the unit class of a setting, or any of the
couplings above. A change that only moves a value belongs in
`configs/baseline.yaml`'s comments, not here.

State mechanisms, not numbers: derived figures here are for the shipped
configuration at the time of writing and will drift. Where a number is load
bearing — the two crossovers in particular — say what it is derived from so
the next reader can recompute it.

Verify against the source before editing. Several statements that seemed
obvious turned out to be wrong when checked, including which box receives the
breakaway command and which axis governs a shrink.

## Replay role filters

Camera Experiments exposes the same referee and goalie exclusions as Program.
They operate before clustering and affect both camera boxes, independently of
the fast/follower motion-target switches. A trial starts from the historical
checkpoint, uses the archived detector role map and the pre-filter track rows,
and applies role inclusion from its chosen boundary. Its drawing retains the
excluded people. It never reruns detection or recalibrates the panorama.
Unchecked overrides retain the historical filtered policy inputs; unidentified
roles cannot be guessed from current detector files. See
[camera experiments](camera-experiments.md#preview-tabs-and-play-tracking-controls).

New recordings retain exact pre-role TLBR boxes for largest-person ranking:
`ranking_tracks` in the CSV replay sidecar and `camera_box_tlbr` in SQLite track
attributes. Separately rounded TLWH can reverse near area ties after scaling,
so current checkpoints require exact excluded-role boxes when verifying this
filter. Older checkpoints retain their original role-first verification; new
trials on those recordings use the archived TLWH for excluded roles and can
differ at near ties. No database schema change is needed.

Python camera-only capture stores ordered exact boxes in a per-frame
`native-ranking` configuration event instead of raw track attributes. This keeps
largest-count replay and trials exact without requiring the tracking save stage.
Changing referee/goalie exclusions still requires archived class observations.
Older camera-only recordings without ranking metadata cannot recompute a
largest-count baseline or trial; they remain available for recorded-only
playback and for trials that leave an already-disabled largest filter off.
