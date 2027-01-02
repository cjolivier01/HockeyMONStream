# Scoreboard selector proposals

When `rink.scoreboard.perspective_polygon` is missing, the native selector
proposes a quadrilateral from the October 15 Mask2Former R50 scoreboard model
(best iteration 4000). The desktop dialog and browser show the same editable
draft. Only Save publishes it through the existing canvas-generation checks.
Existing selections, including the four-zero disabled sentinel, skip model
lookup, download and inference. This includes games that saved only a native
`scoreboard-perspective-polygon`/`scoreboard_perspective_polygon` CSV property
under `pipeline.hmplaycropper`, `properties`, or `private-properties`.
Reselecting a saved polygon starts from that polygon. No confident detection
leaves an empty editor; model/download errors are reported in the run log and
editor without disabling manual selection.

`ScoreboardSelector::Run` owns this one-shot work on the existing selector
worker before announcing its private URL. It uses the already pinned `s.png`
snapshot. One ONNX session processes the bounded color preview three times:
the full panorama followed by the left and right full-height crops. The crops
use the player detector’s two-tile geometry with 20% overlap, independently
of the player detector’s switch. Still-image crops retain the last row and
column. Panorama framing uses its existing single-view detector.

Each view feeds a fixed 2048×768 RGB tensor with ImageNet normalization and
zero padding. Of the 100 class/mask queries, at most ten are expanded one at
a time. A tile discards foreground components within one model mask cell
(four input pixels) of its interior cut. If the remaining mask has combined
class/mask confidence of at least 0.5, the detector fits a quadrilateral to
its largest contour. All corners are mapped through the actual preview crop
to source panorama coordinates. Only polygons that pass the editor’s corner
ordering check can compete or serve as evidence of clipping.

A second view can identify a clipped board whose mask pulled back from the cut.
Its polygon must extend beyond that crop and cover at least 80% of the smaller
polygon. The smaller polygon is rejected if its area is below 80% of the
larger one. Separate boards compete on confidence. The highest-confidence
eligible polygon wins, with the full view first on a tie across views. An empty
result leaves the editor ready for manual selection. The run log records the
winning view and confidence or the empty result.

CUDA is selected when both a visible CUDA device and the ONNX CUDA provider
exist. Otherwise inference uses CPU. `hm::onnx::Session` releases a failing
CUDA session and retries once on CPU after GPU allocation exhaustion, during
either session creation or inference. Other inference errors are surfaced;
they do not trigger a CPU retry. Stop cancels asset transfer and inference.
The session and its GPU arena are destroyed before the selector URL is shown.
Saved-polygon playback performs no new work, and no frame processing path
loads the model, copies video to the CPU, or polls for suggestions.

The native asset is downloaded on demand to
`~/.hstream/models/scoreboard-mask2former-r50-3d7fc57ac7ab4513.onnx`.
The existing asset manager verifies its full SHA-256 and publishes it
atomically. `HM_SCOREBOARD_ONNX_MODEL` selects an explicit local model for
development/offline use; it must have the same tensor contract. HockeyMON
uses the matching portable TorchScript export with its existing PyTorch
runtime, so Python installations do not need ONNX Runtime or MMDetection.
Both exports come from `scripts/export_scoreboard_model.py`; the adjacent
`scoreboard-model.json` records source-checkpoint identity and export parity.

The authenticated `GET /initial?token=...` endpoint carries draft points and
status to Qt. A response cannot replace points after the operator starts
editing or submits. The browser embeds the same draft and fetches its status.
Neither response persists a polygon.

The desktop and browser display the same bounded still geometry from
`CalibrationImage::scoreboardPreviewSize`: at most 8192 pixels per side and
96 MiB of RGBA pixels, with both dimensions rounded down after proportional
scaling. Selection coordinates remain in the original `s.png` canvas. PNG
proxies use the existing row decoder and midpoint sampling, with one source
row plus the bounded output allocation; no full panorama bitmap or video
readback is required. Native input limits remain 65535 per side and 256 Mi
pixels. As in Qt, small PNGs use `QImageReader` (including interlaced images);
reduced PNGs use the row decoder, which rejects interlacing.

The CPU-only `hstream-web-job --scoreboard-preview REQUEST.json` entry point
advertises `scoreboard-preview-v1`. Its request is limited to 64 KiB and uses
schema `hstream-scoreboard-preview-request-v1`, a 32-character lowercase hex
`token`, absolute owned-run `root`, relative `source` ending in `s.png`, and
`source_identity` containing decimal-string `device`, `inode`, `size`,
`mtime_ns`, and `ctime_ns`. The helper opens every path component without
following symlinks, pins the original descriptor, and accepts sources up to
2 GiB. It verifies that both the descriptor and current pathname still match
the request before publishing.

The helper publishes `scoreboard-preview-TOKEN.png` and then
`scoreboard-preview-TOKEN.json` atomically without replacing existing files.
The receipt schema `hstream-scoreboard-preview-v1` repeats the token, root,
source and source identity; `source_size` holds original coordinates and
`preview_size` holds proxy dimensions. It binds the image basename, exact
`image_identity` and encoded PNG `sha256`. Encoded images are bounded to
128 MiB. A failed publication removes files created by that attempt; the
outer supervisor owns cancellation, deadline and remaining run cleanup.
Before retiring the temporary image name, the helper independently opens
the published name without following symlinks and verifies its inode,
identity and hash against the temporary descriptor. It destroys the
temporary file object before unlinking that name: a duplicate descriptor
retains the old NFS dentry, and Qt's temporary-file `close()` may retain the
OS handle. This prevents a delayed NFS silly-unlink from changing ctime
after the receipt. The final pin and pathname must still match the exact
post-unlink identity, hash and original source before receipt publication.
Consumers must reject stale tokens, changed source/image identities and
dimension/hash mismatches before exposing editor readiness. Image HTTP reads
serve an already validated proxy and never start this helper. This mode does
not read saved-calibration completion metadata or substitute a TIFF for the
current selector's PNG.

Earlier single-view validation on an RTX 4090, `2025-2026/chicago-3`: native model load plus
inference/postprocessing took 1.5 seconds on CUDA and 4.2 seconds on CPU.
The Python path, including panorama preparation and loading, took 4.5 seconds.
These are one-shot setup measurements, not video-throughput claims. Export
parity against the original raw heads had maximum absolute error 0.00056.
The proposal, selector protocol, Qt edit-race, and ONNX OOM tests cover the
runtime contracts without downloading models during ordinary unit tests.

The optional real-model test replays the native selector’s PNG sampling and
three-view search directly, including when the game already has saved corners:

```sh
bazel-bin/src/libs/stitching/scoreboard_proposal_test MODEL.onnx GAME/_hockeymon/s.png cuda selector
```

## A Save under a changed game

A page opens on one state of the game: its alignment, its stitched output, the
snapshot the page shows and the saved scoreboard. Save compares each with the
game under the game's locks before it writes anything, and refuses where one
is no longer the page's, in a sentence that says which:

- `Stitching artifacts changed while the scoreboard selector was open; reopen
  it on the current canvas`
- `The game scoreboard changed. Reopen the selector to review the current
  layout and corners.`
- `Stitched output changed while the scoreboard selector was open; reopen it
  on the current canvas`
- `Configured stitched output no longer matches the current rotation or canvas
  dimensions`
- `Stitched snapshot changed while the scoreboard selector was open; reopen it
  on the current canvas`

A rotation of the stitched output during Play is the plain way to one: its
commit retires the corners a page opened on, and the turned output's rink mask
publishes another output and another snapshot under a page that was asked for
while the mask was being made.

Such a refusal is the save's `ABORTED` status: it lost to a change of the game,
and nothing was written. It ends the selection and not the run that asked for
it. `ScoreboardSelector::Run` answers the page with the sentence (HTTP 500),
writes one line to standard error, `Scoreboard selection not saved:` and the
sentence, and returns `CANCELLED`. The play cropper takes that as it takes a
Cancel: it says `Scoreboard selection cancelled; keeping previous selection`,
keeps the corners it had, and the stream plays on. Every `ABORTED` of a save
counts, also one that comes from a lock's own recovery or from the read of the
alignment's identity, where a file of the game was replaced while the save
looked at it: that is the same loss to a concurrent change, before any write.
Before this, each of them was the cropper's error and ended the run, and an
archive the run was writing was left unfinished.

What an operator sees. The desktop's dialog shows "Could not save" with the
sentence and closes when the run's line arrives; the footer reads "Selection
cancelled. Previous scoreboard selection kept.", and the runtime log holds the
selector's line with the sentence. In the browser the Save's action fails with
the sentence, and the controls are ready again once the application reports
that the selection has ended. **Select scoreboard** then opens a page on the
game as it is.

A selection that was not made is not asked for again by the cropper, at a
first picture's page as little as after a Cancel there. A run whose operator
has no button to ask with, such as a managed run or an exported job that waits
at its first picture's page, therefore plays on without a board where it ended
with an error before. The page's sentence and the line on standard error are
what say so.

A save that fails for another reason still ends the run with the cropper's
error: the game no longer names a stitched output (`FAILED_PRECONDITION`, "Run
stitching calibration for this game before selecting its scoreboard"), its
snapshot is gone (`NOT_FOUND`), a lock cannot be taken, the settings cannot be
rewritten or published. A rotation during Play reaches none of these: its
authorization, commit and rollback rewrite the settings alone, and the turned
output's mask is published under the locks a save takes, where the output's
name and the snapshot are replaced and never absent. What takes them away is
Clean Stitching or another launch: the desktop offers no Clean Stitching while
its run plays, and another process is refused by the run's claim on the game.
The page's thirty minutes (`DEADLINE_EXCEEDED`) end the run too, and so does a
page that cannot be opened.

`scoreboard_selector_test` holds each refusal through `Run` and its page, the
lock's recovery among them, with four failures of a save that still end
`Run`. `playcropper_refused_save_test` holds the cropper through a refused Save
and the request after it.

## Reading the selected display

Program can read scores, clocks, period, shots and penalty slots from the
accepted corners during playback, including from an independent camera. A
calibrated layout tells the reader which cells belong to each field. See
[scoreboard readings and display modes](scoreboard-readings.md).

## Output scale

Program's **Scale (next play)** control, beside Select scoreboard and Position,
changes the final scoreboard width and height together. `1×` preserves the
existing size; `0.5×` halves it; `2×` doubles it. The baseline owns the `1.0`
default at `rink.scoreboard.scoreboard_scale`. Save Preset retains it for the
game or Defaults. Qt and the browser disable this control during playback.

The original selected corners and their canvas generation remain unchanged.
Both backends scale the requested destination dimensions before computing the
perspective transform and retain the current aspect adjustment and placement.
NVIDIA copies the original ROI on the GPU to normalize video alpha, then warps
it once directly into the final overlay rectangle. AMD samples the original
panorama directly into its output. Neither path resizes an extracted scoreboard
before the perspective warp or reads video back to the CPU.

Beside Scale, **Flip horizontally** mirrors the scoreboard left to right and
**Flip vertically** turns it top to bottom. Selecting both rotates the overlay
180 degrees within its final rectangle. The two settings apply on the next
Play and Save Preset retains them. The baseline sets
`rink.scoreboard.flip_horizontal` and `rink.scoreboard.flip_vertical` to false.
