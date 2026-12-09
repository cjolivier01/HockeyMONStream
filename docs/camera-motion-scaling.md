# Camera motion units

Native NVIDIA and AMD Program cameras resolve tuning against the unpadded
bounding rectangle of the calibration rink mask. The reference lives in
`configs/baseline.yaml` under `rink.camera.motion_reference`:

```yaml
width: 6800.0
height: 2337.5
fps: 29.97
```

These approximate the original uncropped 8000 × 2750 panorama, less 15% on
each axis. They are configurable through the normal YAML layers. They are
not UI controls. HockeyMON's bundled baseline contains the identical values.

For `sx = rink_width / reference_width`, `sy = rink_height / reference_height`
and `f = processed_fps / reference_fps`, pixel distances scale by their axis
(except the two maximum box dimensions, which are image pixels — see below),
speeds by `sx/f` or `sy/f`, and accelerations by `sx/f²` or `sy/f²`.
Frame-count durations scale by `f`, rounded to the nearest frame; a positive
duration remains at least one frame, and zero retains its disabled meaning.
The resulting timing precision is one processing frame. Velocity histories
retain at least two samples and remain within the native checkpoint bound.
Per-frame damping becomes `pow(reference_damping, 1/f)`.

This covers fast and follower box pan/zoom constraints, absolute motion
overrides, stop thresholds, direction-change braking, cancel hysteresis,
cooldowns, time-to-destination limits, breakaway catch-up/overshoot timing,
and position/velocity history. Breakaway velocity stays in actual pixels per
processed frame; its detection threshold and conversion into catch-up
acceleration use the same units. Pan stickiness's speed-derived distance cap
is converted back to a reference-frame distance, so changing FPS does not
shrink the hold. Camera-box-relative zoom bands and framing ratios remain
dimensionless. Dynamic edge scaling uses the rink rectangle and its origin.

`ProgramCameraMapping` carries the reference from the resolved baseline into
the immutable tracker YAML. `ProgramCameraConfig` resolves reference-unit
tuning and calls HockeyMON's `MotionScale` conversion exactly once, after
native and application overrides. Both the GStreamer adapter and the AMD
metadata camera use this function. GStreamer supplies negotiated rational
FPS; the AMD graph and synchronous processor supply the panorama source's
video FPS. Missing FPS, an empty rink, or invalid reference values fail rather
than selecting a canvas-sized reference.

Motion geometry is distinct from crop constraints: the existing horizontal
four-percent padding and full-height permissible camera arena remain crop
boundaries. They do not determine speed, acceleration, or minimum follower
height. Detection coordinates and video remain in their original pixel
coordinates; there are no extra frame copies or mask scans in steady state.

The widest shot is one of those crop constraints, so `adjust_config` writes
the permissible camera arena into the boxes' `max-width`/`max-height` and
`MotionScale` only clamps them to it. This is the one place where canvas
padding does reach the camera, because that arena keeps the full source
height: a taller canvas permits a taller frame. It is not motion tuning, and
the distance and frame-count conversions above remain padding-independent.

Converting those two from the reference rink instead pins the frame to the
rink's own height, and the follower's fixed 16:9 aspect turns that into a
narrower frame: on a 2520-pixel rink in a 2991-pixel canvas the widest crop
falls from 5317 × 2991 to 4480 × 2520, 16% of the horizontal field of view,
which drops the goal off the end of the frame. The minimum still converts,
because how tight the camera may zoom is a fraction of the ice. Note that
`max-width`/`max-height` authored by hand under a live box are therefore read
as image pixels; no shipped configuration sets them.

`rink.camera.max_speed_ratio_*` and `max_accel_ratio_*` multiply the speeds
and accelerations the arena and camera profile produce. They are applied in
reference units, before this conversion, so the response they set is the same
physical speed and acceleration at any cadence. The baseline ships 1.5 and
2.5; `configs/baseline.yaml` records what was measured and on which recording, and
what changes for a 29.97 FPS source. `create_play_tracker_config` applies
them to every live box after `adjust_config` returns, so they also raise the
zoom speeds `max_speed_w`/`max_speed_h`, and with them the pan-freeze radius
and the braking threshold, which `TranslatingBox` derives from
`max_speed_x`.

Those ratios are not the only thing governing the camera on a rush.
`TranslatingBox` also caps speed at distance divided by
`time-to-dest-speed-limit-frames`, separately from `max_speed_x`, and the cap
is the lower of the two for any distance below `frames × max_speed_x`. On a
full-size rink at the shipped 12 that is about 970 pixels for the Program
crop and 1460 for the fast box. Camera-to-destination offsets sit well inside
that almost always, so this cap rather than the speed ceiling sets the
approach speed nearly all the time; shortening it loosens the whole approach,
and it shows up on a rush because that is where the camera has furthest to
travel. The breakaway catch-up does not extend it: the detector asks for
three times the ceiling, but the box's own step re-clamps to `max_speed_x` on
the same tick before anything moves.

It is a duration, so the conversion doubles it at 59.94 FPS. The baseline
ships 12 reference frames, 0.40 seconds at any cadence, because at 20 the
camera stopped leading a rush at all and sat on the middle of the pack. See
the comment in `configs/baseline.yaml` for the measurements, for the larger
stop jerk that shortening it costs, and for why the breakaway detector's
`min_considered_group_velocity` moved with it: a shorter time-to-destination
on its own spends the camera's new willingness to travel on settled play,
and a harder breakaway is what keeps it for rushes.

Live controls retain reference units in their configuration and protocol.
`DsPlayTrackerApplyCpuRuntimeTuning` converts incoming edits once; zero motion
overrides restore the already-scaled native base. Qt and browser controls use
the same commands. Changing the reference itself requires a new run.

The five breakaway detection controls follow the same rule. A live edit of the
skater speed, the catch-up gain or the nonstop frames is converted as
`ScaleCameraMotion` converts the configured value at startup: the speed by
`sx/f`, the gain by `1/f` and the frame count by `f`. The group share and the
speed-limit scale have no units. Camera Experiments applies a trial's
overrides through `DsPlayTrackerApplyCpuRuntimeTuning` too. The Play tracking
overlay draws from the converted values; see `docs/play-tracking-overlay.md`.

New native replay checkpoints use schema 2 and retain derived spatial/time
units and rink geometry alongside effective tuning. Historical schema-1
checkpoints remain readable with identity units and their original behavior.
New checkpoints missing unit fields fail. Seek transfer rejects a changed
rink or cadence instead of reusing incompatible pixel/frame velocity state.
Legacy replay without checkpoints keeps its original configuration path.
The separate Python `hmlib` camera configurator retains its existing unit
conversion; this change does not opt it into the native resolver.

Regression coverage includes scaled pan/zoom trajectories and breakaway
classification at 15/30/60/120 FPS, fractional 59.94 FPS conversion, resolution
and offset changes, non-rink padding, startup/live/reset control equivalence,
and current/historical checkpoint handling. Frame discretization can change
switch timing by one frame; replay coverage remains a player-based proxy and
does not establish puck coverage or viewer comfort.
