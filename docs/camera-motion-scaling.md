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
and `f = processed_fps / reference_fps`, pixel distances scale by their axis,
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
