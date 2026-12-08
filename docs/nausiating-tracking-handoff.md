# Nauseating play-tracking camera: handoff

## Goal

The Program camera pans and zooms almost continuously. The desired behavior is to hold its position and zoom until motion crosses a threshold, with starts and stops that feel smooth while preserving current play coverage and decent zoom-in. Scaling correctness was the first task; changing comfort thresholds is follow-up work and needs visual review.

The research and implementation context came from Claude session `4380e500-a181-451f-9f20-7e2af30991c8` (6 Dec 2026), plus the resulting project note `play-tracker-camera-hold-study.md` in Claude memory. See that note for the replay method and source literature.

## Recommendations from the session

- Fix the native camera's unit errors before tuning its feel. Several limits are measured in panorama pixels or frames, though the native path assumed approximately 8000 × 2500–3000 pixels at 30 FPS. Scale pixel distances and speeds to rink-mask extents, and frame-count durations to source cadence.
- Use the unpadded rink-mask bounds for the spatial reference. Panorama padding varies and should not change camera behavior.
- After scaling is correct, address the small pan hold/release band, hard edge stops, and the breakaway detector's roughly 3-pixel-per-frame threshold. Breakaway changes what the camera targets during rushes, so verify its effects against puck coverage.
- Evaluate changes by replaying recorded tracking telemetry and measuring camera speed, speed changes, reversals and holds. The existing player-based coverage numbers are proxies; telemetry does not include puck coverage. Review rendered clips before changing comfort defaults.
- Do not expect median-filtering cluster targets alone to remove the motion. The study found it did not help.

The study measured 59.94 FPS games with high zoom aggressiveness. Pan held about 4% of frame width and released around 5%; release zeroed velocity abruptly. A much wider hysteresis band and larger zoom deadbands produced longer still periods in the replay experiments, but framing was 9–16% wider. Those are study results, not adopted defaults.

The literature review suggested a causal dead zone with hysteresis, easing, and look-ahead rather than continuous target chasing. In these studies, lower camera velocity mattered more for comfort than oscillation frequency. Treat a second render pass/look-ahead as a possible later experiment after basic scaling and playback review.

## Scaling now implemented

The shared reference is in `configs/baseline.yaml` at `rink.camera.motion_reference`: 6800 × 2337.5 at 29.97 FPS. This approximates the historical 8000 × 2750 panorama minus 15% per axis. It is configurable in YAML and has no UI control; HockeyMON's baseline copy is synchronized.

Native NVIDIA and AMD Program tracking use the unpadded mask bounds and delivered source FPS. Distances scale by each rink axis; speeds by axis and FPS; accelerations by axis and FPS squared; frame durations and history scale by FPS; repeated damping is converted per second. The crop area remains separate from motion geometry. Startup tuning, runtime edits, reset, and seek-checkpoint units are handled consistently. Schema-1 checkpoints keep their prior identity behavior; schema 2 stores the derived units.

The HockeyMON Python configurator retains its prior conversion. Legacy native replay callers without live geometry also keep identity units. Detailed unit definitions and boundaries are in [camera-motion-scaling.md](camera-motion-scaling.md).

## Open pull requests

- HockeyMON engine: https://github.com/cjolivier01/HockeyMON/pull/259
- HockeyMONStream native integration and dependency pin: https://github.com/cjolivier01/HockeyMONStream/pull/569
- HockeyMONWeb generated contract and detector compatibility: https://github.com/cjolivier01/HockeyMONWeb/pull/198

All three are open and ready for review. The first review rounds found and corrected unequal-axis pan/projection scaling, startup/live delay rounding, and legacy prepared-detector ownership after the generated model order changed. The later review rounds found no remaining necessary fixes.

## Validation

With HockeyMON pinned to `73303d12cdb8b8de64ab39fd4be09fb4e3a36381`, the native repo passed full x86, ROCm and Jetson builds. Twelve selected x86 tests, seven AMD tests and eight Jetson tests passed. The tests cover FPS and rink-size trajectories, unequal axis scaling, padding invariance, breakaway classification, live controls, replay and checkpoint compatibility. The web companion passed 186 detector and contract tests, including actual native CPU metadata reads.

A broad x86 suite attempt had five local failures: two mask-dependent fixtures were corrected; saved-calibration and paced-playback tests passed on an isolated rerun; `run_detector_precision_test` also fails on untouched master; the long general UI test was interrupted. This was not a fully green whole-repository suite. The test results and commands are recorded in the native PR description.

## Suggested next work: comfort tuning

1. Use the telemetry replay harness described in the Claude memory note on representative games. Compare baseline motion speed, acceleration, reversal count, hold durations and player coverage.
2. Sweep pan hysteresis and zoom deadband settings without changing the newly established unit conversion. Inspect rendered clips at normal viewing speed.
3. Test breakaway threshold changes separately, with puck visibility/coverage review during rushes.
4. Consider eased transitions or offline look-ahead only after simpler hysteresis settings are evaluated.
5. Keep coverage claims explicit: existing telemetry supports player-based proxies, not puck tracking or a guarantee of viewer comfort.
