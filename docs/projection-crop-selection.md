During desktop setup, the crop editor opens after panorama alignment and post leveling, before final stitching
maps and scoreboard selection. **Full canvas — no cropping** is selected by default. **Use crop** saves the
choice and continues setup; cancelling stops setup. The choice is remembered, including no cropping. The
editor is offered again when the projected camera geometry changes, such as a new alignment, projection,
projection parameters, or leveling angles. Changing only crop bounds or output resolution does not require
another confirmation. Reset Controls puts the crop back to its default and, on the desktop and in the browser
alike, leaves the record that this geometry was reviewed: a new alignment after it offers the editor again only
if its geometry is another, and a view change that reuses the saved alignment does not offer it. Games with an
existing calibration and no recorded choice are prompted before playback.
Startup first checks that the saved calibration matches the current camera, lens and projection settings.
If those settings changed, crop review waits for the new calibration. **Cancel playback** returns to Stopped;
it does not report a playback failure.
The UI uses the runner's version-aware metadata parser, so reusable legacy calibrations still receive crop review.

Use **Stitched → Projection → Adjust crop…** to control how much of the projected rink is retained. Stop
playback before editing. This control is available with the Nona mapping backend, for a game whose saved stitching
calibration is complete (or lacks only its rink mask): the editor works on that calibration's images. Until then the
button and its Tools menu entry are disabled, and the tooltip says what to do first: "Complete and save stitching
calibration before adjusting its geometry.", for a game that was never calibrated or was cleaned and while a saved
change waits for its calibration alike. The browser's button follows the same rule.

- **Auto — keep ice and scoreboard** includes both the ice mask and scoreboard. On each side it adds 10% of
  the full panorama width beyond whichever extends farther. The top sits 10% of the full panorama height
  above the scoreboard, or above the ice if there is no scoreboard. Auto keeps any ice above that line.
  The bottom ends at the lower edge of the ice or scoreboard with no padding. All edges stay within the canvas.
  Auto uses compatible painted masks and saved scoreboard selections. If neither region is available, Auto
  keeps the full canvas.
- **Full canvas — no cropping** removes all cropping, including any saved manual trim.
- **Manual** lets you drag the rectangle's edges or corners, move it by dragging inside, or enter the percentage
  trimmed from each side. When selected, Manual starts with the rectangle currently shown by Auto or Full canvas.
  **Keep full width** is unchecked by default; selecting it sets left and right trim to zero while preserving the top
  and bottom. Turn it off again to restore the previous horizontal trim.

In **Frame the rink**, scroll over the preview to zoom at the pointer. Shift-drag or middle-drag to pan,
including inside a manual crop. **Fit Image** returns to the full canvas. **Show rink mask** highlights
the ice used by Auto in green when a mask is available. These inspection controls work in all three modes
and leave the crop percentages unchanged.

To change the margins, override either fraction in the user defaults or the game's `_hockeymon/config.yaml`.
The game takes precedence for each value. The shipped settings in `configs/baseline.yaml` are

```yaml
stitching:
  auto_crop_horizontal_margin_fraction: 0.10
  auto_crop_vertical_margin_fraction: 0.10
```

Each fraction must be between 0 and 1 inclusive. Zero removes padding on that axis. On a 4000 × 2000
panorama, the defaults add 400 pixels on each side and 200 above, where space permits. Auto rounds
each margin to the nearest pixel. Changes apply to the next Auto estimate, calibration or reframe. Existing
maps stay in place until you regenerate the view. Full canvas and Manual ignore these settings.

If Auto cuts off too much horizontally, switch to Manual and select Keep full width. Adjust the top and bottom
to taste. Manual starts from the estimated Auto rectangle currently on screen, including when Auto was selected only
after opening the dialog. If the estimate is still being calculated, it replaces the untouched initial rectangle when
ready.
Black corners can remain when retaining the full ice and scoreboard. The rectangle shows the retained area.

A trim you are typing in stays as you typed it. The editor writes a number into that field in two cases. One is
that the trim itself changes: when the estimate replaces the untouched rectangle, or when you drag the rectangle
on the preview, which leaves the keyboard in the field. A render or an estimate that ends in the meantime does not
put the old number back into a field you have emptied. The number gets its four decimals, and an emptied field its
trim again, when you press Return or leave the field.

The other case is a number the field does not keep. Undo and redo can bring back a number that is above the field's
limit by now, because the opposite edge has moved since. The field does not take it and the trim stays what it was.
The editor writes the trim over that number the next time it redraws the trims, which it does when the rectangle or
the mode changes, when a render starts or fails, when a rerender ends and when the estimate ends. It writes the trim
also when the opposite edge has moved back by then and the number would fit again. Until that redraw the field shows
the number, unless you press Return or leave the field first, which shows the trim again as well.

Two things the field does by itself are outside this rule, and neither changes a trim: it can write a trim that
was set with the arrow keys or the field's buttons back over what you are typing when the opposite edge is brought
right up to its own, and a field cleared with Ctrl+U can stay empty at Return and after you leave it, until the
next redraw.

Return in a trim field also presses **Use crop** when it is available. Only a trim that changes is an edit: Return
in a field whose number you did not change, emptied or not, leaves the rectangle untouched.

During setup, **Use crop** is available from the moment the dialog opens. It waits for neither the preview nor the
estimate: Manual saves the rectangle shown, Full canvas the whole canvas, and Auto only its choice, which calibration
turns into a rectangle. The one exception is that untouched Manual rectangle taken from Auto before the estimate is
ready: the estimate is about to replace it, so **Use crop** waits for the estimate and the line under the trims says
so. Editing the rectangle makes it yours and ends the wait. So does a preview that fails or an estimate that finds
nothing.

Outside setup, in **Adjust crop…** and in the crop review before playback, **Use crop** waits as it always has, and
as the browser's saved editor does: while the preview is being rendered, a blended rerender included, and while the
estimate runs. It is available until the render starts, and again once the render has failed or the estimate has
ended. The line under the trims names an untouched rectangle that Auto is about to replace there too. Editing it
keeps your rectangle. **Use crop** still waits for the render and the estimate.

Answering or cancelling stops a render and cancels an estimate that is still running. Neither waits for a model that
is still loading. A dialog that goes away does wait, once and for at most two seconds, while a running estimate reads
its first files: the rendered preview and, for a saved calibration, its saved masks, which are read under the lock
that saving takes.

A choice is bound to its calibration as soon as the dialog has checked its snapshot, before the preview is drawn,
and **Use crop** refuses it if the calibration has changed since. A refused answer leaves the dialog as it was: a
render or an estimate that is running goes on, and the refusal stays in the status line while they do. Asking for a
rerender afterwards puts that render's progress, or its failure, in the line again.

![Manual crop retaining the full rink width](images/projection-crop/manual.jpg)

**Use crop** returns the selection to the main controls. **Save Preset** saves it in the game's private config and
requests an edited view from the saved optimized NONA alignment. The next calibration regenerates projection,
maps, seam, and panorama without repeating control-point matching or optimization. Published artifacts remain
available until the replacement commits, and cancellation preserves the request for retry. Legacy projects require
AUTO canvas; unsupported or missing source geometry produces an error while preserving the existing result.
**Cancel** discards the dialog's edits.
The existing Auto checkbox remains available in the main controls.

Percentages refer to the **full projected canvas**, not the previously cropped image. For example, left/right
trim of 0%, top trim of 20%, and bottom trim of 10% saves:

```yaml
stitching:
  projection_framing:
    auto_crop: false
    crop: [0, 1, 0.20, 0.90]  # retained left, right, top, bottom bounds
```

The still preview is rendered from saved camera images and calibration at no more than 1600 pixels on either
axis. It defaults to NONA's faster hard seam. Select **Blend preview seams (slower)** to rerender the full preview
with blended composition. NONA's verbose stages appear in the dialog; rendering remains cancellable and has a
20-minute safety limit, while other Hugin helpers retain their 60-second limit. It does not read back live GPU video
frames. Auto's advisory estimate uses CPU inference with installed models. Calibration renders a bounded
uncropped still of the leveled projection, runs the same detectors, and pads the rectangle at the output scale.
When **Paint ice mask** is enabled, review that uncropped still before Auto sets the final bounds. The resulting
mask stays with its map generation. Playback masks still come from the selected recording frame and keep their
individual detection layers. Crop brush edits carry forward into that result, and the paint editor can review
the selected frame. That editor saves its strokes with the playback mask so compatible edits survive the next
Auto reframe. The reframe also uses compatible saved scoreboard selections.
Pending reframes retain that evidence until the replacement maps commit. If the calibration's files are missing, it is busy, or it does not match the current camera/projection settings, the
editor explains why its preview is unavailable. Mode selection and numeric trims remain available; save and calibrate
the current geometry to enable the preview.
The button does not open the editor on an incomplete calibration. Should the saved state change between that check
and the editor's own, an incomplete or failed calibration is reported directly in the empty preview area, with
instructions to finish calibration and reopen Adjust crop. Missing calibration files and image-loading errors are
reported separately.

Camera image references may be relative (`left.png`, `right.png`) or absolute paths into the same game folder,
as emitted by Hugin/HockeyMON. Crop and leveling previews validate the ordered references and rewrite them
only in their temporary projects so rendering always uses the copied snapshot images. Published projects and
calibration generation/revision identities remain unchanged.
Leveling also accepts the current version-9 canvas metadata, which adds the control-point resolution.

Run the preview path regression, or a read-only crop/leveling smoke against a configured game, with:

```sh
bazelisk test --config=opt --cpu=k8 //src/apps/hstream-ui:calibration_preview_test
QT_QPA_PLATFORM=offscreen bazel-bin/src/apps/hstream-ui/calibration_preview_test "$HOME/Videos/gse-16a"
```

To check the main window's startup decision against a saved game without launching playback or saving settings:

```sh
bazelisk build --config=opt --cpu=k8 //src/apps/hstream-ui:hstream_ui_test
QT_QPA_PLATFORM=offscreen bazel-bin/src/apps/hstream-ui/hstream_ui_test --crop-preflight "$HOME/Videos/gse-16a"
```

This check passes when the crop was already reviewed or review is deferred until calibration, and reports a failure
if startup still opens a crop dialog.
