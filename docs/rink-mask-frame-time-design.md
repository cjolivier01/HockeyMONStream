# Rink mask frame time

The final stitched ice mask can use a clearer frame selected independently of
camera alignment inputs and Playback start. Every game defaults to one second
before the synchronized recording ends, because the first stitched frame is
usually warmup with the ice full of players. A venue or a game can name a
different frame, including the first stitched one.

## Configuration and UI

```yaml
stitching:
  rink_configs:
    tv-dublin:
      display_name: "TV Dublin"
      rotation_degrees: [0, -23.5, 3.23]
      # Optional: a venue whose last second is not the clearest frame.
      rink_mask_frame_time: "auto"
  rink_config: "tv-dublin"
  rink_mask_frame_time: null
  rink_mask_frame_time_default: "-00:00:01"
```

`rink_mask_frame_time_default` is what a game inherits when neither it nor its
venue names a frame. The baseline is where it ships and the only place it needs
to be, though a later layer may override it like any other key. There is no
compiled-in fallback: once something needs it, a missing or unparseable value
fails rather than quietly selecting another frame.

In **Stitched → Rink**, **Ice mask frame** offers **Rink default**,
**Automatic**, and **Custom time**. The inherited value appears below the
control, labelled **Rink default** when the selected venue names the frame and
**Default** when it comes from the baseline. Custom times are saved in the
canonical `[-]HH:MM:SS[.mmm]` spelling, so a typed `-1` reloads as `-00:00:01`.
Saving a new time invalidates the mask and dependent rink/scoreboard
geometry while preserving camera alignment, maps, seam, `panorama.tif`, and
retained calibration pairs. The next run prepares the replacement mask.

| Value | Meaning |
| --- | --- |
| Absent or `null` | Inherit the selected rink's value, then `rink_mask_frame_time_default` |
| `auto` | Use the first available stitched frame, overriding both defaults |
| `00:00:00` | Synchronized recording start, even if Playback start is later |
| `10:00` | Ten minutes from synchronized recording start |
| `-1` | One second before synchronized recording end |

Times are `[-][[HH:]MM:]SS[.mmm]`, the same shorthand highlight cues use, so
`-1`, `-0:01` and `-00:00:01` are the same second. Seconds after a colon and
minutes in `HH:MM:SS` must be below 60. Negative zero in any spelling (`-0`,
`-00:00:00`, `-0.000`) names the recording end, where no frame exists, and is
rejected along with invalid syntax and positions
outside the common recording interval. The end is the earliest
camera end after synchronization offsets, summed across all chapters. Playback
start, run limits, and scan windows do not shorten this interval. Frame seeking
uses the existing chapter-aware paired decoder; frame timestamps have the
recording's normal frame granularity.

A time that native wrote as a plain scalar can come back as a number. The web
service reads a game's file with a YAML 1.1 library and writes it again, and
YAML 1.1 reads a plain `HH:MM:SS.mmm` as a number in base 60 and a plain
`HH:MM:SS` of ten hours and more as an integer. `00:00:05.500` comes back as
`5.5` and `10:00:00` as `36000`, which are the shorthand above. From the
second minute on the seconds are a floating-point sum: `00:01:01.029` comes
back as `61.028999999999996`, as about six in a hundred of the times with a
fraction between one and ten minutes do. Seconds alone may therefore carry
more than three decimals where the number is a whole millisecond to fifteen
significant digits, which is what a double holds, and are read as that
millisecond. A number that is really finer than a millisecond is rejected,
and so are more than three decimals after a colon.

The rule is `hm::NoisyMilliseconds` in `src/libs/common/RewrittenTime.*`. With
`x` the number in units of 1e-20 s, `ms = floor((x + 5e16) / 1e17)` the
nearest millisecond and `d` the digits of the seconds without leading zeros
(at least one), the number is that millisecond when
`|x - ms * 1e17| <= 5 * 10^(d + 4)`: half a unit of the fifteenth significant
digit, the bound included. `61.02900000000005` is `00:01:01.029`;
`61.02900000000006` is rejected. Below one second `d` is 1, so the digits are
counted from the units digit: fifteen decimals. The web service's matching
readers are web pull request
https://github.com/cjolivier01/HockeyMONWeb/pull/317. With it the two sides
share this arithmetic and the rule changes on both sides or on neither. Until
it merges, the service's own time reader takes whole milliseconds only and
refuses to register a game whose file holds a number with float noise.

This matters for whatever reads a saved reference: a calibration claim's
`hstream_ui.stitching_calibration.backend_generation.stitch_frame_time`, which
native writes plain at capture, and a game's own `stitching.stitch_frame_time`
where the desktop or a launch's `--stitch-frame-time` wrote it plain. No
rewritten file can give the text back. Three parsers read a reference and
share the rule: this grammar (`ParseRinkMaskFrameTime`,
`ParseCalibrationFrameTime`); `hm::stitch_frame_time_to_nanoseconds`, which
takes `[-]HH:MM:SS[.mmm]` and, of numbers, only the two forms such a writer
leaves, seconds with a decimal point and an integer from 36000, so that `5`
and `-1` stay rejected there; and the program library's exact parser.
`hm::RewrittenTimeSpelling` gives the spelling a number replaced,
`HH:MM:SS.mmm` for one with a point and `HH:MM:SS` for an integer, and the
source context of a selected-frame plan records that spelling, so the plan of
a rewritten file still matches. Stitching Experiments settings hold a time as
it is spelled, because their catalog reads back at most `-HH:MM:SS.mmm` and
compares its rows as text: the Main row and a task take the game's reference
through that spelling, and the catalog and a candidate refuse a number.
`src/libs/common/testdata/yaml11_frame_times.inc`
holds times as the library's round trip leaves them, and the hash of its
results for every millisecond of one to ten minutes; the script beside it
makes the file.

Normal baseline → user → game → CLI precedence applies. A game-level `null`
selects rink inheritance even over a user-level custom time. CLI example:

```bash
hstream-cli -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=FAKE \
  --options=stitching.rink_mask_frame_time=auto
```

A game that was calibrated before this default existed has a mask saved with no
selection, which no longer matches the inherited one. Its next run prepares a
replacement mask at the new frame; alignment, maps, seam and calibration pairs
survive. Sources that cannot be sampled at a time — anything other than two
recorded URI-MULTIPLE cameras with known durations — need
`stitching.rink_mask_frame_time: auto` before they can build a mask.

## Where a timed frame cannot be reached

Only the startup preparation below can sample a chosen frame. A running graph
does not need to sample it again for the one change it makes itself: changing
the final stitched-output rotation during playback invalidates the mask's
output generation, and the stitcher then rebuilds the mask from the selected
frame's retained input. The preparation pass kept that panorama as it was
before rotation and tone (`rink-mask-input/`, described in
`docs/web-preview.md`); the stitcher reloads it, applies the new rotation and
publishes the replacement with the same `rink.mask_frame` provenance, and
playback goes on. A timed mask saved without a retained input, by a build
older than the store, gets one from the preparation pass at its next startup.

Any other path that needs a new mask could only build it from the frame in
hand, and `create_field_mask` rejects that rather than saving a mask from the
wrong moment: "The selected rink mask time requires a mask preparation pass;
restart playback". Since the shipped default is now a time, this case reaches
every game instead of only the venues that chose one:

- A stitching-experiment baseline prepared before the selection changed keeps a
  mask the player-frame scan cannot load, and that scan deliberately creates no
  mask (`PlayerFrameScan::Create`). Prepare that baseline again before resuming
  a queued player-selection candidate: the candidate runs against its own
  private copy of the game, so changing the source game's selection only
  affects baselines created after it.

Closing it would mean letting a running graph schedule its own timed
sampling pass, which is a larger change than the selection itself.

The shared baseline remains byte-for-byte synchronized with HockeyMON. This is
a native HStream runtime setting; the Python producer does not sample this time.

## Startup and ownership

`GameConfig.*` resolves profile defaults and direct overrides, preserving their
layer intent when materializing effective worker configuration.
`RinkMaskFrameTime.*` parses, normalizes, and resolves signed times.
`Configurator` distinguishes missing alignment from missing mask work.

When an explicit time requires a new mask, `PipelineApplication` uses bounded
preparation phases within its existing stage lifecycle:

1. Prepare alignment/reframe at its existing calibration inputs if needed,
   deferring final-mask generation.
2. Stop/drain that graph, reload configuration, and run a mask-only graph at
   the resolved recording position using the published GPU maps and seam.
3. Stop/drain mask preparation, reload configuration, then run normal playback
   from the requested Playback start.

This reuses the calibration graph and paired-source positioning also used by
stitching experiments. `StitchingCalibrationMode.h` configures the preparation
as GPU `hmstitcher → FAKE`, with no detector, tracking, audio, preview, or archive
branches. Two bounded transfers to the host occur, both of the one selected
frame: the panorama before rotation and tone, kept as the mask's retained
input (`docs/web-preview.md`), and the frame the rink model reads. The normal
video path gains no frame copies. Preparation does not consume timed playback.

Each pass has a fresh run generation. Existing completion scopes, cancellation,
worker teardown, and artifact locks fence transitions. Alignment completion
does not report overall calibration complete before the mask is published.
After preparation, the runner acknowledges playback restart only once the new
normal pipeline generation is observed in PLAYING; this closes the UI
calibration dialog without mistaking a preparation graph for Program playback.
Calibration-only runs that omit ice-mask generation retain that behavior.

Explicit sampling currently requires one pipeline context and exactly two
URI-MULTIPLE recorded camera sources with known durations. Unsupported sources
fail rather than silently selecting another frame. Automatic mode retains the
existing source support. Saved compatible masks can be reused without probing
media duration.

## Persistence and validation

`ConfigureStitching` publishes `rink.mask_frame` with the mask transaction:

- `selection`: normalized requested time or `auto`.
- `recording_time_ns`: resolved common position for explicit selections.
- `sources`: both physical chapter paths and camera-local seconds.
- `input_id`: the retained input of an explicit selection, adopted with the
  mask (`rink-mask-input/<id>/`, `docs/web-preview.md`).

The mask remains tied to its existing stitched-output generation. Reuse checks
the effective selection, and explicit selections require complete sampled-frame
provenance. Masks saved without a selection stay reusable only where the
effective selection is `auto`. Changes
through the configured default, profiles, game YAML, or CLI therefore also
require a new mask without requiring another alignment solve. Publication checks the selection again
under the existing configuration lock to reject superseded work.

Focused tests cover parsing/inheritance, UI save/reload and mask-only
invalidation, legacy/malformed provenance, and GPU lifecycle selection/reuse.
The synthetic GPU fixture uses AKAZE/OpenCV mapping and a deterministic test
rink profile; it exercises actual decoding, GPU stitching, and publication
without requiring rink segmentation model inference.

## A saved mask of another rotation

The name of the stitched output a mask was made for,
`rink.stitched_output_generation`, carries that output's post-stitch rotation.
The launcher reuses a saved mask only where that whole name is the one it
forms for the launch's output from the configured rotation, and the stitcher
loads a mask only of the output it makes, so a mask of another rotation is
never played. The NVIDIA launcher drops such a mask before its check
(`Configurator::invalidate_rotation_dependent_cache_if_needed`), at a launch
whose stitcher is active and that has no view edit pending. It finds one in
two ways:

- The rotation in the saved output's name is not the launch's. A launch has
  two rotations. One is the configured number, by which the launcher names
  the launch's output. The other is the number the stitcher is given for it
  and names what it makes by: the application hands the stitcher the rotation
  as a float written at six significant digits (`HmStitcherRotation.h`), so a
  game saved at 2.4999999 has the output of 2.5. A saved output of either
  rotation is the launch's, and each comparison is exact, as the names' is.
- Its record, `stitching.generated_field_mask_post_stitch_rotate_degrees`,
  differs from the launch's configured rotation by more than 1e-6. The record
  is the rotation of the launch that last dropped a mask. Without a record a
  rotated launch drops the mask, and an unrotated launch does where the game's
  own rotation is not zero. The record is all the launcher has for a game that
  names no output.

Either way it writes the launch's configured rotation as the record.

What goes is the output's name, the saved scoreboard corners or a saved choice
of no scoreboard, the stitched snapshot and the mask's files, an operator's
painted strokes (`rink_mask_paint.png`) among them. A launch that uses the
mask prepares it again at the selected time. A launch that uses none, a
calibration-only one for example, drops the same things and makes nothing. The
calibration's `rink_mask_status` and `rink.mask_frame` stay as they were until
a mask pass writes them.

The name has to decide because a mask can be published without a record.
Changing the rotation during playback publishes the turned output's mask and
leaves the record at the launch's rotation. Where a Play at the turned
rotation follows, as the desktop's next Play in the same session does by
passing it as a draft, the record's rule drops that mask and writes the turned
rotation, and a later launch at the saved rotation differs from the record and
plays. Where no Play at the turned rotation follows and the rotation is not
saved, the next launch runs at the saved one: the game reopened, another
session, the command line. By the record alone that launch found nothing
stale: reuse refused the mask, the mask pass that followed could not replace a
completed output ("Cannot replace a completed stitched-output generation
outside a pending calibration epoch"), and the launch waited five minutes for
a restart that could not come and ended with status 13, every time until Clean
Stitching.

Two cases stay with the record alone:

- a name that does not read as one;
- a game whose rotation is being changed in a running Play, where that
  authorization owns the output until it is committed or retired. The record's
  own comparison does not look for one: where the record differs from the
  launch it drops the saved output and the pending one with it.

The launcher can say which output the stitcher makes because nothing in a
launch's configuration gives the stitcher another rotation than the one the
launcher resolves (`effective_stitch_output_rotation`: the stitcher's own key,
then `stitching.post_stitch_rotate_degrees`, with its aliases and
`--stitch-rotate-degrees` mapped onto them). `create_hmstitcher_bin` hands the
stitcher's settings to its element, and the element's start decides what the
stitcher ends with: it applies the private settings in order, where the
stitcher keeps the last rotation it is given, and then a typed rotation or
output epoch that was set after them. So:

- The launch's rotation is the last of the private settings, after the
  application's own and after the stitcher's `private-properties`. A rotation
  among those, under any of the four names the stitcher reads one by, is
  followed by the launch's.
- Among the stitcher's `properties` a rotation is not applied, and an output
  epoch or the element's private settings whole stop the launch. Each is
  found by the property GObject finds for the key, so by every spelling
  GObject accepts: `_` for `-`, the element's type ahead of `::`. The typed
  rotation is the launch's, set ahead of the private settings and not again.
  Set after them the element would apply it in their place as six decimals,
  which is another number than the six significant digits at an angle such as
  0.0123457.
- An output epoch among the private settings stops the launch too: it would
  keep its authorization and scoreboard corners past the rotation that follows
  it. So does a `;` or `=` in the stitcher's `stitch-compute-precision`, which
  the bin writes into the private settings, as in its blend mode and renderer.
- Where the stitcher's own rotation key is null at a layer that outranks the
  game's rotation, the launcher steps over it and the mapping writes the
  rotation it resolves into the key. The application's parser reads the
  stitcher's group alone and gave the stitcher no rotation there.
- The element keeps its private settings as a C string, which a NUL would end
  ahead of the launch's rotation. The parser refuses a NUL in a private
  setting's name or value, where it refuses `=` and `;`, and the bin reads the
  element's settings back and stops unless they are what it wrote.

Before this, each of the first four could give the stitcher a rotation the
launcher did not know: a rotation among the stitcher's own `properties` or
`private-properties` outranked the launch's. A NUL gave it none. The launch's
rotation was then the seventh of the application's own settings, ahead of
`private-properties`, so a NUL among those ended the settings behind it. The
fifth is what the rotation's last place depends on. A pipeline that writes a
section twice, the stitcher's group for one, was and is refused before any of
it (`Configurator::load_sub_configs`). `stitcher_launch_rotation_test` follows
each from the configuration through that check, the mapping, the parser and
the bin to the element's settings. It runs no `complete_configuration` and
never starts the element: the order in which the element applies its settings
is read from `gstvideoprep.cpp`, and a way to give the stitcher another
rotation that the test finds has to be tried in a launch. A launch the bin or
the parser refuses has already run the rule above, so a saved mask of another
output than the launch's goes at that launch too.

A launch at an angle six digits do not hold, with the mask at a selected time,
still ends without playing, as it did: the stitcher's mask pass publishes the
output of the six-digit angle and the launcher goes on asking for the output
of the configured one. With the mask's time `auto` such a game plays. Where
the saved output is the one the stitcher makes, the launcher leaves the game's
mask and corners alone in both.

## Editing the rink mask

In **Stitched → Rink**, enable **Edit rink mask after detection**. The setting
is saved in Defaults or the game preset as `hstream_ui.paint_rink_mask`. The
next interactive calibration or Program run asks for a review when it needs a
mask or encounters an older automatic mask. Green shows the detected ice.
Choose **Paint** to add ice or **Erase** to remove detected or painted ice.
Click for a spot or drag for a stroke. Erasing reveals the original stitched
image. Both modes use the same diameter in preview pixels. **Undo stroke**
reverses the last edit. **Apply mask** saves the edits in stroke order.
The saved mask must contain some ice. **Use detected mask** discards the draft and accepts detection.

Each review belongs to one detection attempt. Starting another detection
retires the old editor even when the source frame and stitched dimensions
match. Saving publishes the full-resolution mask and revised rink geometry in
the existing artifact transaction. The selected frame and recording timestamps
remain bound to that mask. Replaying a reviewed mask reuses it. Unattended jobs
use automatic detection unless a supervising interface services review prompts.
