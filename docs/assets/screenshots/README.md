# Screenshot and animation provenance

Captured from the running `hstream-ui` on 2026-09-09, using `vegas-kings-1`.
The source checkout at capture start was `06d72120`. The previews show second-period game
action around 25 minutes into the recording. The visible transport timestamps
identify the individual captures.

| Asset | UI view | Visible playback time |
| --- | --- | --- |
| `vegas-kings-program.webp` | Program preview with live tracking controls | 25:49 |
| `vegas-kings-stitched.webp` | Stitched panorama with controls collapsed | 25:37 |
| `vegas-kings-camera.webp` | Camera 1 source preview | 25:22 |
| `vegas-kings-mapping.webp` | Stitched preview with the legacy Algorithms controls | 25:56 |

The game's saved calibration uses SuperPoint + LightGlue, NONA, GoPro Hero 11
camera geometry, and General Panini projection with parameters `100, -10, -10`.
The horizontal projection field of view is 185 degrees, with automatic canvas
sizing, saved leveling angles `[0, -24.675, -1.107]`, and a manual crop. The
resulting stitched canvas is 13875 × 3853; the Program output is 7680 × 4320.
Those canvas and leveling figures describe the calibration as of 2026-09-09. The
game was recalibrated on 2026-09-12 to a 13891 × 3388 canvas with leveling
`[0, -21.247, -1.088]`, which is what the README assets below were built from.

To refresh these assets:

1. Make an isolated copy of the game's configuration and calibration artifacts,
   with symlinks to its camera recordings. Set `HM_GAME_DIR` to that copy's parent.
2. Launch `bazel-bin/src/apps/hstream-ui/hstream-ui` on an NVIDIA X11 display,
   load the game, enable Render video, and play in Program mode.
3. Seek to roughly 25 minutes, wait for the preview to resume, and choose frames
   showing active play. Inspect the footage rather than selecting on time alone.
4. Capture the Program, Stitched, and Camera 1 tabs. Expand Stitched Controls
   and select Projection for the mapping screenshot (the existing image predates the Alignment/Projection split).
   The geometry controls are disabled during playback, as shown in the application.
5. Capture the application window at 1600 pixels wide. Crop off the bottom
   runtime log while retaining the transport, tabs, video, and preview status.
   Save WebP images at quality 88. Update the HTML dimensions if sizes change.

These are window captures of the real GPU previews. Image processing is limited
to cropping the runtime log and WebP compression. Check `docs/index.html` at
desktop and mobile widths, including every full-size image link, after updating.
`vegas-kings-program.webp` is also embedded in the repository `README.md`, so check
that file too when re-capturing it.

## Camera experiments

`camera-experiment-original.webp` and `camera-experiment-slower-pan.webp` were
captured from the real Camera experiments dialog on 2026-09-10 on an NVIDIA
RTX 5090/X11 display. The input is the uncropped `sabercats-16a` stitched archive;
a fresh production detection/tracking run recorded the exact native replay
inputs and checkpoints from that video.

Both images show sample 1200, 9.994 seconds into a 20-second selected range
(video PTS 619.886 seconds). The trial overrides follower pan speed X to 1.5
and acceleration X to 0.2. The original camera's left edge is 15.9 pixels and
the trial's is 754.2 pixels at this same sample, demonstrating the effect of
slower panning from identical historical state and observations.

The opt-in `camera_experiment_dialog_test --e2e` exercises actual GPU playback,
paused matching-frame stepping, original/trial comparison, and looping. It
captures the presented GPU texture once and combines it with the actual Qt
dialog. Processing is limited to resizing to 1600 pixels wide and WebP quality
88 compression. No video frames or UI controls were fabricated. See the
[experiment workflow](../../camera-experiments.md) to reproduce with your own
recording and corresponding media time binding.

## README assets

The first four were assembled on 2026-09-30 on an NVIDIA RTX 5090, from source
checkout `0055cc53` (the branch point for that work). The two tracking images
were rendered on 2026-10-27 on the same machine; their own section below records
their checkout and command.
These six files, plus the existing `vegas-kings-program.webp` documented above,
are embedded in the repository [README](../../../README.md).
Every frame in them was produced by this project: video frames from Program and
stitched-archive output, and, in `two-cameras-one-panorama.webp`, three artifacts
written by the stitching calibration (see that asset's note — `panorama.tif` is the
calibration's reference blend, not a runtime frame). Processing was limited to trimming,
scaling, compositing onto a solid background, adding text labels, and WebP
compression. No frame was retouched, and no detection box, overlay, or UI control
was drawn or fabricated.

| Asset | Dimensions | Size | Kind |
| --- | --- | --- | --- |
| `auto-follow-cam.webp` | 960 × 540 | 2.4 MB | Animated, 98 frames at 12 fps, infinite loop |
| `whole-rink-live.webp` | 1200 × 306 | 0.8 MB | Animated, 84 frames at 12 fps, infinite loop |
| `two-cameras-one-panorama.webp` | 1600 × 926 | 206 KB | Still composite |
| `four-rinks.webp` | 1600 × 962 | 176 KB | Still composite |
| `player-tracking-live.webp` | 1040 × 586 | 2.4 MB | Animated, 90 frames at 12 fps, infinite loop |
| `player-tracking-overlays.webp` | 1600 × 900 | 118 KB | Single frame of that same clip |

Animation is WebP rather than GIF on purpose. The same eight-second follow-cam
clip is 2.4 MB as animated WebP and 25.3 MB as a 256-color GIF
(`palettegen=stats_mode=diff`, `paletteuse=dither=bayer:bayer_scale=5`), because a
full-frame pan over ice texture defeats GIF interframe compression. Shortening to
6.2 s and dropping to 720 px, 10 fps, 64 colors and no dithering still only reached
5.8 MB. Other dither settings land higher; none get close to the WebP. GitHub
serves committed `.webp` as `image/webp`, and a browser without animated-WebP
support falls back to the first frame rather than failing.

Watermarking differs per asset, because the "SportsAI HockeyMON" mark landed in
`2091b996` on 2026-09-27 and most of these sources predate it. `auto-follow-cam.webp`
(render dated 2026-09-09) has no mark. In `four-rinks.webp` only the `blackhawks-p1`
tile does; its render is dated 2026-09-28, while `vegas-kings-1` (09-09),
`sharks-14-p1` (09-17) and `tv-14-1-p1` (09-22) predate the commit.
`two-cameras-one-panorama.webp` cannot carry it: per
[the watermark notes](../../watermark.md) the mark is drawn in `playcropper` Program
output, the stitched GL preview, and the archive encoder input, and calibration
artifacts are on none of those paths. `whole-rink-live.webp`, captured
2026-09-30, went through a watermarking build; there the mark falls on the dark
boards and is not visible at 1200 px. The two tracking images were rendered a
month later and carry it visibly over the ice in the lower right. Current builds
always burn it in and it cannot be disabled.

### `auto-follow-cam.webp`

Source: `vegas-kings-1-tracking_output-with-audio-1.mp4`, the finished
7680 × 4320 HEVC Program render this pipeline produced for `vegas-kings-1` on
2026-09-09. The excerpt starts 2458.6 s into that 1:03:53 render and runs 8.2 s.
The visible scoreboard goes from 1:38 to 1:30 in the second period, over a rush
that carries the virtual camera from one end zone, through center ice, to the
attacking end. The clip is continuous and unedited; the camera motion is the
pipeline's, not a post-production pan.

```sh
ffmpeg -ss 2458.6 -i vegas-kings-1-tracking_output-with-audio-1.mp4 -t 8.2 \
  -vf "fps=12,scale=960:-1:flags=lanczos" -c:v libx264 -crf 10 -an hero_src.mp4
ffmpeg -i hero_src.mp4 -c:v libwebp_anim -q:v 62 -compression_level 6 -loop 0 \
  auto-follow-cam.webp
```

### `whole-rink-live.webp`

A live stitched panorama, captured fresh on 2026-09-30 rather than reused from
an existing render. `hstream-cli` ran against an isolated sandbox copy of
`vegas-kings-1` (configuration and calibration artifacts copied, camera
recordings symlinked, `HM_GAME_DIR` pointed at the copy), with detection,
tracking, play tracking, cropping, and audio disabled so only the stitcher and
the stitched-archive sink were active.

```sh
HM_GAME_DIR=<sandbox parent> ./run.sh --game-id=vegas-kings-1 \
  --enable-sinks=ENCODE_STITCHED_FILE \
  --options=stitching.control_point_resolution=native \
  --options=pipeline.sink5.output-file=<abs path>/stitched.mkv \
  --options=pipeline.sink5.codec=2 \
  --options=pipeline.primary-gie.enable=0,pipeline.ds-playtracker.enable=0,\
pipeline.hmplaycropper.enable=0,pipeline.tracker.enable=0,pipeline.hmaudio.enable=0 \
  --start-time=00:40:55 -t=10
```

`control_point_resolution=native` is required: `configs/baseline.yaml` defaults
to `2k`, and this game's saved artifacts were built at native resolution, so the
default aborts the run with a superseded calibration generation.

That run recalibrated stitching in process and produced a 13485 × 3442 canvas,
which the archive encoder scaled to 8192 × 2090 for HEVC. The animation is 7 s
starting 1.5 s into the 10 s clip, at `fps=12,scale=1200:-2`, encoded with
`libwebp_anim -q:v 62`. This is the **uncropped** stitched canvas, so the dark
wedges in the upper corners are real canvas edges, not processing artifacts;
they are what the per-game crop setting exists to remove.

### `two-cameras-one-panorama.webp`

Composited from three artifacts written by this game's stitching calibration on
2026-09-12: `left.png` and `right.png` (each 7680 × 4320, the two source camera
frames the calibration feeds into its Hugin project — still barrel-distorted, not
yet reprojected) above `panorama.tif` (13891 × 3388). The same center-ice logo and
painted "GHOST" wordmark appear in both camera views, which is the overlap the
calibration solves.

`panorama.tif` is the **calibration reference blend, not hm-cupano GPU output**.
The one in this asset was written by enblend. A calibration now renders the still in
process (`stitching/PanoramaRender`) and runs enblend only where that renderer does
not apply or `stitching.canvas_renderer: hugin` asks for it. Per `AGENTS.md`, the still is
deliberately retained as the manual visual sanity check for a calibration, and its
blend quality is kept high precisely so it does not show seams the real hm-cupano path
would not. It is representative of the live result but is not a frame the runtime
produced, which is why the label in the image reads "CALIBRATION REFERENCE BLEND". For
a still from the live GPU stitcher, use a frame of `whole-rink-live.webp` instead.

Camera views were scaled to 788 × 444 and the panorama to 1600 × 390 onto a solid
`#0B1220` canvas at WebP quality 88. The three images are unmodified apart from
that scaling.

```sh
ffmpeg -f lavfi -i color=c=0x0B1220:s=1600x926 \
  -i left.png -i right.png -i panorama.tif \
  -filter_complex "[1:v]scale=788:444[l];[2:v]scale=788:444[r];[3:v]scale=1600:390[p];\
[0:v][l]overlay=0:46[a];[a][r]overlay=812:46[b];[b][p]overlay=0:536[c];\
[c]drawbox=x=0:y=490:w=1600:h=4:color=0x1E90FF@1.0:t=fill[d];\
[d]drawtext=fontfile=<DejaVuSans-Bold.ttf>:text='CAMERA 1 SOURCE FRAME   7680 × 4320':x=12:y=12:fontsize=25:fontcolor=white,\
drawtext=fontfile=<DejaVuSans-Bold.ttf>:text='CAMERA 2 SOURCE FRAME   7680 × 4320':x=824:y=12:fontsize=25:fontcolor=white,\
drawtext=fontfile=<DejaVuSans-Bold.ttf>:text='STITCHED PANORAMA   13891 × 3388   CALIBRATION REFERENCE BLEND':x=12:y=503:fontsize=25:fontcolor=0x7FD3F7[out]" \
  -map "[out]" -frames:v 1 -c:v libwebp -quality 88 two-cameras-one-panorama.webp
```

### `four-rinks.webp`

One frame from each of four Program renders, showing four venues, lighting setups,
and camera placements handled by the same pipeline with per-game calibration. The
four renders were produced on different dates by different builds, so this is not
evidence about a single build — the `blackhawks-p1` render postdates the watermark
commit and the other three predate it:

| Tile | Game | Source render | Render date | Frame time |
| --- | --- | --- | --- | --- |
| Top left | `vegas-kings-1` | 7680 × 4320 tracking output | 2026-09-09 | 1020 s |
| Top right | `sharks-14-p1` | 3840 × 2160 4K Program output | 2026-09-17 | 2100 s |
| Bottom left | `blackhawks-p1` | 3840 × 2160 4K Program output | 2026-09-28 | 1800 s |
| Bottom right | `tv-14-1-p1` | 3840 × 2160 4K Program output | 2026-09-22 | 3600 s |

Render dates are file modification times; the exact source checkout for each render
was not recorded at the time. Frames were chosen by inspecting contact sheets sampled
across each render and picking live play; several evenly spaced timestamps landed on
stoppages and bench huddles and were rejected. Each frame was scaled to 794 × 446 and
placed in a 2 × 2 grid on a solid `#0B1220` canvas at WebP quality 88, with the game
id drawn above each tile in DejaVu Sans Bold at `#7FD3F7`, using the same
`color` + `overlay` + `drawtext` construction as the two-camera composite above.

### The two tracking images

`player-tracking-live.webp` and `player-tracking-overlays.webp` come from one
`blackhawks-p3` run on 2026-10-27, on the RTX 5090, from this change's branch
(base `59da4b86`, with the `RinkMiniMap` footer fix in the same commit — without
it the map's footer read `TEAMS UNKNOWN` over dots it had already filled navy
and orange). The still is frame 54.17 s of the same run, so it is one picture
out of the same clip rather than a separate render.

Only the boxes, the `HOME`/`AWAY`/`IGNORED` labels, the map panel and the
scoreboard are drawn. The player names and numbers legible on the sweaters are
printed on the sweaters. Jersey recognition draws the number it read inside
that track's map dot and above its box; it reads a minority of tracks, so most
dots here are plain circles. The still happens to contain no jersey read at
all. The clip's first frame has one: a `7` over a box near the centre, and the
same `7` in that track's navy dot, drawn at twice the radius of a plain one.

The run used a sandbox copy of the game, so the real game directory was not
touched: configuration, `rink-map.yaml` and every calibration artifact copied
with `cp -p`, camera recordings symlinked. Both details matter. The artifact
loader refuses a symlinked `hm_project.pto`, and plain `cp` rewrites the mtimes
the artifact dependency check reads, so either mistake makes the run recalibrate
and the saved rink map is then rejected as belonging to an older calibration.

```sh
HM_GAME_DIR=<sandbox parent> HM_OUTPUT_WORK_DIR=<scratch> \
hstream-cli -g blackhawks-p3 \
  --enable-sources=URI-MULTIPLE --enable-sinks=ENCODE_FILE \
  --start-time=00:42:20 -t 150 \
  --options=pipeline.hmaudio.enable=0 \
  --options=pipeline.hmplaycropper.plot-player-tracking=1 \
  --options=pipeline.player-analytics.jersey.enable=1,pipeline.player-analytics.draw-jerseys=1 \
  --options=pipeline.player-analytics.team.enable=1,pipeline.player-analytics.draw-teams=1 \
  --options=output.rink-map.enable=true,output.rink-map.size=compact,output.rink-map.position=upper-right
```

Three things that command does not say, and a reader reproducing it on another
game will need. `game.home_is_dark` is what turns the clusterer's two groups
into HOME and AWAY; the baseline ships it null, and this run got `true` from
the game's own `config.yaml`, so without that key — or an added
`--options=game.home_is_dark=true` — the badges read DARK and LIGHT and the
dots use the dark/light palette instead of navy and orange. The tracker's
appearance re-identification likewise comes from the game config
(`pipeline.tracker.reid-enable: true`), not from the command. And
`output.rink-map.enable` is parsed by yaml-cpp's `bool`, which takes `true`
but rejects `1` with a startup error, unlike the 1/0 booleans on the other
lines; `size=compact` and `position=upper-right` are already the baseline
values and are there only to show where they live.

That stitched a 20415 × 5256 canvas and wrote a 7680 × 4320 HEVC Program file at
0.98x real time. Audio is off to save the work; the game has it, and it changes
no overlay. Most of the 150 s is warm-up: team affiliation fits a two-means
split per stream, and the first fit comes `warmup_samples` crops in — but it
names the sides only if that fit is balanced and its lightness gap clears
`min_lightness_gap`, and each fit that is not pushes the naming out by another
`refit_interval`. Here that took about half a minute of play. The camera
policy needs a while to settle too. The run reported 9008 frames,
`jersey-results=4697` and `team-committed=88`.

The excerpt is 7.5 s starting 50.5 s in, over a line change along the near
boards; the virtual camera pans right across it and widens by nearly a third.
An earlier attempt at 00:55:45
was discarded: that window reported `team-unranked=3075, team-committed=0`, so
the split never became publishable — the counter covers both an insufficient
`min_lightness_gap` and an unbalanced `min_cluster_share`, and the two were not
distinguished. Every badge was correctly withheld and the map footer correctly
read `TEAMS UNKNOWN`. Nothing was wrong with it; it just does not show the
feature.

```sh
ffmpeg -ss 50.5 -i tracking_output-with-audio.mkv -t 7.5 \
  -vf "fps=12,scale=1040:-2:flags=lanczos" -c:v libx264 -crf 10 -an track_src.mp4
ffmpeg -i track_src.mp4 -c:v libwebp_anim -q:v 52 -compression_level 6 -loop 0 \
  player-tracking-live.webp

ffmpeg -ss 54.17 -i tracking_output-with-audio.mkv -frames:v 1 \
  -vf "scale=1600:-1:flags=lanczos" -c:v libwebp -quality 88 \
  player-tracking-overlays.webp
```

Scaling and WebP compression are the only processing. Every box, jersey number,
HOME/AWAY badge, `IGNORED` label and map dot was composited on the GPU into the
encoded frames by `playcropper` and `hmrinkmap`; none of it was drawn in post.

### Not captured

The play-tracking camera geometry — the moving crop and cluster boxes HockeyMON
draws — is still **not** in any published asset, because `plot-play-tracking`
and `ds-playtracker.draw` render into a local display copy rather than the
encoded output. The notes below record what was tried on 2026-09-30, before
the encoded route above worked on this host. Of those three, the first and the
third are the ones that would also have given that geometry; the second is the
player-box route that works now, and it cannot draw a camera box.

A detection-and-tracking overlay (player boxes, play-tracking camera box, rink
mask) was **not** part of this set then. Three routes were tried on 2026-09-30 and
none produced a publishable, correctly aligned image:

- **GPU preview overlays** (`HSTREAM_UI_E2E_PREVIEW_OVERLAYS=players,play,rink`
  with `scripts/test_hstream_ui_e2e.sh --x11-preview`) need a real X server. This
  host runs Xwayland, where the embedded GPU preview never delivered a first
  frame; the run sat at 0.00 FPS through four recovery attempts. This is
  consistent with [the stitching-experiment notes](../../stitching-experiments.md),
  which record that desktop captures "may be black under Xwayland even when the
  OpenGL framebuffer contains" the frame, and that "Xwayland can reject framebuffer
  capture".
- **Burning boxes into encoded output**
  (`pipeline.hmplaycropper.plot-player-tracking=1`) needs the Program branch,
  which never produced frames in this headless configuration and hung in EOS
  finalization, leaving a zero-byte file. The stitched-archive branch ran fine in
  the same environment, so this is specific to the Program path here. **This is
  the route that now works**: on 2026-10-27 the same flag on the same host wrote
  a complete 7680 × 4320 Program file at 0.98x real time. What changed in between
  was not investigated. It is how the two tracking images above were made.
- **Drawing recorded telemetry onto an existing render** was rejected as
  incorrect. `hstream_telemetry-2.db` holds a complete 229,781-sample run with
  per-frame detections, tracks, and Program camera rectangles in
  `original_stitched_pixels` on a 13891 × 3388 canvas, but that run is from
  2026-09-12 while the 8K render is from 2026-09-09, with a recalibration in
  between. Overlaying the two puts the boxes visibly off the players.

Confirmed while testing: `pipeline.hmplaycropper.plot-play-tracking` and
`pipeline.ds-playtracker.draw` affect the display/render copy only and do **not**
appear in the encoded stitched archive. `plot-player-tracking` is the exception
— `playcropper` composites those boxes straight into its owned Program output —
which is why player boxes can be published from a headless run and the camera
geometry still cannot.
