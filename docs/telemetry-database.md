# Telemetry databases

Program can also [reuse a historical database's detections and tracks](telemetry-reuse.md)
through replacement metadata elements, after source, calibration and clock validation.

Enable **DriveGPT database** before a Program run. Managed desktop archive runs and exported jobs use a private `runs/<run-id>/` working directory and publish through the shared finalizer; successful cleanup removes the working database copy. See [LIFECYCLE.md](../LIFECYCLE.md). The following root-level working paths also describe direct CLI and legacy runs. Hstream writes `<game-id>_telemetry-N.db` in `~/hstream_output/<game-id>` (or `${HM_OUTPUT_WORK_DIR}/<game-id>`). New working generations start at 1 and advance beyond existing database/manifest suffixes. On successful pipeline shutdown, the UI copies a closed snapshot to the game directory using the same naming convention and the finalized video's suffix. Without video encoding, it chooses the next available generation. Existing recordings are never overwritten. Older `hstream_telemetry[-N].db` and `hm_telemetry[-N].db` files remain readable.

Database publication shares `.hm-output-publication.lock` with HockeyMON and holds it through version selection and publication. Concurrent publishers cannot claim different filename spellings of one numeric version.

`N` is a file version: the first is `-1`, followed by `-2`, and so on. New video, database, legacy CSV/replay/configuration exports, and recovery files always carry a positive version. Publication rejects an empty or zero suffix. Old unnumbered files remain readable. Calibration names such as `rink_mask_0.png` use camera indices; an archived run snapshot adds its version, such as `rink_mask_0-1.png`.

Direct runs enable recording with:

```sh
--options=pipeline.ds-playtracker.private-properties.telemetry-db-dir=/path/to/output
--options=pipeline.ds-playtracker.private-properties.telemetry-game-id=my-game
```

`telemetry-csv-dir` remains a configuration alias and now writes a database. The game ID stored in the database also supplies its filename prefix. Source game identity defaults to the output directory basename if not explicitly supplied. The UI supplies it explicitly. Keep game IDs consistent across repeated passes over the same physical game.

## Contents and identities

`src/libs/recording/schema.sql` is identical to `../hm/hmlib/telemetry/schema.sql`. The application ID and schema version identify the format; readers reject unsupported versions.

- `runs`: UUID, source game ID, producer/start time, original/effective configurations, completion/outcome and sample count.
- `frames`: unique sample sequence, original/source timestamps and frame IDs, seek/reset identities, dimensions through a geometry reference, and detection/track counts.
- `detections`, `tracks`, `cameras`: original stitched-coordinate observations and fast/Program camera outputs. A `cameras` row of role `fast` can have a width of zero: the policy's fast box is empty for a frame where a step of its resize would have taken one edge past the other, and it is recorded as it was. Its height has a floor in a Program run's settings, so a height of zero comes only from settings without one. `TelemetryReplay::PlanCamera` and `ReplaySession` read either as a box. Both refuse a `program` row of no size, and a `fast` or `program` row whose size is negative; `ReplaySession` tells that from the box's edges in single precision. Detection/track ordinals preserve original input ordering. Track IDs use decimal strings to retain unsigned 64-bit values. A run with a nonzero `pipeline.primary-gie.interval` writes samples whose `frames.detection_count` is zero and that have no `detections` rows, while `track_count` and the `tracks` rows carry what the tracker predicted. For that runner the pair identifies a sample the detector passed by, because its `hmtracker` publishes, on a sample the detector read, only tracks it matched to a detection of that sample, so zero detections there means zero tracks too. Another producer's tracker may publish on a read sample that found nothing; `docs/amd-gpu.md` holds this one's rule. The interval itself is in the `config_events` row of kind `run-configuration`, or in the archived detector file where the interval came from there.

When rink framing is active, `cameras.role=program` remains the actual Program
crop and the additional `program-native` role retains its unadjusted follower.
Native replay verifies against `program-native` when present; the Original view
still displays `program`. Existing captures without the extra role retain their
previous behavior. Checkpoints and replay inputs remain native, and startup
configuration events preserve the guide settings and reviewed map evidence.
There is no schema change. Seek restoration seeds native policy state and warms
the optional guide from new observations rather than old player velocities.

A run that shows a camera planned over a recording (`rink.camera.look_ahead.enabled`,
[look-ahead camera](look-ahead-camera.md)) records the same two roles the same
way: `program` is the planned frame it showed and `program-native` the
follower's own. Its `fast` rows are the native policy's, so such a recording can
be planned from again.
- `replay_frames`, `replay_tracks`, `checkpoints`: exact native TLBR inputs, wrapper state, rotations, and periodic complete native snapshots/base configurations captured before the associated step.
- `config_events`: effective sample boundaries and configuration contents.
- The startup `run-configuration` event contains `run-config.yaml`: the full resolved launch YAML (including CLI overrides and generated settings), loaded baseline/user/game layers, app/subconfiguration documents, current game settings, and referenced text config contents. Layer snapshots preserve parsed values; referenced files preserve raw text. Missing optional files and directory references are explicit. Binary models/video remain external. This archive is captured once before startup and survives database publication/merging under the run UUID; existing tracker runtime changes continue to be recorded at their effective sample boundaries. That is the NVIDIA application's archive. The opt-in AMD streaming runner writes the same schema with its own layers and launch keys; [AMD GPU support](amd-gpu.md) lists the differences.
- `geometries`: lossless PNG rink mask, native canvas dimensions, coordinate-space name, identity transform for native masks, geometry revision and SHA-256. `rink_inputs` reserves a versioned representation for model-specific features; hstream stores the original mask so training can derive the input at its configured resolution and normalization.

All rows belong to a run UUID. Copying or merging preserves that UUID; a new processing pass creates a new UUID. Child keys combine it with sample sequence and an ordinal/role. Seeks and live policy changes retain explicit boundaries. Geometry changes create a new revision referenced by frames.

## Performance and durability

Only CPU metadata enters the bounded lossless queue (2048 items by default). A single writer uses prepared statements and transactions batched at 120 work items. Queue saturation blocks producers instead of dropping samples. Writer errors fail the recording and surface to the pipeline. The database remains incomplete until the pipeline has stopped successfully and explicitly finalizes telemetry; downstream shutdown failures invalidate it.

Rink capture shares the immutable CPU calibration mask already held by field masking. PNG compression and hashing happen once per geometry on the writer thread. It does not map/read video surfaces or introduce GPU-to-CPU copies. At 16,000 × 6,500 the mask's existing CPU allocation is retained until encoding completes; there is no panorama encoding or per-frame mask serialization.

Native checkpoints remain periodic (normally every 120 frames, plus initialization and policy/reset boundaries). Full state serialization on every frame is not introduced. SQLite uses FULL synchronization and a rollback journal; a journal can exist while recording. A completed file is closed and self-contained. Game-directory publication uses a SQLite snapshot, verifies its integrity, synchronizes it, and links it without replacement before synchronizing the directory.

## Consumers

Highlights defaults to the database matching the selected archive's numeric suffix, and its output label where the archive has one: `my-game-program_8k_output-with-audio-2.mp4` uses `my-game_telemetry-2.db`, and `my-game-program_8k_output-with-audio--lookahead-3.mp4`, the archive of a run that planned its camera, uses `my-game_telemetry--lookahead-3.db`. Where that name is absent it accepts, in this order, the older database names of that generation (`hstream_telemetry`, `hm_telemetry`) under the same label and then, for a labelled archive, the same three names without the label, the game's first: a game's numbers are one series, so a database of the same number is the same run's. Choose a database explicitly when the archive uses a custom name; run/archive binding remains explicit.

Camera experiments read the database directly, select a positive publication version and native run, query the checkpoint before the requested in point, and replay exact native inputs to reconstruct full state. Trials clone that state. The default current-config trial applies the main window's Camera controls from that same starting state. Recorded-only preparation reads the archived camera outputs without native checkpoints or current-code parity. Preview hardware-decodes original camera chapters and stitches on the GPU using the archived launch configuration and a matching output/artifact generation, or uses an uncropped proportionally scaled archive. The selector binds an archive of the recording's own generation; one browsed by hand is checked for geometry and confirmed by the operator instead. Media/time binding remains explicit. A 16K-wide canvas is never required to be encoded for this workflow.

Native NVIDIA local playback seeks also use checkpoint replay to seed the play tracker.
They search game-directory databases newest generation first and select the
latest completed run for that game. Source lists, synchronization offsets and
stitching revision must match. New run archives record `launch.start-time-ns`;
older UI archives are usable when their saved playback start agrees with their
saved launch command. Missing, incompatible or uncovered recordings leave the
last live camera position intact. Recorded camera dynamics are restored without
replacing current tuning or importing old object IDs. Only metadata is replayed;
the video between the checkpoint and target is not decoded.

Full seek reconstruction, including private browser previews, captures bounded
camera metadata after the old worker stops and restores it before the replacement
camera's first step. The replacement element retains the handoff across caps and
source-positioning flushes until the first post-seek output acknowledgement, so
initial preroll cannot consume the target segment's state. It uses the same
recording selection as source-only seeks, retains live tuning through preroll,
and rejects incompatible replacement geometry.
Calibration restarts do not retain this state. AMD seek-history limits remain in
[AMD GPU support](amd-gpu.md).

HockeyMON PR https://github.com/cjolivier01/HockeyMON/pull/167 adds direct DriveGPT database training, portable dataset publication, and transactional merging. `--database` accepts repeated paths/directories/globs and any mixture of individual and merged files. Repeated identical run UUIDs are deduplicated; conflicting content fails. Training groups all runs of the same source game into one train/validation side and prevents sequences from crossing geometry/policy/reset boundaries. Legacy CSV recordings remain readable.

See [camera experiments](camera-experiments.md) and HockeyMON's `docs/telemetry-databases.md` for commands.
