# Play tracking overlay

The **Play tracking** preview layer draws what the Program camera is steering
toward, the thresholds it holds inside, and which rule moved it on this frame.
One function builds it for the Program and Stitched previews, the browser
preview and Camera Experiments. It reads tracker metadata only: it reads no
video, and the tracker's motion code reads nothing it writes.

`src/gst-plugins/gst-playtracker/PlayTrackerOverlay.*` builds the marks from the
stepped tracker. `DsPlayTrackerDrawCpuToDisplayMeta` in `PlayTrackerCtx.cpp`
writes them as display metadata, which the preview's Play layer and Camera
Experiments already consume.

Positions and sizes are in panorama pixels, so they are true to the picture.
Line widths are screen pixels, so the marks stay readable at any zoom. There is
no text: the Play layer's metadata carries rectangles, lines and circles only.

## Colours

| Colour | Subject |
| --- | --- |
| Orange | Panning |
| Blue | Zooming |
| Pink | A rule that overrode smooth motion: a hard stop, the breakaway detector |
| White, dark edged | The frames, wanted edges and the vote scale |
| Grey | The cluster boxes (translucent), the arena, skaters too slow to count |

## The camera's boxes

| Mark | Meaning |
| --- | --- |
| Heavy white rectangle | The Program frame: the follower box, which is the crop |
| Thin white rectangle | The play region the frame follows: the fast box |
| Translucent grey boxes | The largest group of skaters at two and at three clusters. Their union is what the camera frames |
| Pink cross on a skater | A skater dropped from a group for standing too far from the rest |
| Thin grey rectangle around the rink | The arena the camera stays inside, when it is smaller than the picture |
| Orange line just inside an edge | That edge is against the arena, so the pan cannot go further that way |
| Blue rectangle just inside the frame | The size is at its smallest or largest, so the zoom cannot go further |

With rink-aware framing on, the crop can differ from the follower box. Both are
then drawn: the heavy rectangle is the crop, and the thresholds below belong to
the thinner one, the camera's own box.

## Zoom

Each axis has a dead band of its own. With the engine's thresholds, the width
axis asks for a change once the wanted width is 5% larger than the frame's or
8% smaller, and the height axis at 10% either way. Zoom-in aggressiveness
scales the two shrink figures. The frame keeps its 16:9 shape, so the two axes
decide together:

- The frame grows as soon as either axis wants more than its grow threshold.
- It shrinks only when both axes want less than their shrink thresholds.

So the outer half of the strip, from the frame edge out to the grow threshold,
is drawn on the axis nearer to growing. The inner half, from the shrink
threshold in to the frame edge, is drawn on the axis that is holding the size
up. Most of the time that is one axis, and the strip runs from one threshold to
the other along two opposite edges: left and right when the play is wide, top
and bottom when it is tall for its width. When the play has about the frame's
own shape, the two halves can be on different axes.

While the size changes, each axis moves at its own speed, and the engine then
restores the shape by growing the short side. The axis that asks for the larger
frame therefore sets the size: the one growing more, or shrinking less. Its
edges are the ones marked as moving.

| Mark | Meaning |
| --- | --- |
| Blue strip along an edge | The dead band of that edge's axis: outside the frame out to the grow threshold, inside it in to the shrink threshold |
| White line with a square | The edge the camera wants on that axis. A grey square means it is further away than drawn: the line is kept within four strip halves of the frame edge, so that it stays in the picture |
| Blue corners | The size is not changing |
| Solid blue frame edge | The axis that sets the size on this frame |
| Heavy blue strip edge | That threshold is moving the frame. A solid frame edge without one is a size braking to rest with its wanted edge back inside the strip |
| Blue arrow | From the threshold that tripped, how far the edge travels at this speed in the rest of the resizing time-to-destination frames. Its tip is on the wanted edge when that setting is what limits the speed and the wanted edge is drawn where it is. A short arrow is not drawn |

The engine resizes toward the threshold, not toward the wanted edge: it stops
when the wanted edge is back inside the strip. A size that has come to rest
after growing sits a fraction of a pixel past the threshold it chased, and is
drawn as at rest.

A size held at its smallest or largest is not changing, and is drawn that way,
with the rectangle just inside the frame, however much smaller or larger the
engine goes on asking for.

## Pan

| Mark | Meaning |
| --- | --- |
| Small orange circle at the frame centre | The freeze zone |
| Large orange circle | The release zone |
| White dot ringed in orange | The target: where the pan freeze test saw the destination centre. On an axis held against the arena it stays on the frame centre, as the test ignores that axis |
| Thin orange line | Frame centre to target |
| Orange arrow | Where the pan takes the centre at this speed in the rest of the time-to-destination frames. Its tip is on the target when that setting limits the speed, and short of it when the maximum speed or acceleration does. A held pan has none, and a short arrow is not drawn |
| Pink bar across the direction of travel | A hard stop: the Program frame or the play region lost most of its speed in one frame. The more speed it lost, the longer the bar. It fades over 24 frames |
| Orange tent at the bottom of the frame | How much of its speed and acceleration this rink position allows. The peak is centre ice; the shoulders are one minus the edge-scaling setting. The bar stands where the frame is along the rink, and its height is the engine's figure for that place, which the straight roof only approximates. A pink bar means the limits were lifted to catch a target far away |

One of the two zones is filled, and it is the one that matters now:

- Holding: the release zone is filled. The pan starts when the target leaves it.
- Moving: the freeze zone is filled. The pan stops when the target enters it.

The engine does not run the test for a box that is in a breakaway catch-up
window, and neither zone is filled on such a frame. The detector gives that
window to the play region, which has no hold of its own, so the Program frame
keeps one zone filled through a breakaway.

The zones are drawn by sampling the freeze test's own measure of distance,
which the engine exposes, at the two distances the test compares it with. That
measure is plain distance today, and the zones are circles. For any other
measure they are 32-sided outlines, which have no fill; the zone that matters
is then the heavier one.

## Braking

A brake promises to bring a box to rest over a number of frames. While one runs:

| Mark | Meaning |
| --- | --- |
| Orange ticks | One per promised frame, and one every few frames for a brake longer than 24. Each is as tall as the share of the entry speed promised there |
| Long white line | Where the box should come to rest |
| White bar on the box centre | The actual speed, on the same scale |

If the white bar stays tall while the ticks shrink, the brake is not braking:
the deceleration it asks for is capped by the acceleration limit. The pink bar
that follows is the speed that was left, dropped in one frame.

This is drawn for the fast box's overshoot brake and for the follower's brake on
a change of direction. A brake on a box that is barely moving is not drawn.

## Breakaway detector

| Mark | Meaning |
| --- | --- |
| Arrow on a skater | Its speed along the rink, as ten frames of travel. Pink arrows are fast enough to count; grey lines are not. A skater that is nearly still has no mark |
| Bar above the play region | The vote. From the middle outwards, the share of the group that counts in each direction. At the top of the arena the bar is below the play region |
| White notches on the bar | The share a breakaway needs. Greyed out when fewer than four skaters are voting, which is too few |
| Pink bar past a notch | More than the needed share is moving one way: a breakaway is declared. A share that only reaches the notch is not enough |
| Pink arrow from the group's centre | How far the detector moved the camera's target toward the leading skater |
| Pink ring | The leading skater |
| Pink play region | The catch-up window is running: the play region does not brake or cut its speed for a change of direction |

## Settings and what they change in the picture

Live means the picture changes on the next frame when the control is moved
during playback. The others apply at the next Play.

| Setting | Control | Shown by | Live |
| --- | --- | --- | --- |
| `rink.camera.zoom_in_aggressiveness` | Zoom-in aggressiveness | Inner edge of the blue strip, on both axes | Yes |
| `size-ratio-thresh-grow-dw/dh` (native) | none | Outer edge of the blue strip, by axis | No |
| `size-ratio-thresh-shrink-dw/dh` (native) | none | Inner edge of the blue strip, by axis, before zoom-in aggressiveness scales it | No |
| `rink.camera.follower_box_scale_width/height` | none | How far the wanted edge sits outside the play region | No |
| `rink.camera.resizing_time_to_dest_speed_limit_frames` | none | Length of the blue arrow | No |
| `rink.camera.follower_box_min_height_ratio` | none | When the blue inner rectangle appears | No |
| `rink.camera.sticky_size_ratio_to_frame_width` | none | Freeze zone radius | No |
| `rink.camera.unsticky_translation_size_ratio` | none | Release zone radius | No |
| `rink.camera.sticky_translation_gaussian_mult` | none | Cap on the freeze zone, with maximum speed X | No |
| `rink.camera.time_to_dest_speed_limit_frames` | Time-to-destination speed limit frames | Length of the orange arrow | Yes |
| `rink.camera.motion_overrides.max_speed_x/y`, `max_accel_x/y` | Max speed and accel overrides | Orange arrow stopping short of the target; freeze zone cap | Yes |
| `dynamic-acceleration-scaling` (native element property) | none; it can be set on the running element | Shoulders of the tent and its bar | Yes |
| `rink.camera.stop_on_dir_change_delay` | Stop direction-change delay frames | Number of brake ticks, on the boxes the control is applied to | Yes |
| `rink.camera.breakaway_detection.overshoot_stop_delay_count` | Overshoot stop-delay frames | Number of brake ticks on the play region | Yes |
| `rink.camera.breakaway_detection.min_considered_group_velocity` | Breakaway skater speed | Which skater arrows are pink | Yes |
| `rink.camera.breakaway_detection.group_ratio_threshold` | Breakaway group share | Position of the notches | Yes |
| `rink.camera.breakaway_detection.group_velocity_speed_ratio` | Breakaway catch-up gain | How fast the play region speeds up while it trails a breakaway's leading skater | Yes |
| `rink.camera.breakaway_detection.scale_speed_constraints` | Breakaway speed-limit scale | How fast the play region may then move. No mark of its own | Yes |
| `rink.camera.breakaway_detection.nonstop_delay_count` | Breakaway nonstop frames | How long the play region stays pink | Yes |

The five breakaway detection controls are on the Motion tab and in Camera
Experiments. A group share of 100 means a breakaway is never declared. With the
HockeyMON runner they apply at the next Play.

## Limits

- The default AMD runner has no Play layer; see `docs/amd-gpu.md`.
- The older `plot-play-tracking` display surface is given the same marks. It
  scales line widths with its render scale and does not fill the pan zones.
- Camera Experiments keeps one drawing per sample in memory, within its
  existing 128 MiB bound per drawing set.
