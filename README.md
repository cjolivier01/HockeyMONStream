# HockeyMONStream — self-hosted multi-camera sports video

[![Latest release](https://img.shields.io/github/v/release/cjolivier01/HockeyMONStream?label=download)](https://github.com/cjolivier01/HockeyMONStream/releases/latest)
[![File-level licensing](https://img.shields.io/badge/licensing-mixed-blue.svg)](LICENSING.md)
[![C++](https://img.shields.io/badge/C%2B%2B-17-00599C.svg)](src)
[![NVIDIA DeepStream](https://img.shields.io/badge/NVIDIA-DeepStream-76B900.svg)](https://developer.nvidia.com/deepstream-sdk)

**HockeyMONStream is a free-to-download, source-available, self-hosted system
for stitching two camera videos into a panorama and automatically tracking the
play.** It turns fixed
wide-angle footage into a moving program view for recording or streaming youth
sports. The project began with ice hockey, but its video pipeline can be adapted
for other rink, court, and field sports.

[Product overview](https://cjolivier01.github.io/HockeyMONStream/) ·
[Download the latest release](https://github.com/cjolivier01/HockeyMONStream/releases/latest) ·
[Installation guide](https://cjolivier01.github.io/HockeyMONStream/install.html) ·
[Browse the source](src)

![Looping clip of a hockey rink in which the view pans smoothly from one goal, across center ice, to the far goal, keeping the play in frame throughout](docs/assets/screenshots/auto-follow-cam.webp)

*One continuous 8-second excerpt of program output, no cuts. The camera move is the
pipeline's; nobody is operating it.*

## What it does

1. Reads synchronized recordings from two cameras, including GoPro and
   Insta360 chapter layouts.
2. Calibrates overlap and stitches the views into one wide panorama on the GPU.
3. Detects and tracks the action, then pans and zooms a virtual camera to follow
   the play.
4. Adds optional scoreboard/graphics and writes an archive or routes video to
   live RTMP/RTSP outputs.

![Two fisheye camera views of the same rink, each covering one half and overlapping at center ice, above the single wide panorama they combine into, which shows both goals at once](docs/assets/screenshots/two-cameras-one-panorama.webp)

*Both cameras see center ice and the painted "GHOST" wordmark; that shared region is
what calibration solves for. The panorama here is the reference blend written during
calibration, which is how alignment gets checked — live frames take the hm-cupano GPU
path instead. This one is enblend's; a calibration now renders that still itself.*

The implementation is a DeepStream-style C++17 application (`hstream-cli`)
with custom GStreamer, CUDA, and ONNX plugins for multi-camera synchronization,
video stitching, rink masking, object detection, play tracking, live routing,
and archive output. It is the performance-oriented counterpart to the Python
[HockeyMON](https://github.com/cjolivier01/HockeyMON) project. Production
calibration uses native C++/ONNX and does not invoke Python.

A ROCm build of `hstream-cli` and `hstream-ui` calibrates a fresh stereo game and plays Program on AMD,
including stitching, detection, tracking, crop, native preview, audio and HEVC or H.264 archives.
Live inputs, RTMP/RTSP outputs, exported jobs, player analytics, Camera Experiments, Highlights and browser workflows are among what is not on AMD yet; see [AMD status and tests](docs/amd-gpu.md)
for supported commands, private runtime requirements and current limits.

### Who it is for

- Youth and amateur sports teams that want control of their footage and compute.
- Developers building an automatic sports camera or multi-camera video pipeline.
- Researchers experimenting with sports video stitching, detection, tracking,
  virtual pan/tilt/zoom, or GPU video processing.

HockeyMONStream is an independent, source-available option for people evaluating
automated sports-camera products such as Pixellot, Hudl, or Veo. It is not a
drop-in clone and is not affiliated with those companies; their names and
trademarks belong to their respective owners. Unlike a hosted subscription,
HockeyMONStream provides an inspectable pipeline and runs on your NVIDIA GPU
hardware without a HockeyMONStream subscription fee. The repository has mixed
file-level licensing; see [Licensing](#licensing) before modifying or
redistributing it.

## See it in action

These are real pipeline output on real youth games, not mockups. Two of them
composite several real frames into one image; the source render, frame time and
exact processing for each is recorded in
[the screenshot provenance notes](docs/assets/screenshots/README.md).

What the detector, the tracker and the player analytics see, burned into the
Program recording itself:

![Looping clip of automatically framed hockey. A coloured box follows every tracked skater, about half of them carrying a HOME or AWAY badge, and one greyed box is labelled IGNORED. An overhead rink map in the top-right corner holds one dot per skater, navy for Home, orange for Away, grey for the excluded track and a hollow ring for a skater with no side yet](docs/assets/screenshots/player-tracking-live.webp)

*7.5 continuous seconds. Every box, badge, dot and label here was composited
on the GPU into the encoded frames by `hstream-cli`; none of it was drawn
afterwards. The names and numbers you can read on the sweaters are the
sweaters.*

Scaled up, one frame of the same run:

![A single Program frame at 1600 pixels wide: a coloured box around each skater and official on the ice, HOME badges over the red team and AWAY over the gold, one box greyed and labelled IGNORED, and an overhead rink map reading 16 of 16 located, holding navy, orange, grey and hollow dots](docs/assets/screenshots/player-tracking-overlays.webp)

The boxes come from YOLOv8 detection and the NvDCF tracker, which this game
runs with appearance re-identification — `pipeline.tracker.reid-enable`, off
unless a game config turns it on. HOME and AWAY are not classified; nothing
transfers the idea of "home" between games. The two sides are split per stream
from re-identification embeddings, and called HOME and AWAY only once
`game.home_is_dark` says which sweater home wore, which this game's config does. Without it the badges
read DARK and LIGHT, and a skater the split has not called yet is left hollow
on the map rather than guessed into a side. `IGNORED` marks a track the camera
policy excludes — here `rink.tracking.cam_ignore_largest`, which drops the
nearest skater so somebody passing close under the camera cannot drag the shot
with them. Jersey recognition puts the number it read inside that skater's map
dot, and over the box when it has one; it fires on a minority of tracks, which
is why most dots in these two images are plain.

The overlays are off by default; the
[rink map notes](docs/rink-map.md) and
[player analytics notes](docs/player-analytics-runtime.md) cover the options
that turn them on, and the
[provenance notes](docs/assets/screenshots/README.md#the-two-tracking-images)
give the exact command that produced these two.

The stitched panorama the tracker runs on, covering both goals and both benches
in a single canvas:

![Looping clip of a wide stitched panorama showing an entire ice sheet at once, with both goals and both team benches in frame and play moving near center ice](docs/assets/screenshots/whole-rink-live.webp)

`hstream-ui` drives the pipeline, with live previews of the program, stitched and
per-camera views next to runtime tracking controls:

![HStream UI playing Vegas Kings footage with the program preview and live tracking controls](docs/assets/screenshots/vegas-kings-program.webp)

Four venues, four camera placements, one pipeline with per-game calibration:

![Four program-output frames in a two-by-two grid labelled vegas-kings-1, sharks-14-p1, blackhawks-p1 and tv-14-1-p1, each a different rink framed automatically by the same pipeline](docs/assets/screenshots/four-rinks.webp)

The two tracking images were rendered on 2026-10-27 and carry the "SportsAI
HockeyMON" watermark in the lower right. Most of the rest come from renders
made before that mark landed on 2026-09-27, so they show frames without it; the
[provenance notes](docs/assets/screenshots/README.md) say which. Current builds
always burn it in and it cannot be turned off; see
[the watermark notes](docs/watermark.md).

## Download

The [latest GitHub release](https://github.com/cjolivier01/HockeyMONStream/releases/latest)
contains installers/packages for these targets:

| Platform | Release asset | Notes |
| --- | --- | --- |
| Windows 11 | `*_windows-wsl-setup.exe` | Installs the app in a dedicated WSL 2 environment; requires an NVIDIA GPU and DeepStream package. |
| Ubuntu 24.04 / 26.04 x86_64 | `*_amd64.deb` | Use with the matching NVIDIA DeepStream installation. |
| NVIDIA Jetson (Ubuntu 24.04 arm64) | `*_jetson-ubuntu24.04_arm64.deb` | Built for Jetson Linux 39 Jetson systems. |

A release occasionally omits a platform whose build hardware was unavailable;
its notes say which, and the most recent release listing that asset is the one
to use. Take every file for an install from that same release, including
`install-hstream-deb.sh`, because `SHA256SUMS` only covers its own release.

Release assets include `SHA256SUMS`. The Windows installer is currently signed
with a private/self-signed publisher certificate, so Windows reports an unknown
publisher unless that certificate is trusted. See the
[installation guide](https://cjolivier01.github.io/HockeyMONStream/install.html)
and [Windows WSL details](docs/windows-wsl-installer.md) before installing.

## Licensing

Original HockeyMONStream code and documentation use GPLv3 or later by
default. Imported DeepStream-Yolo material retains its MIT notice.
Separately licensed components, NVIDIA-derived files, SDKs and model assets
have their own terms. See the [GPL text](LICENSE.md) and the
[licensing summary, including the grant for earlier revisions](LICENSING.md).

The repository and public product are named HockeyMONStream. Existing runtime
and packaging identifiers retain their legacy HStream names for compatibility:
the `hstream`, `hstream-cli`, `hstream-ui`, and `hstream-assets` executables;
the `hstream` Debian package; HStream UI and installer labels;
`~/.hstream/hstream.yaml` and `HM_*` configuration interfaces; and the
`/opt/hstream` install root.

This repo also includes DeepStream-Yolo-derived model conversion/config docs under `docs/` and DeepStream config snippets under `configs/deepstream/`.

## Build from source

1. Install system deps:
   - DeepStream installed under `/opt/nvidia/deepstream/deepstream` (see `MODULE.bazel`).
   - CUDA/TensorRT/OpenCV headers available.
   - Some DeepStream components have extra runtime deps (e.g. tracker needs `libmosquitto1`).
   - Bazelisk (`scripts/install_bazelisk.sh` or let `./bld` prompt).

2. Build:
   - `./perf` (release) or `./bld` (debug)
   - `make arm64` for native non-Jetson ARM64/SBSA hosts (for example GB300)
   - `make jetson` for Jetson targets/cross-builds
   - `make jetson-qt` to include Qt applications on Jetson (native or cross-built; see [Qt prerequisites](docs/jetson-cross-build.md#optional-qt-applications-native-and-cross-builds))
   - Bazelisk starts Bazel through `tools/bazel`, which gives it one `PATH`: the Python user scripts directory
     (`~/.local/bin`), `/usr/bin` and `/bin`. The build, its tests and what `bazelisk run` starts do not see what
     else your shell's `PATH` holds, such as a conda or virtual-environment `python3` or a program in
     `/usr/local/bin`; `BAZELISK_SKIP_WRAPPER=1 bazelisk ...` skips the wrapper. A test that needs a Python module
     takes it from the system's `python3`: OpenCV for `scoreboard_layout_dialog_test`, `onnx` and `onnxruntime` for
     three of the four cases of `quantize_detector_onnx_test`, which are skipped without them, and PyAV for the
     manual `read_scoreboard_test`. Ubuntu packages them as `python3-opencv`, `python3-onnx` and `python3-av`, and
     `onnxruntime` as `python3-onnxruntime` from 26.04 on; 24.04 has no package of it.

3. Prepare a game directory:
   - Default: `$HOME/Videos/<game_id>`
   - Override: set `HM_GAME_DIR=/path/to/games_root` and it will use `${HM_GAME_DIR}/<game_id>`
   - Expected camera layout matches HockeyMON video discovery:
     - `${game_dir}/cam1/*.mp4`
     - `${game_dir}/cam2/*.mp4`
     - (GoPro and Insta360 chapter naming patterns supported)

4. Run end-to-end:
   - `./run.sh --game-id=<game_id> -t=5`
   - `scripts/test_hstream_ui_e2e.sh <game_id>` to drive the UI controls, exercise the scoreboard selector, archive output, and visually compare it with `panorama.tif`

`run.sh` performs a one-pass stage `0` run by default. If stitching artifacts
are absent, native calibration completes in-process before the stitcher output
pool is allocated. Pass `--two-stage` to run the older stage `-1` FAKE-sink
configuration followed by stage `0`.

The UI acceptance test runs against an isolated symlink sandbox, leaving the
source game untouched. It retains the complete pipeline log, UI screenshots,
an encoded sample frame, a panorama preview, and feature-match diagnostics
under `test-artifacts/`. See `docs/hstream-ui-e2e-testing.md`.

Launch the desktop UI with `make run-hstream-ui`, or run the built
`bazel-bin/src/apps/hstream-ui/hstream-ui` directly. On Linux, an uninstalled
build registers its HStream launcher and hockey icon under the user data
directory (`~/.local/share`, or `XDG_DATA_HOME`) before showing its window, so
the desktop taskbar can identify command-line launches. Existing custom or
package-installed desktop entries take precedence.

Builds require CUDA 12.8 or newer and include native CUDA code for RTX 3060 Ti,
RTX 4090 and RTX 5090, plus PTX for driver compilation on other supported GPUs.
Jetson builds include native code for Orin beside Orin PTX. See
[CUDA targets and the JIT cache](docs/cuda-targets.md)
for driver requirements, architecture overrides and cache behavior.

### Prepare a DeepStream Debian package

To prepare DeepStream without building HStream or running Docker:

```bash
make deepstream-deb-ubuntu24
make deepstream-deb-ubuntu26
```

These targets find the newest supported DeepStream 9.1 amd64 download in
`~/Downloads`, `~`, or `../DeepStream/artifacts`. Set `DEEPSTREAM_DEB=/path/to/file.deb`
to select one explicitly, or `HSTREAM_DEEPSTREAM_CACHE=/path/to/downloads` to
add a search directory. The NVIDIA download must already exist locally.

A DeepStream package may name the Ubuntu release it was built for, in its
`X-Built-For-Distribution` control field and in its filename
(`deepstream-9.2_9.2.0-1_ubuntu26.04_amd64.deb`, as produced by the DeepStream
repository's `build/package.sh`). Such a package is preferred for a target on
that release and refused for a target on another, including when it is named
explicitly — it is linked against that release's own libraries. Packages that
name no release, which is everything NVIDIA publishes, are selected exactly as
before. The release is deliberately absent from the version, so
`dpkg --compare-versions` never ranks one Ubuntu release against another, and
a 24.04 and a 26.04 build of the same DeepStream compare equal.

Outputs are named `deepstream-9.1_<version>_amd64.ubuntu24.04.deb` and
`deepstream-9.1_<version>_amd64.ubuntu26.04.deb`, under `dist/ubuntu24.04/` and
`dist/ubuntu26.04/` respectively. Override the directory with `DEB_OUTPUT_DIR`.
Each target prints the resulting path and an `apt-get install` command; run
that command on the matching Ubuntu release with NVIDIA's CUDA repository
configured for its dependencies.

The 24.04 package is an unchanged copy. The 26.04 package uses the same
dependency adjustments as `make deb-ubuntu26`: remove Ubuntu 24.04-specific
version pins and replace CUDA 13 minor-toolkit pins with their ABI-compatible
virtual packages. This changes metadata only; it does not rebuild NVIDIA's
binaries or Python wheels for Ubuntu 26.04. The original download is preserved.

An input already built for Ubuntu 26.04 keeps its own version pins: there is
no 24.04 tag to drop, and its pins are the ones that belong on that release.
Its CUDA minor-toolkit pins are still rewritten, because which minor toolkits
are available is a property of the host's CUDA repository rather than of
Ubuntu.

After upgrading an installed SDK, run `bazelisk sync --only=deepstream` before
the next native build so Bazel refreshes its cached SDK directory listing.

## Scoreboard readings

Program can read scores, game and penalty clocks, period, shots, and penalized
players as it processes a game. Select the remapped arena image, a generated
scoreboard, both, or readings without an overlay. See [scoreboard layouts,
display settings and calibration](docs/scoreboard-readings.md).

A run saves its readings beside its archives unless **Keep timeline** is
unchecked. The goals, penalties and periods are read from that file
afterwards: Highlights adds clips of the goals, and `hstream-game-events`, in
a source checkout, prints them all. See [the scoreboard
timeline](docs/scoreboard-readings.md#keep-the-readings-the-scoreboard-timeline).

## Look-ahead camera

The Program camera follows the play as it comes. For a recorded game it can
do better on a second pass: with **Plan the camera over this recording**
(Program → Detection, with historical detections and tracks selected), the run
plans its camera over the whole recording first. The planned camera holds
still where one frame fits the play, leaves early for a rush and keeps the
same average zoom. See [look-ahead camera](docs/look-ahead-camera.md).

## Cut ranges out of a game video

`hstream-shifts cut GAME.mp4 OUT.mp4 RANGES.txt` copies the time ranges a
list names, such as one player's shifts, out of a published archive into one
new MP4. Nothing is decoded: the pictures are the archive's own, no GPU is
used, and twenty ranges of a 19 GB archive take seconds. The Ubuntu and Jetson
packages install it as `hstream-shifts`; a source checkout builds it with
`make hstream-shifts`. See [shift videos](docs/shift-videos.md).

The same tool finds the shifts. `hstream-shifts detect GAME` reads the
sweater numbers out of a finished run's Program archive and, with the numbers
a roster lists, finds when each player was on the ice; for a game without a
roster it prints the numbers it read, as a roster to type. See
[shift detection](docs/shift-detection.md) for how well it does and what it
gets wrong.

It also keeps a game's shift lists. `hstream-shifts import GAME --name
NAME FILE --format table|times|list --clock game` makes a list from a table of
shifts, from one player's times or from a detector's document, `--format rows
--side home --clock archive --archive FILE` makes one from the league's shift
rows, and `hstream-shifts list GAME` prints who has how many shifts and how
long on the ice. A list names a player by a side and a number and has no
member for a person's name.

`hstream-shifts roster GAME --set home=4,8,17,g31 --own home` types the
numbers a side wore. `hstream-shifts correct GAME --video FILE --drop 5` says
that shift 5 of that video is not the player's; `--confirm`, `--give`, `--on`,
`--off` and `--same-as` say the rest, and `--undo` takes a word back.
`hstream-shifts list GAME --review 20` prints the shifts to look at first.
`hstream-shifts sheet GAME` writes a list as a sheet for a spreadsheet
program, and `hstream-shifts correct GAME --sheet FILE --apply` takes the
sheet back with what a person changed in it.

`hstream-shifts video GAME --player home:17` cuts that player's video from a
list: the clips of his shifts, copied out of the run's 4K archive into
`GAME/shifts/` with a chapter a shift. `--team home` cuts a whole side,
`--own` the roster's own side, `--only-uncertain` a review file of the shifts
that want a look, and `--dry-run` prints the plan, its bytes and the free
space without writing. A skater's video of a one-hour game is 6 to 42 minutes
and 1 to 9 GB.

## Side-by-side video comparisons

Create a comparison MP4 from two already synchronized videos using Python 3,
FFmpeg and ffprobe:

```bash
scripts/side_by_side_video.py before.mp4 after.mp4 comparison.mp4
scripts/side_by_side_video.py before.mp4 after.mp4 clip.mp4 --start 00:10:00 --duration 30
```

Start and duration accept seconds or `HH:MM:SS[.fraction]`. Without them, the
output covers both videos from the beginning until the shorter video ends.
Without a duration, an FFmpeg before version 7.1 does not stop there while the
audio is padded (4.4, 5.1, 6.0, 6.1 and 7.0 were tried), so with one the script
ends the padding itself, five seconds past the shorter video's probed end. A
recording whose probed length is more than that short of its pictures, such as
transport streams joined end to end, is cut there unless a duration is given,
and with FFmpeg 5.1 and 4.4 the audio runs those five seconds past the video.
With FFmpeg 7.1 or later and no duration, a start past the end of the selected
audio does not return at all.
Equal-sized panes preserve aspect ratios with black padding and no upscaling.
The canvas is at most 7680×4320: two 4K 16:9 inputs produce 7680×2160. Use
`--max-size 3840x2160` for a smaller limit.

The inputs are aligned by playback time, retaining their audio/video offsets.
An initial gap before a video starts holds its first picture. Matching constant frame rates retain
frame pairing; different/variable rates are sampled onto the left video's
frame clock, duplicating or dropping frames to preserve playback speed.
`--fps 30000/1001` overrides that rate. This does not discover recording offsets
or correct clock drift. Audio comes from the left input (`--audio right` or
`--audio none` changes this); missing audio is silent, and short audio is padded.
By default, the script tries NVIDIA HEVC encoding at a fast preset (`p2`) with
quality target 18, checking driver and output-size support first. Without a
usable NVIDIA encoder, it uses CPU H.264 at `veryfast`, CRF 18. These settings
favor speed and high visual quality over small files; they are not lossless.
Decoding and layout use CPU FFmpeg filters. `--encoder cpu` forces H.264 for
broader player compatibility; `--encoder nvenc` requires NVIDIA hardware.
`--quality 16` keeps more detail at the cost of larger files (CPU CRF and NVENC
CQ are different quality scales). Audio uses AAC.
`--preset`, `--dry-run` and `--overwrite` are also available; existing output
files are protected by default.

## InStat team-only PDF reports

`scripts/hstream_instat_generate_team_only_reports.py` scans a directory of
InStat hockey match/player PDFs, lists the teams it finds, and creates filtered
reports for the selected team without changing the source PDFs:

```bash
scripts/hstream_instat_generate_team_only_reports.py /path/to/reports
```

Use `--team "Team Name"` for non-interactive runs. The Debian package installs
the script under `/opt/hstream/scripts` and exposes it as
`hstream-instat-generate-team-only-reports`. The offline utility requires
Python 3, Pillow, and Poppler; the package declares those dependencies. With
`--recursive`, generated files mirror the source subdirectory layout under the
output directory so same-named reports cannot overwrite one another.

## Models / Pretrained Assets

The default `configs/config_infer_yolox_hockey.yaml` declares the YOLOX-s COCO assets it needs under
`pretrained/deepstream/yolox/`.

- `run.sh` scans the configured YAML files and downloads missing `pretrained-assets` before starting the pipeline.
- Model artifacts are not committed. The default config downloads the YOLOX-s ONNX model and COCO labels on demand.
- `pretrained/` is often a symlink to a large mounted volume; the setup helper can `sudo`-create/chown the needed subdirectory when required.

## Configuration

Runtime behavior is controlled by YAML configs in `configs/` and CLI overrides:
- Canonical defaults: `configs/baseline.yaml`
- Primary configs: `configs/ds_hockey_configure_stitching.yaml`, `configs/ds_hockey_app_config.yaml`
- Inference config: `configs/config_infer_yolox_hockey.yaml`
- Play tracking structure: `configs/play_tracker_config.yaml`

Configuration layers are applied in this order: the bundled `configs/baseline.yaml`, the
per-user `~/.hstream/hstream.yaml` overlay, the game's private `_hockeymon/config.yaml`,
then command-line overrides. On first use HockeyMONStream creates the user overlay with:

```yaml
paths:
  output-root: /home/you/hstream_output
```

Add `paths.game-root` there to replace the default `$HOME/Videos` game root.
`paths.output-root` replaces the old working-directory-dependent
`output_workdirs` behavior. `HM_GAME_DIR` and `HM_OUTPUT_WORK_DIR` remain
explicit environment overrides for automation.

Successful UI archive runs are losslessly remuxed (not re-encoded) into the
game directory as `<game-id>-tracking_output-with-audio-<generation>.mp4`. The final MP4 is
published only after ffmpeg completes its fast-start compatibility pass.

In Program mode, **Encode 4K Program** also enables Archive File and records an
additional HEVC copy with audio for YouTube upload. It scales on the GPU (on the
Jetson, on its VIC converter) to fit within 3840×2160, preserves aspect ratio,
and leaves smaller frames at their original size. The copy is finalized as
`<game-id>-program_4k_output-with-audio-<generation>.mp4`, alongside the main
Program MP4 with the same generation. DriveGPT telemetry continues to refer to
the main Program video; the upload copy has no telemetry sidecars. This adds a
second hardware encoder session. The equivalent CLI sink selection is
`--enable-sinks=ENCODE_FILE,ENCODE_PROGRAM_4K_FILE`.

The bundled baseline is an exact copy of HockeyMON's `hmlib/config/baseline.yaml`
at the revision pinned in `scripts/hmlib-runtime-revision` (currently
`cdaf03b13d23f5188e73dd938c3adf341070c972`). It is the default for source,
Bazel/runfiles, and `/opt/hstream` package runs. Native play-tracker settings
are materialized from the fully merged configuration, so lower-level plugin
files do not maintain a second set of baseline defaults.

Every baseline field with a native HockeyMONStream consumer is translated from that
same merged configuration. This includes stitching enable/blend/precision and
rotation, play-crop and plotting controls, tracker tuning, scoreboard geometry,
and archive bitrate/path/dimensions. Structural app YAML describes pipeline
topology and may provide an intentional native value; an explicit canonical
user, game, or CLI value overrides lower layers. At the same explicit layer, a
direct native property wins. Baseline fields for features that exist only in
HockeyMON/Aspen remain present in the merged YAML but have no invented HockeyMONStream
mapping until a native consumer exists.

`HM_CONFIG_ROOT=/path/to/config` is an explicit diagnostic/development
override. If it is set but does not contain a valid `baseline.yaml`, startup
fails instead of silently selecting another copy.

## Repo Layout

- `src/apps/hstream-ui`: main desktop UI entry point
- `src/apps/hstream-cli`: main CLI entry point and DeepStream pipeline
- `src/gst-plugins`: custom plugins (videoprep/stitcher/playtracker/fieldmask/etc)
- `src/libs/*`: C++ libraries (stitching, overlays, scoreboard, camera utilities, etc)
- `configs/`: YAML configs
- `scripts/`: helper scripts (e.g. pretrained asset setup)

## Pointers

- Jetson cross-build docs: `docs/jetson-cross-build.md`
- Dual IMX477 recorder app: `src/apps/dual-record/README.md`

## Acknowledgements

This repo contains code and build patterns derived from DeepStream-Yolo.
See the [upstream MIT notice](third_party/DeepStream-Yolo-LICENSE.txt).

Game configuration, calibration, experiments and runtime state live in
`<game>/_hockeymon/`, alongside a versioned `manifest.json` inventory. Recordings
and published media remain at the game root. Old flat calibration/configuration
is ignored; configure each game afresh. See [game storage](docs/game-storage.md).
