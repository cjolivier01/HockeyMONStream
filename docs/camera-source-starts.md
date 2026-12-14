# Camera source starts

Each selected camera has an Input tab beside Optics. **Source start** is a
position in that camera's complete chapter playlist, entered as
`HH:mm:ss.zzz`. Zero uses the beginning. Starts are applied before automatic
orientation, audio/IMU synchronization and calibration. Playback Start and
calibration Reference time are measured from the resulting synchronized timeline.

The two recordings need to show approximately the same event at their chosen
starts. Synchronization then refines the remaining difference. For caha-wave,
104 at 00:05 matches 105 near 01:47.646. Choosing 00:05 and 01:48 produces
absolute effective starts of 00:05.354146 and 01:48 with the audio matcher.
A weak match fails with a request to choose overlapping events instead of saving
an arbitrary offset.

**Flip horizontally** mirrors the recording left to right. **Flip vertically** swaps
top and bottom. Select both for a 180° rotation. Each camera’s Input tab applies
its choices to the decoded camera preview and to the source frames used for rink
orientation, calibration and stitching. Each chapter’s MP4 display matrix makes the image upright first.
The two boxes then reflect that displayed image, including during automatic
Left/Right detection. For upside-down cameras tagged with a 180° display
rotation, leave both boxes unchecked. Changing either box updates a paused preview at its current
position. Save Preset retains the choices for this recording.

The optional `flip_horizontal` and `flip_vertical` booleans belong to that
recording’s prescription under `stitching.input_cameras`. The bundled empty map
uses each chapter’s recorded display orientation. A flip change invalidates
calibration and retained frame pairs. Saved calibration made before display
rotation support must be regenerated from input for tagged recordings.

## Configuration and ownership

```yaml
stitching:
  input_start_times:
    GX010104.MP4: 5
    GX010105.MP4: 108
```

`CameraSourceStart.*` validates at most two finite, nonnegative positions below
24 hours. Keys identify the first selected chapter, so a Left/Right reorder
cannot exchange trims. A map replaces the lower configuration layer as a whole;
zero entries canonicalize to absence. Unknown sources and duplicate path aliases
fail. Source replacement clears source-bound web settings. Account Defaults do
not retain recording-specific starts.

`game.stitching.frame_offsets` stores absolute effective skips in each camera's
own frame units. `game.stitching.input_start_times` records the map used to
calculate them. Old configs with no starts retain their existing meaning.
Changing a start invalidates offsets, manual matches, selected calibration
frames and output geometry. Experiments freeze the start map; promotion restores
it with the effective offsets. Player-rich candidates sharing one frame-count
group must share starts; incompatible saved frames are rejected.

## What saved roles were inferred from

Left and Right are inferred for recordings that do not name their side: GoPro
and Insta360 files in the game's root, and `camN` directories. The inference
loads the rink model and decodes one frame per camera. It used to run again on
every start whose calibration was stale from its input, which a Clean followed
by Play always is, and on every start of a `camN` game, and each time it
dropped the saved offsets so that synchronization ran again too.

`game.stitching.source_identity` records what the saved roles were inferred
from, and the frame offsets synchronization then gave. The configurator writes
it when one start has both inferred the roles and synchronized the cameras.
For Left and Right it holds every chapter's game-relative path, size and
modification time in nanoseconds, the camera's source start and flips, and
beside them the synchronization method, the rink model's file name, the two
frame offsets and a version. It is generated state in the game's private
config, not a setting: no configuration layer supplies it and the baseline has
no such key.

```yaml
game:
  stitching:
    source_identity:
      version: 1
      sync_method: audio
      rink_model: ice-rink-mask2former-swin-s-2c231f9f4897779d.onnx
      frame_offsets:
        left: 1.062687
        right: 0
      left:
        start: 0
        flip_horizontal: false
        flip_vertical: false
        chapters:
          - {path: GX010107.MP4, size: 11284652993, mtime_ns: 1793886627305765473}
          - {path: GX020107.MP4, size: 11283379287, mtime_ns: 1793886675013151376}
      right: ...
```

The record's offsets are written as the shortest text that reads back as the
number the game's own `frame_offsets` hold: `1.062687`, not the
`1.0626869999999999` that every digit of the stored value spells. The two are
compared as numbers, so the game's own `0.000000` is the record's `0`.

The version stands for the code that turns recordings into roles and offsets.
It is `kVersion` in `SourceIdentity.cpp`, and a change that would give the
same recordings other roles or other offsets has to raise it: to the frame
the inference reads or how it is oriented, to the rink mask or how the mask
names a side, or to what a synchronization method computes. Records of another
version are not read.

A start keeps the saved roles and offsets when the record equals the one
computed from the sources as they are now and from the offsets the game has
saved, and the cameras found in the game are exactly the two saved playlists.
Anything else behaves as it did before the record existed: a game without one,
a chapter whose size or modification time changed, a camera that gained or
lost a chapter, a changed start, flip, synchronization method or rink model,
roles that another writer exchanged, or saved offsets that are not the ones in
the record, as after an edit by hand. Roles the operator chose, and recordings
that name their side, are never inferred: no record is written or read for
them, and one that an earlier inference left stays in the config unread. The
record is only read for roles that would otherwise expire.

A start that infers the roles first removes the record the game has, whatever
sent it to the inference: saved roles that expired, a game with no saved
roles, or a forced start (`--force-reconfigure`, which the desktop passes for
a calibration Restart). It writes a record of its own once it has also
synchronized the cameras. It writes none when it kept saved offsets and so
did not synchronize, when the rink model is named by hand, when a recording
changed while it was read, or when the record cannot be computed, which it
then logs. Either way no record of an earlier inference is left beside the
roles of a later one. The record is removed before the inference runs, so a
start that fails or is stopped during it leaves the saved roles without a
record, and the next start infers again.

The record names the files as they are when it is written, after the frames
and the audio have been read. So a start takes every chapter's size and
modification time before it reads the first frame, and writes the record only
if they are still the same afterwards. A recording that was replaced or
written in between leaves no record: the start keeps the roles and offsets it
arrived at, and the game goes on as one without a record.

A game whose offsets are missing has none to differ from the record. If the
rest matches, its roles are kept and synchronization runs again.

The model store names the rink model by its content hash, so the file name in
the record stands for the model. A model named by hand in `HM_RINK_ONNX_MODEL`
has whatever name its file was given: such a start writes no record and trusts
none, and infers as before.

Clean Stitching with no retained frame selection removes the record together
with the offsets, in the desktop and in the browser, so the next start infers
and synchronizes again. With a retained selection both stay. A cleanup that
Play itself requests, for a changed reference time or frame count, still
removes the offsets; the record stays, so synchronization runs again and the
roles are kept. That cleanup is the stitching library's
(`clean_stitching_artifacts`): the desktop calls it in its own process, and
`hstream-cli --clean` runs it from the command line. Without a retained frame
selection it removes the offsets and leaves the record.

Browser staging takes a cleaned source only if Clean would change nothing
more in its config. The record is left out of that comparison. A source
cleaned by an `hstream-web-job` built before the record existed, after a newer
`hstream-cli` had written one, therefore still stages, and the staged config
goes on without the record where Clean would have removed it.

The record compares size and modification time, as the saved frame selection
does for its sources, and never reads a recording's content. A game moved or
copied with its timestamps keeps its record, and so does a copy made of hard
links, because neither the game's location nor an inode is in it.

## Seeking and backends

NVIDIA playback and synchronization use video-track chapter durations, excluding audio tails. NVIDIA playback skips complete chapters by that duration, requests the preceding
keyframe in the selected chapter, then discards decoded frames before the exact
start. If the seek fails, the existing exact-trim fallback decodes from that
chapter's beginning and logs the fallback. NVIDIA decoder restart after preroll
preserves its existing 8K HEVC workaround. Audio begins at the selected camera's
effective skip and is rebased to the synchronized timeline.

Audio synchronization seeks before decoding a window of at most 15 seconds.
IMU synchronization reads up to 35 seconds of positioned metadata; Insta360
trailers use timestamp binary search. Insta360 and GPMF windows exclude their ending timestamp, so concatenation cannot duplicate a chapter boundary. Short chapter slices combine before the
IMU correlation validation. Neither path decodes the skipped video.

AMD Program consumes the same saved effective offsets and start marker. It
requires the saved roles and offsets, never infers or synchronizes, and does
not read `game.stitching.source_identity`. Its
selected audio camera uses that camera's effective start for initial playback
and later seeks. Fresh AMD calibration remains subject to the existing gaps in
[amd-gpu.md](amd-gpu.md); this change does not claim to close them.

`hstream-cli --benchmark-decode` does not read the record either, and it
never writes a game's configuration. It selects recordings through the same
`stitching/VideoDiscovery` functions as a start. Where generated roles would
expire, in a `camN` game or a root pair that is stale from its input, it does
not use the saved Left and Right: it lists the cameras as discovery finds
them, `cam1` and `cam2` or the pair's recording numbers. A record that still
holds says those cameras are exactly the two saved playlists, so the benchmark
decodes the chapters a start would, under those names
([decode-benchmark.md](decode-benchmark.md)).

Qt/browser persistence, source retirement, native adapter and experiment
validation are covered by the corresponding UI, web and stitching tests.

## Missing camera chapters

Desktop Play (including calibration and Restart) and Stitching Experiments Start
check recognized GoPro, Insta360 and numbered Left/Right filenames before
launching. A chapter present in one camera but missing before the other camera's
last chapter prompts **Missing camera chapter**, with **Cancel** selected by
default and **Continue anyway** available. Missing first chapters are included.
Extra trailing chapters pass silently: cameras can split files at different rates
or stop at different times. Equal file counts do not hide different internal gaps.

The comparison uses chapter numbers within each camera's ordered recordings,
not matching recording IDs across cameras. Different naming schemes and
unrecognized filenames do not establish matching chapter boundaries. Center and
unused Auto sets are excluded when Left and Right are explicitly selected.
Experiments check their frozen input playlists, rather than newly imported files.

This is an advisory UI check. Continue applies to that launch; it does not save an
ignore setting. CLI and unattended launches log the diagnostic and continue.
The browser uses the same rules and offers the same confirmation before Play,
Prepare, Restart and experiment Start. Ordinary malformed-input errors retain
their existing behavior. The check reads filenames, without decoding video or
changing synchronization offsets, trims or input files.
