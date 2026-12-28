Camera experiment replay
========================

`ReplaySession::Prepare` reads a completed telemetry generation on a worker
thread. `start_seconds` is relative to its first frame-index PTS, and the out
sample is exclusive. The range must fit within one source/seek/reset/geometry
segment. Sample IDs remain sample IDs; numeric gaps never manufacture video
frames. Empty input frames preserve production's initialization and native
forward behavior.

New generations restore the versioned native checkpoint immediately before the
selected sample, replay preceding recorded inputs as needed, and verify both
recorded camera trajectories. Exact native TLBR inputs avoid recovering right
and bottom from rounded CSV widths. Checkpoints contain native state, effective
configuration, wrapper `has_received_tracks`, and a separate base configuration
for absolute zoom and reset-to-default motion controls. Numeric text preserves
float precision. Input parsing and retained range size are bounded and honor
cancellation; no video pixels enter this library.

A recorded play target, the `fast` camera row, may be an empty box. Where a step
of the fast box's resize would take one edge past the other, the engine leaves
it on that edge (`LivingBox::next_position`) and the database holds what is
left. That is a box of no width: a Program run gives the fast box no minimum
width. Its height has a floor there, so a row of no height comes only from
settings without one, and the reader takes it as well. A range reads through
such samples and verifies them like any other. A range that replays the policy
cannot begin on the sample after one: the state before that sample holds the
empty box, and the native snapshot takes none (`validate_snapshot`: `invalid
play-tracker snapshot: empty/reversed camera box`). A `program` row of no size,
and a camera row whose edges are reversed, is still refused. The legacy CSV
reader keeps the old rule for both rows.

Legacy recordings require the historical arena explicitly and the archived
effective configuration (or an explicitly supplied original file). They replay
from the original initialization through recorded runtime/configuration events
and must reproduce both camera trajectories within a measured pixel tolerance.
Missing provenance or disagreement fails with an explanation. Legacy CSV
restoration is trajectory-verified, not bit-exact. Existing historical native
defaults may differ from this implementation, which measured verification will
reject rather than silently replacing historical state with current defaults.

The original camera, a recomputed baseline with configuration frozen at the
fork, and candidate trials are distinct. Every trial owns a fresh tracker
restored from the same immutable pre-frame checkpoint; recorded configuration
events after the fork cannot overwrite its overrides. Repeated trial calls can
run concurrently. A cancelled or failed call cannot mutate the session.

With `PrepareOptions::recompute=false`, SQLite preparation returns only the
recorded trajectory. It starts at the selected sample instead of a checkpoint,
does not deserialize native state or step/verify the current policy, and retains
player-only overlays plus the archived rink mask. Its baseline is empty and
`RunTrial`/`SaveTrial` reject use. This path is independent of current native
checkpoint and trajectory compatibility; ordinary seeks and replay trials keep
the default verified path.

An optional `RinkCameraSetup` adds experimental framing after each native step.
Its map must match the selected database geometry's archived stitched-output
identity and dimensions. Legacy recordings without this identity cannot enable
the guide. `RinkCameraGuide` uses bounded source-time histories and the native
cluster/exclusions; it never edits native tracker inputs or state. Disabled
settings reproduce the native trajectory. The desktop creates matched native
and rink-aware trials with identical tuning for a fair comparison.

The guide's independent `rink_camera_guide` target also serves optional native
Program framing. Database `program` cameras retain actual adjusted output, with
`program-native` providing the native trajectory for parity checks. Original and
baseline therefore intentionally differ when the recorded run used the guide.
The same holds for a run that showed a camera planned over a recording
(`docs/look-ahead-camera.md`): its `program` rows are the planned frames and
`program-native` the follower's. Trials recompute the follower; none plans.

`SaveTrial` writes a YAML descriptor containing the checkpoint, base state,
recording manifest, exact selected inputs, trial overrides/results, and the
explicit uncropped-panorama PTS mapping and file identity. This descriptor is
separate from the original training telemetry. Media content binding is manual;
matching dimensions alone cannot verify the panorama depicts the recording.
CPU-only trials may be saved before selecting video. Their `media.kind` is
`none`, with recorded canvas dimensions and telemetry origin but no path,
file identity or video-time mapping. A partial media binding is rejected.

Verification:

```
bazelisk test --config=opt --cpu=k8 //src/libs/playtracker_replay:playtracker_replay_test
bazel-bin/src/libs/playtracker_replay/playtracker_replay_test --recording /path/hstream_telemetry.json 10 20
bazel-bin/src/libs/playtracker_replay/playtracker_replay_test --recording /path/legacy/hstream_telemetry.json 10 20 0 0 3840 2160
bazel-bin/src/libs/playtracker_replay/playtracker_replay_test --make-fixture /tmp/camera-experiment-fixture
```

The fixture mode exercises the actual production exporter and native CPU
stepping/capture path. It writes a 30-second recording with player motion,
initial and later empty frames, runtime tuning, and a seek boundary. Its canvas
is 3840x2160; telemetry starts at PTS 2 seconds. It is synthetic metadata for
integration tests and UI development, not an actual hockey recording.
