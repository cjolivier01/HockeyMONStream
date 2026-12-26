HStream's **Stitched → Rink** tab groups the rink selector, pitch and roll controls, **Reset to rink defaults**,
**Level rink…**, the automatic leveling-dialog option, and the ice-mask frame settings. Vallco inherits −23.8° pitch
and +4.3° roll; Sharks Ice inherits −15° pitch and 0° roll. A saved game angle overrides the rink profile, including when it happens to
equal that profile's default. **Reset to rink defaults** removes the override.
Changing the rink while a game override is active keeps the override. No rink selection inherits zero rotation.

When NONA applies a nonzero rink pitch or roll, **Program → Crop Rotation** shows zero for both sides and disables
the controls. The tracker uses the same zero angles so its crop geometry stays aligned with the Program view.
This applies to angles selected from posts or corners, manually entered angles, and inherited rink defaults. The saved crop
angles are retained and restored when pitch and roll are both zero or the mapping backend changes to OpenCV.
Yaw alone does not disable crop rotation. Final stitched-output rotation remains a separate setting.

For an already completed NONA calibration, saved angle changes reuse its optimized alignment and control points.
Only projection, maps, seam, panorama, and downstream rink data regenerate. The old result remains published until
the edited view commits. Cancel/retry retains the original alignment and request, and does not repeat leveling or
crop questions for accepted settings. Legacy projects require AUTO canvas; unverifiable or missing source artifacts
fail without falling back to a new solve. See [alignment preservation](preserve-stitching-alignment-design.md).

During a NONA stitching calibration, HStream now opens the post selector immediately after panorama alignment. This
step is optional: **Skip leveling** continues with the configured angles. It is not shown for the OpenCV mapping
backends because their planar transforms do not consume Hugin's shared camera-space rotation.

To measure the angle during calibration:

1. In each source image, click the top and bottom of upright wall or glass
   posts. Select at least three posts total, including both cameras, with good horizontal separation. Four or more
   long posts work better than short or clustered marks. Ceiling beams and rink corners are unsuitable references.
2. The estimate updates automatically shortly after every selection or dragged-point adjustment. The dialog rejects
   poorly conditioned selections and reports how many posts agreed and their angular residual. Scroll to zoom and
   drag the background to pan.
3. Use **Next** and **Prev** to cycle through **Left camera → Right camera → Preview** (wrapping at either end).
   Entering Preview finishes any pending estimate and renders the current angles. Inspect both rink ends and the
   walls. After adjusting pitch or roll, leave and return to Preview to render again. An unchanged preview is reused.
4. Click **Use angles** to continue calibration with the displayed rotation, **Skip leveling** to continue with the
   previously configured rotation, or **Cancel calibration** to stop the whole calibration run.

Posts are the default method every time the dialog opens. To level from four ice-plane points instead, check
**Select rink corners**. Select two corners at one end of a rectangle in **Left camera**, then the two corners at
the other end in **Right camera**. Click the same side board first in both images. The intersections of the two
blue lines with straight boards at ice level are suitable references. Arbitrary points along the rounded rink
corners do not define a rectangle and cannot provide a reliable level estimate. All four points are required;
the dialog rejects nearly aligned rays and inconsistent corner order. A rectangle angle mismatch is advisory;
**Use points anyway** lets you inspect the estimate in Preview. Runaway calibrated lens-center offsets are rejected
before point selection, with a camera-calibration error. During a new solve, rejection tries the remaining frame
pairs before reporting failure; moving the selected corners cannot repair collapsed camera geometry.
Switching methods preserves each method's marks for the current dialog session and resets the displayed angles
before estimating from the restored marks. Both methods estimate pitch and roll while preserving yaw.

There is no second feature-match or panorama-optimizer pass. The explicit preview starts from a private copy of the
preserved aligned PTO, applies the same projection, parameters, rotation, FOV, canvas, and crop rules as final
calibration, then downscales that framed PTO and runs `nona`. This keeps automatic framing in the preview identical to
the approved final view. Only after **Use angles** or **Skip leveling** does calibration render the final
full-resolution maps, seam and panorama (`stitching/PanoramaRender` in process, or `nona` and `enblend` where it does
not apply or `stitching.canvas_renderer: hugin` asks for them). If the rotation changed, HStream reapplies only the
inexpensive projection/framing step before those final outputs. If the calibration backend terminates while selection
is open, the selector closes without returning a stale Skip response.

**Stitched → Rink → Level rink…** remains available for an already calibrated game. That version uses **Cancel**
instead of **Skip leveling** and returns the accepted angles to the controls; choose **Save Preset** to apply them and
trigger the normal stitching invalidation flow. Until the game's saved calibration is complete (or lacks only its rink
mask) the button and its Tools menu entry are disabled, with the tooltip "Complete and save stitching calibration
before adjusting its geometry.", for a game that was never calibrated and while a saved change waits for its
calibration alike; the browser's button follows the same rule. Accepted angles that are saved are such a change: the
button waits for the Play that applies them.

**Use saved rink landmarks** reuses the map editor's saved manual or assigned
automatic observations from both camera images. It validates their calibration,
recomputes their rays in a background task, and derives pitch/roll while keeping
yaw. A fitted map supplies its plane. A partial map can instead supply explicit
near/far board intersections for both goal lines (or a matching rectangle from
the centre/blue lines). Duplicate observations must agree. An arbitrary detected
line segment is not treated as a pair of board intersections. Insufficient marks
produce an explanation and remain saved for later completion.

The map editor requires applied leveling and completed calibration; it has no
leveling handoff button. **Use saved rink landmarks** remains available in the
leveling dialog for revisiting an existing setup. Successful reuse renders
**Preview** directly, with the saved source observations visible in yellow on
both camera tabs. Adding manual leveling points clears this reference overlay
and starts a new estimate. Inspect **Preview**, then **Use angles** and **Save
Preset**. Changing calibration invalidates the map's playback binding until it
is reviewed and saved again. Imported leveling does not rewrite map evidence.

In the post-calibration editor, **Cancel**, Escape, and closing the dialog discard its changes, even after estimating
or rendering a preview. An accepted selection also remains staged until Save Preset (starting playback saves a
staged selection first). The dialog and preset save both check that the original calibration still matches before
accepting an estimate.
Camera/FOV, matcher, and reference-frame changes require calibration before selecting posts. A staged estimate
cannot be saved with changed input controls. The snapshot also records the private config, so concurrent changes
to game settings reject the estimate; saved calibration marked pending or incomplete must finish first.
The original game images, project and maps are never overwritten by preview rendering.

![Selecting upright posts in the left camera image](images/rink-leveling/selection.jpg)

![Inspecting the estimated angles with the saved Sabercats framing](images/rink-leveling/preview.jpg)

The measurement uses exact Hugin lens calibration: `pano_trafo` maps source-image endpoint coordinates to rays
using a private equirectangular project. Each upright post defines a plane through the camera center. A robust fit
finds the shared vertical direction from those planes, estimates pitch and roll, and preserves yaw. It removes the
published project's previous rotation using matrices before fitting; it never subtracts Euler angles or rotates
the two registered cameras independently. The corner method intersects the planes of opposite rectangle edges
to find two horizontal vanishing directions, then uses their cross product as the ice-plane normal. It resolves the
normal's sign toward the upright panorama hemisphere; the selected-ray half-space only rejects crossed or near-horizon
marks. It assumes the camera is above level ice and uses the same calibrated rays and rotation handling as posts.
Unsupported translated-camera projects and mismatched image sizes fail
with an explanation. Older NONA provenance (versions 2–7) predates this common rotation and implies zero.
The desktop selector requires camera metadata (version 7 or newer) to verify the selected model; older games
need one calibration with current camera settings first. The offline geometry helper can still read older projects.

The fit establishes physical level; the preferred visual framing can still benefit from manual adjustment.
Approximate marks on eight Sabercats posts produced pitch −30.810° and roll +0.159°, with six consistent posts
and 1.32° RMS angular residual. That differs from the visually tuned −35°/+3° preset; inspect the preview before
accepting a fit, especially with rough marks or posts that are not actually vertical.

The preview uses `pano_modify` and `nona` on temporary still files, at a maximum full-canvas width of 1600 pixels.
It preserves source bit depth so 16-bit camera stills display correctly. The preview defaults to NONA's faster hard
seam. Select **Blend preview seams (slower)** on the Preview tab when seam quality matters for inspection. Verbose
remapping and composition stages appear in the dialog while it renders. The renderer remains cancellable but has no
fixed timeout, while the other Hugin helper processes are bounded to 60 seconds.
This is an offline calibration operation; playback continues to use the existing GPU remap path with no added
per-frame CPU readback. Hugin tools must be available on PATH. The repository's Qt frontend is currently excluded
from the Jetson build; the geometry helper is included in cross-platform validation.
The full x86 build and all four targets below passed. The geometry library and test cross-built for Jetson, and
the test ran successfully on `stubby`; its optional Hugin subprocess checks skipped there because those tools were
unavailable. The same subprocess checks and real-image preview ran successfully on the x86 workstation.

Validation targets:

```sh
bazelisk build --config=opt --cpu=k8 //...
bazelisk test --config=opt --cpu=k8 \
  //src/libs/stitching:rink_leveling_test \
  //src/apps/hstream-ui:rink_leveling_dialog_test \
  //src/apps/hstream-ui:scoreboard_selection_dialog_test \
  //src/apps/hstream-ui:hstream_ui_test
```

Geometry tests include synthetic known rotations, noisy and outlier marks, insufficient spread, repeated fits,
rectangle corners with invalid order or geometry, and installed Hugin round trips. Dialog tests cover wrapping
Next/Prev navigation, pending-estimate rendering, preview reuse/invalidation, method switching and mark restoration,
preview/accept/cancel, cancellation during rendering, stale
source rejection, and invalid dimensions. Main-window tests cover rink changes, explicit overrides equal to defaults,
and returning to inheritance. A real-image integration and screenshot check can be run without changing the game:

```sh
QT_QPA_PLATFORM=offscreen bazel-bin/src/apps/hstream-ui/rink_leveling_dialog_test \
  "$HOME/Videos/sabercats-16a-preferred" /tmp/rink-leveling
```

This uses the documented approximate Sabercats marks and writes `/tmp/rink-leveling-selection.png` and
`/tmp/rink-leveling-preview.png`. It verifies the actual 16-bit still preview contains visible rink pixels.
