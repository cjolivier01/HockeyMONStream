# One pipeline for NVIDIA and AMD

<a id="status-on-december-11-2026"></a>

## Current status

Updated December 25, 2026.

Desktop Play published telemetry with all video archives off on the Radeon
780M and RX 9060 XT. On each GPU the database passed SQLite integrity and
foreign-key checks with **Render video** on and off.
[Telemetry-only hardware checks](amd-gpu.md#desktop-telemetry-only-qualification)

The two AMD GPUs are on the development hosts `rocky` (Radeon 780M) and
`ripper` (Radeon RX 9060 XT). AMD hardware results in this document come from
those two hosts.

The shipped ROCm CLI and desktop select the shared graph when recording
telemetry, including runs with every video archive disabled. Other saved-calibration runs use the existing AMD Program pipeline, with the exceptions below.
A launch whose stitched output is rotated after stitching selects the shared
graph too, and so does a Program launch that draws or reads a scoreboard
nobody has chosen corners for.
On the shared graph, two VA camera streams reach the same
`hmstitcher` implementation used on NVIDIA, compiled for HIP. The saved-game fixture follows
alternating detected and skipped frames through rink filtering, tracking,
the Program camera and the cropper. A separate archive branch preserves
the uncropped 10-bit panorama. The opt-in `hstream-cli-streaming` target
runs the shared graph for a saved stereo recording and writes its Program
archives. Switching the remaining installed CLI and desktop runs to this
graph was the next step under two applications. Since December 24 it is not
made: [one application](gpu-backend-one-application-plan.md) is to replace
both AMD runners.
A launch can ask the shipped CLI for the shared graph with
`HSTREAM_AMD_PROGRAM_RUNNER=streaming`, and the desktop's cases and the
lifecycle list have run against it that way on both AMD GPUs.
[What they found, and what the cutover still needs](#the-desktops-cases-on-the-shared-graph)
The shipped ROCm desktop's Play now also starts in a Wayland session, with
GStreamer 1.28 and with a login environment made for an NVIDIA desktop.
On both AMD GPUs, ordinary Play can now start from camera chapters, calibrate
the panorama and ice mask, and continue into Program. Stitched preview can
reopen a saved alignment with the mask omitted. The AMD CLI also
accepts standalone `--clean` and `--clean-from-control-points` without a
video sink or GPU device.
[Calibration results and open work](#stitching-calibration-on-amd).
[Shipped AMD capabilities](amd-gpu.md) · [Element contracts and suites](gpu-backend-element-contracts.md)

On December 24, 2026 the owner chose one application: the NVIDIA application
is to build for AMD as well, and the AMD launcher is retired when it does
what that launcher does. The work on its files has begun
([which of the plan's units are built](gpu-backend-one-application-plan.md#what-is-built))
and since unit 22 the
application's four shared files build for AMD, for two manual programs that
start no pipeline. The manifest of the
pinned DeepStream sources can hold a file of the application to the pinned
commit, and fourteen files of the NVIDIA application are now that commit's
own files, byte for byte, under Apache-2.0. With them `hstream-cli --version`
prints "deepstream-app version 9.2.0" in place of 7.1.0. That line, and the
line numbers four of the sources print in their error messages, are all that
an NVIDIA build runs differently with those fourteen.
Seventeen of its headers are built on that commit's files: each opens with
its file's Apache-2.0 notice and says that it was changed here. One of them,
`deepstream_dsfieldmask.h`, shares almost no run of code with any release
and was first taken to have no file to be built on. Read line by line, its
first version is the sample header `deepstream_dsexample.h` with the names
changed and this project's bins added, and it is built on that file. Nothing
a compiler or a linker makes in an NVIDIA build changes with the headers. 22
of its outputs do: the changed headers themselves, which the build links
into its output tree, and the lists of files it writes for three tests. 37
files carried the proprietary tag after them.
Nineteen of its configuration parsers are built on that commit's files in
the same way. Their notices are longer, so the line numbers that six of them
print in their messages are twelve or twenty-four larger. 34 outputs of an
NVIDIA build change with the parsers: the 16 objects of those six sources,
the 12 archives, shared objects and programs that hold one, `hstream-cli`
among them, and the 6 lists of files of the same three tests.
Thirteen more of its sources are
built on that commit's files in the same way, each on the sample's source of
its name, and `WebRtcSignaling.cpp`, which shares with the sample's sink bin
only lines any C file can have, lost the tag. The line numbers that eleven
of the thirteen print in their messages are twelve more, and no other
instruction of an NVIDIA build changed with them. 8 files carried the tag
after that, and 5 carry it since unit 7, below.
Three more sources of the application, `deepstream_app.cpp`,
`PipelineApp.cpp` and `deepstream_dsfieldmask.cpp`, carried no notice and are
built on the sample files they came from, as that commit has them: each opens
with its file's Apache-2.0 notice and says that it was changed here, and
nothing below the notice changed. The line numbers those three print in their
messages are twenty-four larger, and nothing else that an NVIDIA build runs
changed with them. That makes twenty-four sources that print other line
numbers than they did: four of the fourteen replaced files, six of the
nineteen parsers, eleven of the thirteen sources and these three. A ROCm
build names the three in the pin's file group alone, which reads them and
compiles none.
The three libraries the four shared files call build for both
backends since December 25: `common:utils`, `scoreboard:source_segment_clock`
and `//src/libs/camera`, with one source line changed, an include a header
lacked. Every output an NVIDIA build or a ROCm build made before that is
byte-identical after it, but for that header's own link in the output tree,
and six tests of them run on both
([unit 10 of the plan](gpu-backend-one-application-plan.md#unit-10-three-fenced-libraries)).
This paragraph's account of the plan's units ends with those built by
December 25, 2026:
[the plan's list](gpu-backend-one-application-plan.md#what-is-built) has
an entry for every unit, and a later unit adds no sentence here.
Until the cutover NVIDIA keeps its launcher and AMD keeps its own, connected to
the same video-processing elements. The two launchers share the settings-overlay reader, stitcher blend
rules and saved sink numbers. The provenance audit admits ten MIT sample
files for the AMD port. No AMD build compiles a source of the NVIDIA
application until the plan's units bring them in. The fourteen replaced
files, the seventeen rebuilt headers, the nineteen rebuilt parsers and the
thirteen other rebuilt sources are named in a ROCm build by the pin's file
group, for the manifest's check, which reads them and compiles none, and
since [unit 9](gpu-backend-one-application-plan.md#unit-9-split-deepstream_apps_common)
by the model, the parsers and the shared bins of the application's library
too, with which a ROCm build compiles 17 of the parsers, 10 of the other
sources and 4 of the replaced files.

The two structural configuration files the NVIDIA application parses,
`configs/ds_hockey_app_config.yaml` and
`configs/ds_hockey_configure_stitching.yaml`, are built on that commit's
sample configuration since
[unit 7](gpu-backend-one-application-plan.md#unit-7-the-structural-files) of
December 25, 2026: each opens with that file's Apache-2.0 notice, says that
it was changed here and says where its text began, and no key or value
changed. The first began as a copy of a sample configuration that
DeepStream 7.1.0 installs and no commit of NVIDIA's repository holds, so
the recorded base is the plan's own choice and the owner's to overrule.
Two of its lines are 7.1.0's text and no later release's; they stay,
because 9.2's text would change the resolved configuration. The licence
check of a ROCm build has no exception left, so no ROCm target names a
tagged file, and the sample's Makefile is gone. No object, library or
program an NVIDIA build ships changed with it, and the application resolves
the same configuration.

[The plan](gpu-backend-one-application-plan.md) · [The decision](#open-questions-for-the-owner) · [Settings overlays](shared-ui-backends.md) · [Source permissions](gpu-backend-provenance-audit.md)

| Milestones | Merged and exercised | Still open |
| --- | --- | --- |
| 1, 1b, 2 — runtime and batch layer | GPU inference and GLES shader draws in both runtime startup orders on both AMD devices, build isolation, audited sources, the pinned metadata and batching libraries, HIP surfaces and pools. The ten admitted sample-derived files ship with their MIT notice. | Remaining conformance cases are tracked under the [element contracts](gpu-backend-element-contracts.md#carried-into-the-milestones). |
| 3, 4 — plugins and GPU video edges | HIP videoprep and VA decode handle NV12/P010 inputs. Native blue-first 10-bit stitch output reaches P010 and HEVC Main 10. All three VA import modes preserve Rec.709 or BT.2020-10 for matching camera inputs. Independent outputs release the upstream pool slot. | Cameras with different transfer functions or primaries need a common colour policy. |
| 5 — saved stereo stitch | Mixed dimensions and rates, both decode depths, three VA import modes and retained forward/backward seeks pass in the same graph. The 8K reference reaches the saved 12,348×3,258 panorama. | The opt-in archive uses a fixed graph for saved games. Other application configurations still need routing through the shared elements. |
| 6 — Program elements | The 8K reference runs the real detector, saved mask, tracker, camera and cropper through 4K HEVC/AAC publication. On the same tracks, all 3,596 camera rectangles matched the direct AMD camera using its production settings. The shipped FP32 hockey-roles detector passed full-frame and tiled comparisons on both AMD GPUs across two 32-frame corpora. All nine full-frame and eight tiled goalie boxes agreed with the RTX 5090. Separate tests cover skipped detections, scoreboard inputs and overlay pixels. | Both AMD GPUs missed the low-memory NVIDIA hockey-roles reference in both modes at stock FP32 and explicit FP16. The person-only CrowdHuman FP16 model misses the 99% gate in both modes. Ground-truth goalie accuracy remains unmeasured. Stitched-game cross-backend tracking still needs qualification. |
| 7, 8 — outputs and CLI cutover | The opt-in streaming CLI publishes a saved game's HEVC Program and 4K archives and its H.264 mobile archive, together or alone, with the recorded audio or without it. A run ends at a time limit, at a clip end or with the recording, and `FAKE` runs it without an archive. The shared cropper draws the saved scoreboard or the recorded scoreboard camera into them. Desktop Play and the default CLI record with the shared play tracker. Managed runs publish the database alone or with the selected archives. The stitched archive takes the stitcher's ten-bit panorama, fitted to the encoder, with its own brand mark, while the Program path converts a copy of its own. Each archive's bridge draws the game's reviewed rink map on its own picture. The shared play tracker frames by that map under a switch of its own. The shared cropper draws the tracked players' boxes on the Program picture under the players' drawing switch. A running graph takes the desktop's property commands, its tone sliders, its players' drawing command and its Pipeline tab. At a seek the play tracker's camera is seeded from a recording of the game that fits. The detector takes an interval and passes frames by. `--progress-ui` draws the terminal screen for either AMD runner. The run pauses and resumes at a pair boundary and reports its rates, and a run that writes no archive and records no telemetry seeks. `RENDER` shows Program in a window and plays the recorded track where the run reads one. Launched with the desktop's channel windows it answers the desktop's protocol, and also shows the whole panorama, with its brand mark, on the Stitched channel, and each camera's picture on its source channel. The Players, Play and Rink layers and the mini-map are drawn on Program and on Stitched, each when the desktop asks for it. Both AMD runners answer the diagnostic preview frame capture, and a paced preview keeps a picture that comes late. Both launchers read run-only settings overlays. The graph fixture covers the watermark, the fitted output and the uncropped panorama. | Since December 24 the default runner's cutover to the shared graph is not made: [the one application](gpu-backend-one-application-plan.md#the-order) replaces both AMD runners, and what follows is the gate it takes before it becomes the ROCm CLI. The [cutover gate](#feature-ownership), which is every feature row with an M of 8 or less and not only the ones AMD has. Of those, five are still refused: single-panorama playback, other detector output contracts, other codecs and containers, independent audio, and running with a mandatory stage off. Then [what the desktop's cases found on the shared graph](#the-desktops-cases-on-the-shared-graph), package and installed-run checks, and the performance comparison from an installed package on the 8 GiB card; the build tree's is measured. |
| 9–12 — calibration, analytics, services and retirement | AMD Play calibrates fresh stereo recordings and restarts Program or Stitched playback. Both AMD GPUs passed automatic and separately timed rink-mask generation, saved leveling and Cylindrical projection edits, and a fixed 150° field of view, and then every other saved-view edit the desktop saves. A game saved with a post-stitch rotation plays, a launch at another rotation makes the mask again, and the desktop's Rotation control turns a running Play on the shared graph. The shared graph selects the scoreboard's corners. Stitching Experiments' candidates, its player frame scan and the match editor's check run in a ROCm desktop, and so does the Rink map editor's mask assistance. The redistributable DINOv2-S/14 candidate ran in TensorRT and MIGraphX with hockey retrieval labels. | Of the calibration family: detector BF16 and INT8 with INT8 preparation ([feature table](#feature-ownership)), AMD patterns for the calibration failure analysis ([risks](#risks-and-known-limits)), and, in [Stitching calibration on AMD](#stitching-calibration-on-amd), the distributed task's GPU stages on a ROCm profile and a rotation during Play and the scoreboard's selection on the default runner, which wait for the cutover. Then streaming appearance and team affiliation, browser and distributed GPU workflows, live I/O and retirement of the AMD launcher. |

With **DriveGPT database** checked and video exports off, AMD desktop Play
published a database on the Radeon 780M. The headless RX 9060 XT run also
published just the database. On the RTX 4090 the median of three 60-second
4K exports was 77.216 fps on master and 77.237 fps with this change. Both
peaked at 7,216 MiB above idle. Both low-memory runs produced 4K HEVC Main
and stereo AAC-LC. [AMD capture qualification](amd-gpu.md#opt-in-streaming-program-archive-cli) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/654](https://github.com/cjolivier01/HockeyMONStream/pull/654)

The ARM64 build uses master's ONNX Runtime header workaround. SBSA stays
on 1.30.0. Jetson stays on 1.32.0 for Orin, with a checksum-verified source
fallback when the release header archive is unavailable.
[ARM64 runtime pins](../MODULE.bazel)

The RX 9060 XT delivered 59.076 stereo pairs/s at the source and 30.425
panoramas/s after stitching. With two seeks those medians were 46.795 and
26.945. Median peak VRAM above idle was 3,154 MiB at the source and 4,484 MiB
through stitching in both modes. The full legacy AMD 4K archive reference
measured 5.284 fps. [Workloads and measurements](reference-run.md)

On the RX 9060 XT, the real-model reference ran 3,597 frames through 4K
crop, watermark, telemetry and HEVC/AAC publication. Three runs measured
21.133, 21.149 and 21.086 source fps with a median peak of 4,950 MiB above idle.
Every camera rectangle matched the direct AMD policy. Previously, the
direct AMD camera omitted the configured 10° fixed-edge rotation and first
differed by more than half a pixel on source frame 109. The shipped AMD CLI
uses the corrected camera settings and its existing Program runner.
[Workload and archive checks](reference-run.md#recorded-stereo-through-the-shared-program-graph)

The RTX 4090 cropper comparison recorded 57.118 fps on the base and 57.117
on the candidate, with 8,316 MiB peak above idle in both. All six outputs
contained 4K HEVC Main video and stereo AAC-LC audio.
[https://github.com/cjolivier01/HockeyMONStream/pull/527](https://github.com/cjolivier01/HockeyMONStream/pull/527)

The detector change measured 57.120 fps before and 57.065 fps after on the
same RTX 4090 workload (−0.096%). Median peak VRAM above idle was 8,316 and
8,242 MiB, respectively. All six timed archives contained 4K HEVC Main and
stereo AAC-LC. [https://github.com/cjolivier01/HockeyMONStream/pull/531](https://github.com/cjolivier01/HockeyMONStream/pull/531)

The saved rink mask measured 57.070 fps on the RTX 4090 against a 57.076 fps
baseline. The tracker measured 57.115 fps against the same baseline. All
three revisions peaked at 8,316 MiB above idle. Each comparison used three
timed 4K HEVC Main runs per revision, with stereo AAC-LC in every archive.
[https://github.com/cjolivier01/HockeyMONStream/pull/534](https://github.com/cjolivier01/HockeyMONStream/pull/534) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/535](https://github.com/cjolivier01/HockeyMONStream/pull/535)

The RTX 4090 ran the same pinned 4K Program export three times per revision.
The baseline median was 57.101 fps, the high-bit archive change measured
57.100 fps and the camera-policy change measured 57.096 fps. All three
medians peaked at 8,316 MiB above idle. The forced low-memory runs for both
changes produced 3840×2160 HEVC Main and 48 kHz stereo AAC-LC.
[https://github.com/cjolivier01/HockeyMONStream/pull/540](https://github.com/cjolivier01/HockeyMONStream/pull/540) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/539](https://github.com/cjolivier01/HockeyMONStream/pull/539)

The independent-output change measured 57.117 fps at 8,316 MiB on the same
RTX 4090. On the final cropper comparison the base and candidate delivered
57.080 and 57.067 fps (−0.023%). Their median peaks above idle were 8,242
and 8,316 MiB (+0.90%). The forced low-memory run produced 187 packets of
3840×2160 HEVC Main and 146 of 48 kHz stereo AAC-LC. A separate Jetson
camera test covered repeated scoreboard seeks into the first, middle and
final GOPs.
[https://github.com/cjolivier01/HockeyMONStream/pull/544](https://github.com/cjolivier01/HockeyMONStream/pull/544) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/541](https://github.com/cjolivier01/HockeyMONStream/pull/541)

The saved sink numbers matched on desktop NVIDIA and Jetson in 24 configuration
runs covering both memory profiles and accepted and rejected settings. On the
RX 9060 XT, the archive announcements matched the probed streams for the
two HEVC outputs and the H.264 mobile output. The RTX 4090 median changed
from 57.098 to 57.080 fps (−0.032%) with 8,316 MiB peak above idle on both.
The Jetson archive capability test still fails its invalid GPU ordinal check
on both base and candidate.
[https://github.com/cjolivier01/HockeyMONStream/pull/552](https://github.com/cjolivier01/HockeyMONStream/pull/552)

With the shared settings reader and blend resolver, the integrated RTX 4090
build measured 57.082 fps against the same 57.098 fps base (−0.028%), with
8,316 MiB median peak above idle in both. The low-memory archive contained
187 packets of 4K HEVC Main and 146 of stereo AAC-LC. On AMD, a run-only
overlay supplied the start and a filename containing both a comma and an
equals sign. The resulting clip contained 16 frames and the saved game
configuration retained its SHA-256.
[https://github.com/cjolivier01/HockeyMONStream/pull/551](https://github.com/cjolivier01/HockeyMONStream/pull/551)

For the same absolute clip-end request, AMD published 16 frames and the
NVIDIA encoder drained 27 video packets. Both reported `end-boundary`.
The RTX 4090 reference measured 57.097 fps before the AMD clip change and
57.100 fps after, with 8,316 MiB peak above idle on both revisions.
[https://github.com/cjolivier01/HockeyMONStream/pull/546](https://github.com/cjolivier01/HockeyMONStream/pull/546)

That difference is closed. A time limit and a clip end are one length now,
and every runner delivers the first `ceil(length × rate)` frames from the
run's first frame: [which frames a bounded run holds](#which-frames-a-bounded-run-holds).
From 60 seconds into the reference recording, one second is 60 frames and a
quarter of a second 15 on the RTX 4090, the Jetson Orin, the RX 9060 XT and
the Radeon 780M. On the three desktop GPUs `clip_length_test` reads those
counts from the archives each runner publishes, Program's and its 4K and
mobile copies, and the stitched archive where the runner has one, with 60
telemetry samples for the second. The reference run's archive, which held
3,599 to 3,646 frames in six runs on the RTX 4090 at `master`, holds 3,597
in each of six. Before, both AMD runners gave a clip end the first pair at
or past it as well, which for most starts is one frame more than a time limit
of its length. The NVIDIA runner gave either of them the pair that reached
the length and every pair its graph then held: 70 to 73 frames for one second
under the standard memory profile, a count that moved from run to run. Its
archives of a bounded run are shorter than they were by those pairs, and no
longer lose the last picture the cropper rendered.
[https://github.com/cjolivier01/HockeyMONStream/pull/683](https://github.com/cjolivier01/HockeyMONStream/pull/683)

The opt-in streaming CLI published a 16-frame HEVC archive with 14 AAC
packets on the RX 9060 XT. Managed finalization produced the recording and
sidecar and cleaned up the private work. When the CLI reported the boundary
frame, sending SIGTERM produced an interrupted result and left no archive or
recording claim. A separate 36-frame archive retained both tracks and its
requested duration after the CLI rejected seek, preview and pause requests. The 21.133 fps measurement above belongs to the
real-model graph fixture. Installed CLI performance remains a cutover check.
[Archive invocation](amd-gpu.md#opt-in-streaming-program-archive-cli) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/553](https://github.com/cjolivier01/HockeyMONStream/pull/553)

For the person-only CrowdHuman model, the corrected resize produces byte-identical
AMD and NVIDIA inputs on all 32
pinned frames in full-frame and two-tile mode. Using the frozen NVIDIA engine's
outputs, the AMD parser reproduced all 1,582 full-frame and 1,566 tiled boxes
within tolerance. With native MIGraphX inference, the RX 9060 XT reached
97.65% and 97.56% in the two modes. The Radeon 780M reached 97.97% and
98.47%. All four runs missed the 99% gate. Both full-frame runs also had
unmatched boxes outside the confidence band.
[https://github.com/cjolivier01/HockeyMONStream/pull/536](https://github.com/cjolivier01/HockeyMONStream/pull/536)

A fresh TensorRT FP32 engine with TF32 disabled matched MIGraphX FP32 on both
AMD devices. All 1,585 full-frame and 1,563 tiled boxes were within tolerance,
with zero missing or extra. On the RX 9060 XT, median inference alone took
152.7 ms per full frame in FP32 and 11.4 ms in FP16.
[Detector qualification](panorama-detector-qualification.md#december-3-fp32-qualification)

The shipped hockey-roles FP32 configuration passed on both AMD GPUs against
the RTX 5090 with the configured batch size of two and TensorRT's default
math settings. In full-frame mode 1,436 of 1,437 matched pairs met the limits,
and in two-tile mode 1,433 of 1,435 did. The one missing and one extra
full-frame box both fell inside the confidence band. The pinned stills yielded
person and official detections. In a second 32-frame corpus from later game play,
both AMD cards matched all nine full-frame and eight tiled RTX 5090 goalie boxes
within tolerance. The all-class gate also passed in both modes.
[Shipped hockey-roles comparison](panorama-detector-qualification.md#december-16-shipped-hockey-roles-qualification) ·
[Goalie corpus](panorama-detector-qualification.md#goalie-detections-during-game-play)

The automatic low-memory NVIDIA profile selects the same weights in FP16 with
a 64 MiB workspace. Both AMD devices keep the baseline’s FP32 selection.
Against two low-memory RTX 5090 builds, both AMD devices reached 97.42–97.70%
within tolerance full frame and 98.05% tiled at stock FP32. Explicit AMD FP16
also missed the 99% gate in both modes. The shipped 8 GiB RTX 3060 Ti setup
refused startup because its driver could not load the preprocessing kernel.
[Low-memory detector comparison](panorama-detector-qualification.md#low-memory-hockey-roles-profile)

The appearance candidate matched the NVIDIA reference
on team retrieval (117/128 on each) and identified 5/49 returning same-team
players, compared with 7/49 for the reference. [Detector comparison](panorama-detector-qualification.md) ·
[Appearance results](appearance-backend-qualification.md) ·
[Sample licence and file list](../LICENSING.md#deepstream-mit-sample-material)

The streaming runner pauses at a pair boundary, reports the default
runner's rates and seeks in a run that writes nothing. On the RX 9060 XT its
35 lifecycle cases and the default runner's 20 passed, and the NVIDIA outputs
kept their hashes on x86-64 and on the Jetson. A follow-up takes a queued Stop
before the next pair is read.
[https://github.com/cjolivier01/HockeyMONStream/pull/563](https://github.com/cjolivier01/HockeyMONStream/pull/563) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/572](https://github.com/cjolivier01/HockeyMONStream/pull/572)

A pause and a resume of an AMD output are now complete when the call that asks
for them returns, for a preview, the discard output and the archives. A paced
preview with sound that was paused while its renderer held no picture ended at
`Program audio device refused resume`, and a pause that met the end of an
output's start could leave the output in PAUSED for good. No sink of an output
changes state asynchronously any more, and its pipeline plays once its first
picture is in the sink. On ALSA's null device the sink before this change refused the resume
in all three paced previews on the RX 9060 XT and in one of three on the
Radeon 780M. With the change the three resumed on both GPUs, on that device
and on PipeWire's dummy output, and the NVIDIA outputs kept their hashes on
x86-64 and on the Jetson.
[The pause protocol and its two losses](amd-gpu.md#amd-playback-runtime-controls)

On rocky, a Radeon 780M with GStreamer 1.28.2 in a GNOME Wayland session,
the desktop's Play had stopped at once for four reasons. A completed
calibration that kept its cleanup flag was refused. The login session named
NVIDIA's VA driver. GStreamer's GL opened Wayland for an X11 window. GStreamer
1.28 read a video meta that a header-only output buffer had lost. With the
four fixed, the desktop's AMD Program check passed there on a virtual display:
the preview reported ready and the run completed 30 frames. On ripper, with
GStreamer 1.24.2, the same check gets no picture on a virtual display, before
the change and after it.
[https://github.com/cjolivier01/HockeyMONStream/pull/573](https://github.com/cjolivier01/HockeyMONStream/pull/573)

A normal-speed AMD preview keeps a late picture since December 22, as the
paced NVIDIA sinks always did. With a video sink's own lateness limit and QoS,
a preview on a sound device without a clock had drawn one to four pictures
on the Radeon 780M and the RX 9060 XT while its run completed every frame;
a preview paced without audio had drawn 2 of 240 on the 780M, which is slower
than the recording; and on a device that keeps time each preview on the RX
9060 XT had lost two to six pictures at its start. All of them draw every
picture now. Into no window or onto a display the GPU draws they kept their
pace; under Xvfb, where software draws each picture, the 780M's three previews
ran at a sixth to two fifths of the pace they had with their pictures
skipped. An RTX 4090 on the same null device drew 602 of 602 in one run,
faster than the recording: a device without a clock paces nothing on either
backend. A pause on such a device often ended an AMD run at `Program audio
device refused resume` when these runs were made; a pause and a resume
complete in the call that asks for them since (above).
[Program audio on AMD](amd-gpu.md#program-audio-on-amd)

With ONNX sessions on the CPU in a ROCm build, the rink model loaded on rocky
and segmented a stitched frame. The smoke test loads it three times and took
16 s in all. The same run at the base failed to load the model.
[https://github.com/cjolivier01/HockeyMONStream/pull/574](https://github.com/cjolivier01/HockeyMONStream/pull/574)

A paced AMD preview with audio is given, with each pair, every sample that
begins before the pair's picture ends. Both runners had ended each pair's
audio at the sample nearest that end, and the paced mapping presents a picture
once audio up to its end has been admitted: at 60000/1001 pairs a second and
48 kHz a timeline's first picture was 16.7 µs short of audio at one position
in five and went through with the next pair's. The desktop's seek check, run
on local merges of the frame capture, the late pictures and the pause
protocol before the three were on master, had lost two of ten runs on the
Radeon 780M to that: a
capture behind a seek to such a position waited its 30 seconds for audio that
only the runner it held up could give. With this change in those merges the
check passed 32 of 32 runs on the 780M and 8 of 8 on the RX 9060 XT with the
GPU to itself, 12 of their 120 seeks landing on such positions, and a capture
sent in one write with a seek had the new place's first picture 183 to 217 ms
after its first pair on the 780M and 32 to 57 ms after it on the RX 9060 XT,
at five positions in a row, the short one among them. On the three changes
without this one the capture at the short position had no picture after its
30 seconds, on either runner on either GPU. Archives hold the audio packets
they had at the base, alone and beside a paced preview, and the NVIDIA
outputs kept their hashes on x86-64 and on the Jetson.
[Program audio on AMD](amd-gpu.md#program-audio-on-amd)

The last four units of milestone 8 merged: the runtime property and tone
controls with the Pipeline tab, the play tracker's camera at a seek, a detector
interval, and the terminal progress screen. Each unit's own lifecycle cases
passed on the RX 9060 XT. At `interval=1` the detector read 8 of 16 pairs, no
pair it passed by carried a detection, and the tracker held 17 to 21 tracks
once it had them. A tone command to `hmstitcher0` raised the first frame's
mean luma by a factor of 1.113 over the same pairs run without one and
landed where the same exposure at launch does, and the Pipeline tab listed 15
nodes. A 60-sample recording supplied the camera at a seek into it; at a place
before it began and at one past its end the camera kept its last position and
the run said why it passed that recording over, the second time with `Selected
range contains no recorded frames`. Both AMD runners drew the screen and put
the terminal back on an interrupt.

The controls unit lifts one function out of `common/RuntimeConsole.cpp` and
another out of `pipeline_controller/GstPropertyService.cpp`, which NVIDIA
builds compile, so 11 of 3,654 x86-64 outputs and 9 of 3,922 Jetson outputs
differ from the base. Those two sources give three objects, the second being
the position-independent copy of the first; with their two generated headers
and the deliverables that link them, that is the whole list. The rest are
identical.
[https://github.com/cjolivier01/HockeyMONStream/pull/600](https://github.com/cjolivier01/HockeyMONStream/pull/600) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/601](https://github.com/cjolivier01/HockeyMONStream/pull/601) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/602](https://github.com/cjolivier01/HockeyMONStream/pull/602) ·
[https://github.com/cjolivier01/HockeyMONStream/pull/603](https://github.com/cjolivier01/HockeyMONStream/pull/603)

The reviews of each change, their prompts and the evidence scripts are on the
development hosts' shared home under `~/.hstream-parity/`, not in the
repository.

### Stitching calibration on AMD

On December 6 the owner moved stitching calibration ahead of the cutover. It
is milestone 9a with 9b: the shipped mask time is one second before the
recording's end, so a calibration that cannot make a timed mask cannot play
Program.

What is already there:

- The solve is in code a ROCm build compiles. `hmstitcher` carries the one-pass
  and the configure-only calibration with no branch for HIP that leaves it out,
  and `stitching_core` and `stitching` build for both backends. The element
  prints the `HSTREAM_CALIBRATION stage=... status=...` records and the review
  prompts, posts `hstream-stitching-calibration-phase` and
  `hstream-stitching-calibration-complete`, and takes the owner from
  `HSTREAM_CALIBRATION_INVALIDATION_ID`.
- An ONNX session asked for on the GPU runs on the CPU in a ROCm build, so the
  rink model loads on an AMD host.
- `clean_stitching_artifacts` and `clean_stitching_artifacts_from_control_points`
  are in the shared core, and the desktop calls them in its own process: Clean
  Stitching and the cleanup a Play's calibration plan asks for work in a ROCm
  build.
- The AMD check of a saved calibration accepts what the solver writes when it
  commits a solve: `status: complete` with `artifacts_invalidated: true`.

The source preparer recovered both seven-chapter playlists and the same
fractional audio offsets as NVIDIA on a private copy of the reference game.
The ROCm graph now runs a fresh alignment, an automatic mask and a separately
timed mask on both the Radeon 780M and RX 9060 XT. The timed pass checked each
camera's original filename and PTS. Cancellation, a stale generation and EOS
without a completion record were also exercised.
[Hardware fixture and commands](amd-gpu.md#amd-stitching-calibration-graph)

AMD Play now runs those passes from the normal CLI. It resolves missing camera
roles and synchronization, verifies the selected calibration assets, and reserves
the settings and source playlists under the game's calibration owner. Saved
calibration can resume just the mask. The CLI checks the graph's completion
against the current maps, then reports a playback restart on the first Program
or Stitched frame. The alignment-only route accepts `--show-scaled`,
`--force-reconfigure` and the optional `--stitching-calibration-with-ice-mask`.

On the Radeon 780M, normal Play from 14 unconfigured chapters reached tracked
Program output. In Qt, fresh calibration reached the interactive crop and Stitched
preview, and a cached alignment with a pending optional mask restarted and stopped
cleanly. Both AMD GPUs applied the same saved leveling edit and retained all
159 control points. The two hosts' `pano_modify` installations chose different
canvas sizes from identical inputs. With the same tool and libraries, the
RTX 4090 and both AMD GPUs produced identical maps and seam. The RTX 4090
ran the same three 60-second 4K exports at a median 77.313 fps on master and
77.161 fps with the calibration restart. Both peaked at 7,216 MiB above idle.
[https://github.com/cjolivier01/HockeyMONStream/pull/662](https://github.com/cjolivier01/HockeyMONStream/pull/662)

The standalone AMD CLI runs full and control-point cleanup with the shared
ownership and selection guards, and a flag spelled with a value (`--clean=1`)
names the same cleanup. Both cleaners compare a launch with a pending solve
before they publish or delete, and not again after, through one library
(`stitching/StitchFrameTimeOverride`). An ordinary NVIDIA launch keeps the
configurator's own reference edit, which is what `master` had before this
change, apart from one line that
reads a reserved reference with the shared parser. The two cleaners ran the
same 28,328 command lines against private games, with the bundled application
and with one that enables the stitcher; most of the lines were written or made
from seeds during the review. They agree on admit or refuse, on the files
removed and on the saved configuration in 28,254, and no refused cleanup
changed anything on AMD. The other 74 are differences that master's NVIDIA
launcher already had before this change, apart from two small new ones;
[Seen along the way](#seen-along-the-way) lists them. They answer 345 more
alike, which put a promoted frame selection, a frame count in the launch and a
worker variable together. Of 3,863 ordinary NVIDIA launches, 3,847 answer as
master's launcher did before this change. The other 16 run under a live output authorization,
where a launch that has to clean its pending generation is now refused before
it removes anything. Two more changes reach a launch only in hand-made
states: a launch on a saved reference in a short spelling (`5.25`) now gets
past the configurator and cleans its pending generation, where master refused
it before it wrote anything, and the default frame count comes from the
baseline, which says four, where it was compiled in. The ROCm CLI cleaned
copies of the four desktop telemetry recordings and left each published
database byte for byte as it was, and played five seconds of one on the 780M.
The RTX 4090 ran the three exports at a median 77.227 fps on master and
77.180 fps with the cleaner, and peaked at 7,216 MiB above idle in all six
runs.
[https://github.com/cjolivier01/HockeyMONStream/pull/666](https://github.com/cjolivier01/HockeyMONStream/pull/666)

The three debts that review left are settled, with no production source
changed. `CleanSelectedFramesTest.h` holds the two refusals that had no test,
both on a pending solve whose frame count neither its stamp nor the game's
canonical key records, beside a promoted frame selection. Each of the two
single edits that had passed the focused tests of every build that compiles
it now fails one: `edit_reference` given as `true` where the ROCm cleaner
compares for an active stitcher fails `amd_clean_only_test`, and the last
operand of `replaces_selection` dropped fails both CLI tests.
`pipeline_clean_only_test` picks its checks by shard and runs as four, of 88
to 133 s on the RTX 4090 and 91 to 140 s on the Jetson, where one process took
406 to 459 s of its 900 s limit. The three rules of `//src/libs/program` that
a CUDA build left out without the `amd-only` tag carry it, and
`make check-target-kinds-cuda` passes.
[https://github.com/cjolivier01/HockeyMONStream/pull/676](https://github.com/cjolivier01/HockeyMONStream/pull/676)

Qt also saved a change from General Panini to Cylindrical. Both Radeons and
the RTX 4090 produced identical projects, maps, seam and panorama from that
edit. The one-second run delivered 60 frames on each Radeon and 63 at the
NVIDIA sink. Saving a fixed 150° horizontal field of view on that recording
also produced identical projects, maps and a 2,047×1,114 panorama on all three
GPUs. [AMD validation and scope](amd-gpu.md#amd-stitching-calibration-graph)

The desktop's other saved-view edits were then made through their controls on
both Radeons and the RTX 4090: each of the 21 other projections, the
projection parameters, the field of view, the width limit, the crop and the
leveling angles, 41 edits in all. Each reframed with its 798 control points,
lens lines and stills kept and no stage of the solver. With the same Hugin
tools, the projects and coordinate maps of every edit are the RTX 4090's byte
for byte, and so are the other maps, the seam and the panorama of the 28
edits the in-process renderer makes. For the 13 that `nona` and `enblend`
render, the remapped pictures and the panorama, and in eleven of them the
seam, differ as two runs of the tools on one host do. A reframe that failed
and one its operator stopped kept the generation and the request, and the
next Play completed the view. The AMD launcher reported that stop as a failed
calibration and no longer does.
[The table, the Program rows and the limits](amd-gpu.md#saved-view-edits-on-amd)

The Rink map editor's mask assistance works in a ROCm desktop. With the saved
ice mask missing or of another size, **Use rink mask** starts the AMD CLI's
calibration-only run with the ice mask, shows the progress that run reports,
checks the mask it published against the editor's own calibration and suggests
the far-board line and the near-board arc from it. Nothing refused it at
`ae015b6d8`: the launch, the options and the mask check were already there, and
it had not been run. Two endings were wrong. The run claims the game for
itself, and the editor killed it half a second after **Stop**, which left the
game owned by a dead process from the mask stage on. A stopped run now gets
`workflow.shutdown_timeout_seconds` to end an interrupt by itself, and that
time again at a termination, and the AMD runner gives the game back within
about three seconds. And on the RX 9060 XT host a mask
pass that failed never ended: the videoprep element kept each input its failed
stitcher turned down, the camera converters ran out of pool buffers, and the
graph could not be stopped. The element now releases an input that is turned
down, on both backends.
On the Radeon 780M and the RX 9060 XT the editor prepared a missing mask and a
stale one and added its two suggestions. Pressed in the mask stage, **Stop**
ended the run in 1.9 s and 2.1 s and left no owner, and the next attempt
prepared the mask. With the rink model absent the run ended with an error on
both, the editor reported it, and the next attempt prepared the mask. Through
the desktop window two of these ran on each GPU, a missing mask and a Stop,
with the same results. On the RTX 4090 the editor prepared a missing mask and
a stale one, reported the failing run and prepared the mask on the attempt
after it; through the window, the same two checks ran. A stopped run left
the game owned there, and the attempt after it was refused, for as long as
the editor asked by a termination. Asked by an interrupt first, a run stopped
at the mask stage and one stopped as soon as it owned the game both gave the
game back there ([Seen along the way](#seen-along-the-way)).
[Mask run, checks and limits](amd-gpu.md#rink-map-editors-mask-run)

Both AMD runners answer the desktop's `@capture-preview-frame` with the
NVIDIA application's records: one picture of what a preview channel presents,
the request and time that identify it, and a receipt of its two camera frames
and crop. The picture is read from the GL texture in the draw that presents
it, on the command alone. Compared with the camera frames their receipts
name, decoded on the CPU, the pictures were those frames on both Radeons,
once the preview's sink kept each picture's surface for as long as it has
the picture: with GStreamer 1.28.2 a picture in the sink showed the one
rendered next into its surface. With the command the desktop's
saved-calibration seek check verifies the pictures after each jump, the
queued jumps at Resume and the Stop on both AMD GPUs, with the previews
offscreen and sound to a device that keeps time, PipeWire's dummy output.
On the 780M a run of it could then end at a capture straight behind a seek.
A later change removed the cause on a sound device that takes the track's
sample rate (Related PR:
https://github.com/cjolivier01/HockeyMONStream/pull/695): with it the check
passed 32 of 32 runs there (above).
With ALSA's null device it finished on neither in this change's runs: the
paced preview dropped the pictures that came late there, and the paced
output's resume was refused. Each was ended by a change of its own
(Related PR: https://github.com/cjolivier01/HockeyMONStream/pull/690,
Related PR: https://github.com/cjolivier01/HockeyMONStream/pull/693). With
the four changes on master's code the check passed on that device on both
GPUs, 4 of 4 runs on each.
[Seen along the way](#seen-along-the-way) has each of these.
[The capture on AMD](amd-gpu.md#diagnostic-preview-frame-capture) · [The seek check](amd-gpu.md#amd-stitching-calibration-graph)

Stitching Experiments' candidates run in a ROCm desktop. On both Radeons the
dialog solved two candidates in their private games through the AMD CLI,
replayed five seconds of each with pacing on (about 28 frames a second on
the 780M and 49 on the RX 9060 XT, of the recording's 59.94), promoted one, and
Program then played 300 frames on the promoted maps without matching again.
Its preview-ownership, browse and cancel-and-retry checks passed on both, the
previews in the dialog's own window on the 780M and offscreen on the RX 9060
XT host. With the same Hugin binaries the two Radeons produced the same stills,
projects, maps, seam and panorama for both candidates, byte for byte; the RTX
4090's source starts one pair earlier, so its solve matches other stills. A
game the AMD CLI had calibrated by itself left the dialog's editor disabled in
either build of the desktop, which is fixed. So is Stop of a candidate's
preview: the dialog wrote its command without the newline the AMD runner
waits for, and the runner was killed three seconds later.
[Stitching Experiments candidates](amd-gpu.md#stitching-experiments-candidates)

The player frame scan of Stitching Experiments runs on AMD. The scan is one
implementation that asks its application for the graph it reads, and the AMD
CLI takes its options and the selected-frame materialization. On both Radeons
the dialog calibrated a baseline with its mask, scanned it, solved two Players
candidates from the two selected pairs, promoted one, played Program on it and
solved a third variant from the retained stills without scanning again. A scan
cancelled from the dialog left no report and nothing claimed, as on the RTX
4090, and the batch solved when started again. On one game that the NVIDIA
application had calibrated, the AMD scan made the RTX 4090's number of
observations and chose its anchor one frame later in both cameras, which is
the two sources' first pair at a seek; the second pair was the same sample in
one scan of three and the next sample in the other two. The distributed task
still refuses every GPU stage on a ROCm profile.
[The player frame scan of Stitching Experiments](amd-gpu.md#the-player-frame-scan-of-stitching-experiments)

The match editor's real-media check builds and passes in a ROCm build. On
both Radeons it solved an automatic candidate of two pairs through the AMD
CLI, edited the matches through the editor's controls, recalibrated
the edited set as a Manual candidate with automatic matching bypassed (198
control points), saw the candidate's preview move in the dialog's window,
stopped it, promoted it, reopened the promoted Main in the editor and rendered
a leveling preview. With the same Hugin binaries the two Radeons made the same
edit and solved it to the same bytes, and one edit of a game an RTX 4090 had
promoted gave the same set and the same twelve files on all three GPUs. The
check itself had been unable to pass on NVIDIA since the dialog began to start
its runners under the process guard, which is fixed. Its `native-gl-front`
capture stays NVIDIA's: its reader cannot use the picture the AMD runners
write for `@capture-preview-frame`, so an
AMD run needs a display whose root window a reader can see. It needed a sound
device that keeps time too, until the paced preview kept late pictures.
[Match editing](amd-gpu.md#match-editing)

A game saved with a post-stitch rotation plays on AMD, Program and Stitched,
through the shared graph, and a fresh game whose settings ask for a rotation
calibrates to that output through ordinary Play. The RTX 4090 saved a copy of
the reference game at 3 degrees. Both Radeons played it with the geometry,
output revision, mask and play-tracker arena the RTX 4090 records, and their
stitched frames compare with its own at 32.6 to 32.8 dB, as an unrotated
copy's do. The Program camera starts on another window there than the RTX
4090's: ten-second recordings of both backends trace that to the tracks each
tracker has at the first sample, with the same configuration and arena and the
same detections but for one at the threshold, and AMD's camera leaves the
widest window within two seconds. The
desktop's Save Preset drops the mask when a saved rotation changes. With that
edit made by hand in a hardware test, the next AMD Play makes the mask again
with the alignment kept; the desktop's own Save Preset was not run on a
rotation. A
launch option or an unsaved Rotation control that differs from the saved mask's
rotation does the same at the launch, as the NVIDIA launcher does: the CLI
drops the saved output's mask and scoreboard polygon under the game's claim and
locks and makes the mask again with the alignment kept, whether the game's
calibration is complete or pending, once nothing of the launch's own can turn
it down any more. A saved view edit that is still pending is left to the
calibration's passes, which carry it out and make the mask for the launch's
rotation (by the code; not run, the desktop stages such an edit). No mask is
made for an angle NVIDIA's six digits do not hold: such a launch is refused by
name.
[Saved rotation on AMD](amd-gpu.md#saved-post-stitch-rotation)

The desktop's Rotation control turns the stitched output of a running AMD Play
on the shared graph, through the authorization, commit and rollback it uses on
NVIDIA. The Program stitcher runs in one pass there and makes the changed
output's rink mask before a frame of it leaves; the runner checks the epoch
against the game's settings, follows the outputs its stitcher is given, and
keeps answering while the mask is made. The default runner has no rotation during
Play: it refuses the command and the desktop puts the control back.
[Rotation during Play on AMD](amd-gpu.md#rotation-during-play)
[https://github.com/cjolivier01/HockeyMONStream/pull/678](https://github.com/cjolivier01/HockeyMONStream/pull/678)
[https://github.com/cjolivier01/HockeyMONStream/pull/684](https://github.com/cjolivier01/HockeyMONStream/pull/684)
[https://github.com/cjolivier01/HockeyMONStream/pull/694](https://github.com/cjolivier01/HockeyMONStream/pull/694)

The shared graph selects the scoreboard's corners with the shared cropper's own
selector, delivery 9d. On the Radeon 780M and the RX 9060 XT the standard ROCm
CLI played, without telemetry, a private copy of a game that had neither
corners nor a stitched snapshot. It asked at its first picture, before any pair
was completed, with the corners the model proposes on the CPU at confidence
0.996. It saved the snapshot it asked on, which is byte for byte the same on
the two Radeons, and saved the corners chosen under the game's unchanged
stitched-output generation. The board's place in frames 0 and 30 of each
Radeon's 3840x2160 archive agrees with the RTX 4090's at 32 to 34 dB and with
the default AMD runner's at 36 to 38 dB; the lifecycle cases read every frame
of their own archives. For the game's saved snapshot the two builds propose
the same four corners at confidence 0.9945, in 14 s on a CPU where CUDA takes
1.6 s. In Qt on both Radeons, with a run that records telemetry, the footer's
Select opened the dialog on the stitched picture, was cancelled once and saved
once, and three placements were acknowledged. Also in Qt on both, a game
without corners whose calibration had been cleaned was played with capture
off: the calibration dialog closed on the restart's acknowledgement, the
scoreboard dialog opened 16 and 18 s later on the first Program picture with
the suggested corners, no pair was completed while it stood open, and the
first pair followed Save Selection within a second.
While the selector is open the run goes on reading its commands. On both GPUs
a seek and a cropper setting were refused by name, a pause was prepared and
resumed, a Stop and an abort ended the run cleanly, and the operator took 32 s
at the first picture, in the middle of an archive and at the end of a run. A
cropper setting repeated from the launch of a game without corners was refused
every time before the page opened, a Save the selector refused ended the run
with the cropper's refusal, and an aborted run with its own status. A
selection asked for by a command before the first picture of a game without
corners, and declined, is followed by the first picture's own page; the
cropper counts as held across both, so a setting sent between them is refused
by name as at any open page. The desktop cannot send that sequence. A rotation
during Play retires the corners of the output the run leaves, and the footer
chooses them again on the turned output; an epoch behind a pending selection
and a request for a selection while the output is being turned are refused by
name. A game with saved corners that records nothing, on an unrotated output
and without the variable's request, still plays on the default runner, which
refuses the footer's two commands by name.
[Scoreboard selection on AMD](amd-gpu.md#scoreboard-selection-on-amd)
[https://github.com/cjolivier01/HockeyMONStream/pull/681](https://github.com/cjolivier01/HockeyMONStream/pull/681)

Calibration runs Hugin's `pto_gen`, `autooptimiser`, `pano_modify` and
`pano_trafo`, and `nona` and `enblend` where the in-process renderer
(`stitching/PanoramaRender`, which builds for both backends) does not apply
or `stitching.canvas_renderer: hugin` asks for them.
rocky has `hugin-tools` 2025.0.1 and `enblend` 4.2 since December 7; ripper
already had them.

### The desktop's cases on the shared graph

On December 22 the desktop's AMD case and the lifecycle lists ran against
both AMD runners on the RX 9060 XT and on the Radeon 780M. The desktop names
an application file and the opt-in binary refuses one, so the desktop reaches
the shared graph through the standard CLI:
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks one launch of it for the shared
graph, and the desktop's case reads the same variable for what it expects.
Which runner the CLI runs by default did not change.
[The variable and the two structural files](amd-gpu.md#asking-the-standard-cli-for-the-shared-graph)

Without the variable the standard CLI still gives the shared graph every
launch that records telemetry, and since these runs a rotated output's
launch and a Program launch for a scoreboard without saved corners as well.
So the default runner ran two of the
desktop's five cases, the preview with its controls and both archives, and
all of the default list but `telemetry` and `telemetry_abort`:

| Cases | The CLI | RX 9060 XT | Radeon 780M |
| --- | --- | --- | --- |
| The desktop's five: the preview with its controls, both archives, the database alone, the database with both archives, the database with Render off | standard, without the variable: the default runner for the first two, the shared graph for the three that record | 5 of 5 | 5 of 5 |
| The same five | standard, under the variable: the shared graph | 5 of 5 | 5 of 5 |
| Lifecycle: the default list of 25 and the two mask review cases | standard, without the variable: the default runner but for the two cases that record | 27 of 27 | 27 of 27 |
| Lifecycle: the streaming list of 46 and the two review cases | the opt-in binary: the shared graph | 48 of 48 | 48 of 48 |
| The same 48 | standard, under the variable: the shared graph | 48 of 48 | 48 of 48 |

The lifecycle lists played the reference run's recording and calibration
([reference run](reference-run.md)). Through the standard CLI the list also
passed against the compact calibration, 46 of 46 on each GPU. The desktop
played a copy with the compact calibration, on ripper on a private display the
card accelerates and on rocky on a virtual display with software GL
([the displays](amd-gpu.md#desktop-program-preview)).

At master the streaming list was 41 of 45 on the 780M: the four cases of
the first two entries below failed. What the runs found:

- **A recording listed the detector's file twice.** In a Bazel tree the
  structural file names the detector through a link, and the launch names the
  file the link leads to. The recording's archive kept both. `playtracker_replay`
  and `TelemetryReplay` refuse two entries of one name as ambiguous, so a
  seek took no camera from such a recording, and `seek_camera` has failed in
  the streaming list since those checks arrived on December 11.
  `UseLaunchTexts` now takes out an entry of a launch file's own name that
  is that file under another path (`program/ProgramRunConfiguration.cpp`). A
  tree without such links never listed the file twice.
- **Three preview cases held the sizes of before December 13.**
  `preview_protocol`, `preview_realtime` and `preview_rink_map` expected the
  panorama fitted inside Program's size, and the runner has sized its
  previews with `NativePreviewSize` since. The cases now name the preview
  budget and expect each channel's exact size, and `preview_resolution_test`
  holds the C++ rule to the same sizes.
- **The ROCm CLI did not carry the baseline's detector file.** Under
  `bazel test` the configuration root is the test's runfiles, which hold the
  CLI's data, and `config_infer_yolov8m_hockey_roles.yaml`, the baseline's
  `pipeline.primary-gie.config-file` since December 6, was not among them. A
  launch there for a game that saves no detector ended at `Could not locate
  pipeline.primary-gie.config-file` before it claimed the game, which is how
  `amd_managed_telemetry_test` stopped at `cancel-during-admission` against
  such a game, at master too. Both ROCm CLIs carry the file now. No other
  default of the baseline is a file of the configuration root. Of the
  sixteen files of the detector catalog's four families the CLIs carry three,
  so under `bazel test` the file of another choice that a game saves is
  missing in the same way.
- **The stitched archive is refused through the desktop's structural file,**
  the first entry of the list below. The lifecycle list names the filter on
  those launches and holds the refusal of one launch without it.
- **A selection is answered later.** `ready` is for a picture newer than the
  selection, drawn after the pictures the runner already held. On rocky's
  virtual display, where software GL draws about two pictures a second for
  either runner, Render on was answered after eleven frame records and 6.3 s
  by the default runner and after nineteen and 10.5 s by the shared graph. The
  desktop's case waited ten seconds and failed there. For the shared graph it
  now waits thirty, which is the desktop's own wait for a first frame before
  it asks again. On the RX 9060 XT's accelerated display the shared graph
  answered in 0.24 to 0.37 s and the default runner in 0.07 to 0.12 s.
- **The default runner's desktop case passes on ripper** on a display the
  card accelerates. Under Xvfb the preview's own pipeline ends there as
  `not-negotiated`, and the case gets no picture.

The reference run through each runner, one run of each in turn, three
times, on the RX 9060 XT, from the build tree. No other `hstream-cli` was on
the card. Other builds ran on the host meanwhile, which is what the
alternation is for:

| RX 9060 XT, 8,144 MiB | Default runner | Shared graph, through the standard CLI |
| --- | --- | --- |
| Frames per second, three runs | 5.950, 5.918, 5.855 | 5.944, 5.932, 6.019 |
| **Median** | **5.918** | **5.944** |
| Its noise floor | 1.61% | 1.46% |
| GPU memory before the run | 716, 720, 720 MiB | 716, 720, 720 MiB |
| Peak GPU memory above that | 5,395 MiB each time | 6,059, 6,057, 6,057 MiB |
| Archive | 218,169,529 bytes each time | 218,169,529 bytes each time |

The frame-rate floor holds: the shared graph is no slower than today's CLI
measured beside it, and both are above the 5.284 of November 29 that the
budget names. The shared graph holds 662 MiB more at its peak, which is
6,777 MiB on the device of the card's 8,144. Both runners ran the same
detector: the baseline names `pipeline.primary-gie.config-file`, the FP32
hockey-roles model, and that outranks the file either structural file names.
What the desktop's structural file changes is the buffers: two for the
stitcher and three for the cropper, where the first-party file gives one
each. Runs of three seconds give the rest above the idle card; the second
column is another model, CrowdHuman at FP16, which the launch names:

| Peak above the idle card | The baseline's detector, hockey roles at FP32 | CrowdHuman at FP16, named by the launch |
| --- | --- | --- |
| Default runner | 5,395 MiB | 5,182 MiB |
| Shared graph, the desktop's structural file | 6,057 MiB | 5,869 to 5,940 MiB in four runs |
| Shared graph, the first-party file | 5,645 MiB | 5,433 MiB |

The shared graph's rows were measured twice, but for the first-party file's
CrowdHuman cell, which the second measurement alone has. In the second
measurement each run's MIGraphX cache record carries the key of the compiled
detector it loaded, and the two structural files gave one key in each column. The
first-party file's single buffers leave the shared graph 250 MiB above the
default runner with the baseline's detector and 251 with the other.

What stands between the shared graph and the default. The list was written
for the default runner's cutover to the shared graph. Since December 24 that
cutover is not made
([what ships meanwhile](gpu-backend-one-application-plan.md#what-ships-on-amd-meanwhile)),
and the list stands as what the two AMD runners differ in until the one
application replaces both:

- **The structural file.** The desktop passes
  `configs/ds_hockey_app_config.yaml` on every launch and reads it itself in
  a dozen places. The opt-in binary refuses any `-c` and reads
  `configs/amd_streaming_archive.yaml`. Under the variable, and for a run
  that records telemetry, whose stitched output is rotated after stitching or
  that draws or reads a scoreboard without saved corners, the standard CLI runs the shared
  graph from the desktop's file. That file gives sink 5 no scaling filter, so the stitched
  archive is refused there. It gives the stitcher two output buffers and the
  cropper three where the first-party file gives one each, and carries a
  45 Mbit/s fallback for the 4K copy. Each file names a detector that no
  launch takes, since the baseline names one above both. The cutover has
  to settle which file the ROCm desktop names. Naming the first-party one
  was also to end the licence check's last exception, which twelve targets
  held. It has ended without that: the desktop's file is built on NVIDIA's
  published sample configuration and carries no tag
  ([unit 7](gpu-backend-one-application-plan.md#unit-7-the-structural-files)).
- **Memory on the 8 GiB card.** From the desktop's file the shared graph
  peaked at 6,777 MiB of the card's 8,144 on the reference run, 662 MiB above
  the default runner. The first-party file's single stitcher and cropper
  buffers give back 412 MiB of that, and leave the shared graph 250 MiB above
  the default runner with the same detector.
- **What only the shared graph refuses.** Laplacian blending with a
  `stitching.max_blend_levels` other than eleven, which the default runner
  takes: with six levels the default runner played and the shared graph
  answered `Streaming Program supports eleven Laplacian blend levels`. And,
  through the desktop's structural file, the stitched archive, as above.
- **The five refused rows** of the feature table, which both runners refuse:
  single-panorama playback, another detector output contract, another codec
  or container, independent audio, and a mandatory stage off. They were six
  when this was measured: a saved post-stitch rotation was refused too, and
  plays through the shared graph since
  https://github.com/cjolivier01/HockeyMONStream/pull/678. Seven launches,
  the rotated one among them and the codec and the container apart, on both
  GPUs, each got the same message from the default runner, from the standard
  CLI under the variable and from the opt-in binary, and played no frame.
- **The frame record.** The default runner's `HSTREAM_AMD_FRAME` carries
  `detections=` and `tracks=`; the shared graph's has the sequence and the
  time alone. The desktop reads neither, and its case now takes the track
  observations from `HSTREAM_AMD_COMPLETE` under the shared graph. The
  default runner's `ready` record gives Program's configured size as the
  preview's resolution, and the shared graph gives the preview's own, which
  on a card of 8 GiB or less is 1192x670.
- **Recordings.** Every recording of the shared graph carries the archive
  that Camera Experiments refuses for original-camera replay, which is the
  feature table's row on that replay. After the cutover that is every AMD
  recording.
- **Tests that hold the default runner's answers.** `amd_program_lifecycle_test`
  runs its 30 cases with the default runner's expectations: `preview_protocol`
  and `preview_realtime` expect `unavailable` for Stitched and
  `unsupported-layer` for Play, and `rink_map` writes Program's archive alone.
  At the cutover that target takes the streaming list, which
  `amd_program_lifecycle_streaming_test` already runs through the standard
  CLI. The streaming list's cases still carry `-t=20` from when the runner
  needed a finite run; the desktop's Play has no limit, and the desktop's case
  and `source_eos` are what run without one.
- **The previews' budget in the lifecycle list.** Its preview cases name the
  low-memory budget of 32 MiB for both memory profiles, so that one list
  expects the same sizes on either card: 1192x670 for Program and for a
  camera, 1778x468 for the panorama. At master, where they named none, the
  780M showed 3840x2160, 7102x1874 and 4864x2736 under the ordinary 512 MiB.
  Only a launch that names no budget still plays a preview under the ordinary
  one, and among these checks that is the desktop's case.
- **Desktop coverage.** The desktop's case covers, on the shared graph, the
  Program preview with its Render and Players controls, the Play and Rink
  layers, the Stitched and first-camera channels, both archives through
  managed publication, and the database with and without them. Pause, seek,
  the tone sliders, the Pipeline tab, the mini-map and the players' drawing
  are held by the lifecycle list at the CLI and by no desktop case. No
  desktop case selects the stitched archive either: its refusal was shown at
  the CLI. Three more desktop cases reach the shared graph since: the
  footer's scoreboard selection and placements
  (`HSTREAM_UI_E2E_SCOREBOARD_CONTROLS`), the first selection of a game
  without corners (`HSTREAM_UI_E2E_AMD_FIRST_SCOREBOARD`) and a rotation
  during Play (`HSTREAM_UI_E2E_LIVE_ROTATION`).
- **The two other manual CLI tests.** `amd_one_pass_calibration_test` passes
  on the RX 9060 XT with the variable as without it; its output did not say
  then which runner played after the restart. Two of its launches now draw a
  scoreboard without saved corners and hold the shared graph by its
  `HSTREAM_HIGH_BIT_DEPTH` line. `amd_managed_telemetry_test` has to
  pass against the shared graph too: its unmanaged desktop case expects the
  default runner's frame record (`expected legacy frames`) and changes with
  the cutover. Without the variable it passes on both GPUs against the
  reference run's recording, now that both CLIs carry the baseline's detector
  file.
- **The package** and the installed runs, as milestone 8 lists them.

### Seen along the way

- **The two backends begin a run on neighbouring source frames.** For a start
  between two frames the AMD runners take the first pair at or after it:
  left frame `ceil(S + Lo)` and right frame `left - round(Lo - Ro)`, for a
  start of `S` frames and saved camera offsets `Lo` and `Ro`
  (`media/StereoFramePlan`). The NVIDIA runner, for cameras of one rate, trims
  each camera to the frame that contains its target
  (`trim_initial_uri_playlist_buffer`): left `floor(S + Lo)`, right
  `floor(S + Ro)`. From 60 s into the reference recording, whose left offset
  is 1.0627 frames, the AMD runners' first pair is left frame 3598 with right
  frame 3597, and the NVIDIA runner's targets of 60.017729161 s and 60 s give
  left 3597 with right 3596: the same pairing, one frame earlier. A bounded
  run holds the same number of frames on both. The rest is read from the two
  sources' code and was not measured: a run to the end of a recording has one
  more pair on NVIDIA, the NVIDIA pairing moves by a frame for the starts
  whose fraction of a frame is 0.9373 or more on this recording, and cameras
  of two rates start alike on both, the first pair at or after the start,
  each camera from the frame that contains its trim.
- **On NVIDIA a camera's end can pass the last picture.** When a camera ends
  the mux sends a per-source end (`nv-stream-eos`) ahead of EOS. The video
  stages (`hmstitcher`, `vpplaytracker`, `playcropper`) wait for their worker
  before they hand EOS on, and hand this event on at once. The batch demux
  ends its source pad when the event arrives and refuses the picture that
  follows. With the cameras bounded to 60 pairs and nothing else changed, the
  cropper rendered 60 pictures and the Program and stitched archives held 59.
  At `master` before the bound
  (https://github.com/cjolivier01/HockeyMONStream/pull/683) the cropper's
  count was one more than the archive's as well: in
  the three one-second runs the review of that change made, it rendered 72,
  72 and 71 pictures for 71, 71 and 70 packets. In a GStreamer debug log of
  such a run, which was not kept, the last picture reaches the stitcher, the
  event passes it there and reaches the demux 15 ms before the picture does.
  A bounded run now retires its cameras only after every picture has reached
  the outputs, so it loses none. The end of a recording still can, and more
  than one: in the review's run to the end of the recording the cropper
  rendered 34 pictures and the archive held 29, at that `master` and with the
  bound. By the same mechanism a Stop can too; no run of one was counted.
  Keeping that event behind the pictures queued in a video stage, as EOS is
  kept, would close it for both.
- **A timed NVIDIA run whose detector engine takes more than a minute to
  build ends with nothing and exits 0.** The no-progress watchdog of a timed
  run is armed before the models are prepared, so the first check after a
  78-second TensorRT build stopped the run: "Timed run saw no video-time
  progress for 60 wall-clock seconds", a 336-byte Matroska file and "App run
  successful". The next start, with the engine cached, ran. The Jetson Orin
  did the same after a ten-minute build.
- **On the Jetson the reference run's command faulted on the GPU.** Asked for
  the reference recording's 4K Program archive
  (`--enable-sinks=ENCODE_PROGRAM_4K_FILE`) on the Jetson AGX Orin,
  `hstream-cli` at `6994a8a76` makes its first batch, and a few seconds later
  the kernel logs `sm machine check err` and an MMU fault of a compute client,
  a write to an address with no mapping, on one of the application's own GPU
  channels. Every CUDA call after it fails with `cudaErrorLaunchTimeout` and
  no frame follows. Once the run's stall watchdog ended it after a minute,
  exit status 88, and it left its claim on the game; once it ended on SIGSEGV
  in teardown. That is two tries of two, the second for 10 s of video
  (`-t 10`) after a launch into `FAKE` for one second of video that ran
  clean. In both the kernel lists the application, the desktop's two
  processes and `nvpmodel` on the GPU, so no other task held a GPU channel;
  another task's test program ran on the host's processors beside both. So
  the reference run has no number on the Jetson. The launches that ran clean
  differ from it in two things: `FAKE` in place of the archive, and the
  cropper's scoreboard off (`pipeline.hmplaycropper.show-scoreboard=0`). With
  both, the command ran there eight times for 20 s of video, at 7.7 to 8.8
  frames per second, with no GPU error. One more launch asked for the
  archive, for five seconds of video at `60c742f38`: it built the detector's
  engine first and its stall watchdog ended it before a first batch, so it
  says nothing of the fault. Which stage wrote outside its mapping was not
  looked for then, nor which of the two differences matters.
  [Stitched archive resolution](stitched-archive-resolution.md) has what was
  found since: the SDK's converter on the GPU, asked for the baseline's
  `algo2` filter with a change of size and of format in one request. The
  Jetson converts every archive on VIC now, and the reference run has still
  to be made there.
- **The NVIDIA runner's published MP4 carries the working file's clock.** Its
  working container is Matroska, whose tick is a millisecond, and the
  finalizer's stream copy keeps those times: 60 frames of a 60000/1001
  recording publish as a track of one second with a header rate of 60/1. The
  AMD archives carry the recording's own rate.
- **On the Jetson a run that writes Program and the stitched archive stops
  at its first frame.** At `master`, `--enable-sinks=ENCODE_FILE,ENCODE_STITCHED_FILE`
  on the Orin ends with `cudaGraphicsEGLRegisterImage failed: invalid
  argument` from `hmstitcher`, exit 13 and two empty files, on the reference
  recording and its saved calibration. Program's archive alone is written.
- **A first NVIDIA start with an automatic mask and the full Program archive
  fails when playback restarts.** Seen in the review of the clip length
  change, at `master` and with it: a game without saved state,
  `stitching.rink_mask_frame_time=auto` and `ENCODE_FILE` calibrates, makes
  its mask, and then stops with "Call to S_FMT failed for YM12 @ 16507x5322",
  `playback-restart status=failed` and exit 13. With the 4K copy as the only
  archive the same start plays.
- **The default AMD runner's preview holds the run to the display.** With the
  screen blanked in a Wayland session, frames came about once a second. The
  streaming runner's side previews do not wait for a surface; its Program
  preview does.
- **A paced run on a sound device without a clock is not paced, on either
  backend.** The paced monitor provides the pipeline's clock
  (`PacedPlayback::AttachAudioSink`), and ALSA's null device takes sound as
  fast as it is written: the clock ran 5,300 to 9,700 times as fast as the
  wall on both Radeons and 9,732 times on an RTX 4090, whose Stitched playback
  then showed 10 s of video in 8 s in one run. By the code nothing notices
  such a device and takes the system clock instead; no run looked for that.
- **A pause on such a device often ended an AMD run.** Every picture is drawn
  the moment it comes, so the pause found the preview's renderer without one
  and its change to PAUSED stayed asynchronous (`PLAYING to PAUSED, we are not
  prerolled`). The resume then found the pipeline busy (`element was busy with
  async state change`), the sound sink stayed paused, its ring buffer answered
  `we may not start`, and the run ended at `Program audio device refused
  resume`. Keeping late pictures neither ended this nor caused it.
  `va_program_sink_test` paused and resumed behind a single picture and could
  lose the same race on either host: with GStreamer's log on it ended there in
  three of four runs, two on the 780M and one on the RX 9060 XT, and without
  it passed in each of five. The fourth run is the next entry. An output's
  sinks no longer change state asynchronously, which ended this and the next
  (the entry on a pause that could be lost on any sound device, below).
- **A pause that landed in a pipeline's own start was lost too, on the system
  clock.** In the fourth of those runs, on the RX 9060 XT, the test's paced
  discard output, which has no sound and follows the system clock, was paused
  in the microseconds in which its pipeline committed READY to PAUSED on its
  way to PLAYING. `set_state to PAUSED` found the pipeline `busy with async
  state change`, the sink stayed `waiting in preroll for flush or PLAYING`,
  the resume 600 ms later was busy too, and ten seconds later the output ended
  at `DEADLINE_EXCEEDED: Program output did not finish EOS`. No preview and no
  sound device are in it, so another clock for a monitor that keeps no time
  would not have ended every lost pause.
- **GStreamer's base sink can read an early picture as late.** Its check
  before `prepare` calls the lateness test as if the picture were late,
  whatever the jitter, and the test adds a negative jitter to an unsigned
  start time (`gstbasesink.c`; seen with GStreamer 1.24.2 on the RX 9060 XT,
  and the source of 1.28.2 has the same lines). A picture
  that comes before the running time has passed the sink's latency is then
  dropped as `buffer is too late 5124095:34:33.7...`. With a lateness limit
  each paced preview on the RX 9060 XT lost two to six pictures this way,
  from its second on, and none that was late.
- **Two reads of a window do not tell a standing preview from a moving one.**
  The base sink draws a late picture when the last one drawn is more than a
  second older, so a preview that stood still on the null device drew up to
  four pictures in a run, seconds apart, and two reads either side of one
  differ. Six reads a second apart, before the change: one picture six times
  in two of the RX 9060 XT's three previews and two pictures in the third,
  and under Xvfb on the 780M a black screen and then one picture five times.
  After it: six pictures on the RX 9060 XT, and a black screen and then five
  pictures on the 780M. A check that compares the pictures of a paced preview
  should ask for three or more.
- **ripper's virtual display takes none of the preview's pictures.** With
  GStreamer 1.24.2 and Mesa 25.2 the preview's own pipeline ends as
  `not-negotiated` under `xvfb-run`. The RX 9060 XT passed desktop
  telemetry capture with preview on and off under GPU-accelerated Xwayland.
  [Desktop telemetry checks on both GPUs](amd-gpu.md#desktop-telemetry-only-qualification)
- **With GStreamer 1.28.2 a picture in the preview's sink showed the one
  rendered next into its surface.** The sink is given a picture the GL colour
  converter makes from the pushed VA surface, and the GPU runs that
  conversion only when something makes it, which a draw at the picture's
  time need not: in the tests' display, which has no surface, a picture that
  had been drawn was still made from its VA surface when it was next read.
  So the picture reads the surface for as long as the sink has it.
  GStreamer 1.24.2's converter copies its input's metas
  to its output, the upload's reference to the pushed buffer among them.
  1.28.2's does not, and the surface went back to the pool while the sink
  still had the picture. The frame capture found it. On the 780M, at commits
  whose sink was the one `master` then had, with the capture added, 12 of 12 captures of the
  shared-graph runner's playing Program preview, launched without the
  desktop's channels, were the next frame of the Program archive written in
  the same run, and every archive frame compared was its own pair. By the
  review's own comparison all 36 captures of three such runs were one frame
  late. `va_program_sink_test` read frame 5 under the time of frame 4 in one
  of its four runs there. Right at such commits: the default runner's
  captures (12 of 12), a launch with the desktop's three channels (12 of
  Program and 12 of Stitched), and everything on the RX 9060 XT with
  GStreamer 1.24.2. `master` had no capture then, so none was taken at `master`
  itself. `VaProgramSink` now gives the converter's
  output its input as parent buffer, so the surface is out of the pool for as
  long as the sink has the picture, and an output that waits for a surface
  waits for its sink. A first form of the fix, a reference of the output's
  own that was given back when the pool ran out, covered a preview that is
  not paced and no paced one whose producer is ahead of its clock: in the
  review's probe 18 of 21 captures of such a preview showed the picture
  pushed eight later. At `f18eb5252` the sink test's paced cases and the
  graph test's run at normal speed pass on both GPUs, and fail on the 780M
  with the first form's sink. The review then found an edit those tests
  passed on the 780M: an output that keeps only the surface of the picture
  its converter was given last, under which the review's probe once read
  frame 3 under the time of picture 1, a picture already drawn. The sink test
  now looks at the pool while the sink has a shown picture and one waiting
  for its time: at `a9af13c18` it passes on both GPUs, and with that edit it
  fails there on the 780M. Every picture of a real recording compared was
  its named frames': 16 a GPU from previews that are not paced, and from a
  paced Program preview 11 on the RX 9060 XT and 3 on the 780M.
  The camera tabs' player (`SourceCameraPlayer`) has the same upload and
  conversion in front of its `glimagesink` and was not run for this.
- **A paced AMD run with sound to ALSA's null device ended at its Resume**,
  with `Program audio device refused resume`, at `master` and at this
  change's commits. It was seen with that device alone, which keeps no
  time. The desktop's saved-calibration seek check ended
  there on the RX 9060 XT, after the pictures at its start and after its two
  seeks had verified. Calibration playback at normal speed, paused and
  resumed by command, ended that way in two of three runs of `master` on the
  RX 9060 XT. `va_program_sink_test`'s clocked preview plays to a null device
  of its own in every run. On the 780M the refused resume ended one of
  its two runs at the base, three of fifteen at earlier commits of this
  change and none of five at `f18eb5252`. On the RX 9060 XT it ended one of
  the review's ten runs that reached that case and none of this change's
  own. At these commits the lifecycle suite's `preview_realtime` case played
  no sound for that reason, and said why: with sound to this device the
  output restarted the device before the audio sink had reached PLAYING
  again. With PipeWire's
  dummy output, which keeps time, the seek check resumes and passes on both
  GPUs. The refused resume was ended by a change of its own (Related PR:
  https://github.com/cjolivier01/HockeyMONStream/pull/693), and the case now
  plays a shorter paced run with its sound to that device first, through two
  pauses.
- **A paced AMD preview showed almost nothing while its pictures came late**,
  at this change's commits. Left to itself a video sink drops a picture that
  comes after its time and tells the elements before it to skip the ones
  that follow. With sound to the null
  device every picture is late: on the 780M the paced calibration preview
  showed its first picture and then the one 1.55 s in for the next 20 s,
  while the run completed some 200 more pairs; on the RX 9060 XT the seek
  check at `599f93a0c` saw the first picture for most of a second and then
  the one a second in, each time. Without sound the 780M's preview stood at
  the picture one
  second in:
  it played that game's calibration playback at about 11 pairs a second,
  under a fifth of normal speed. Unpaced it showed a newer picture at every
  look. The seek check wants a later picture within ten seconds of each
  jump, and on the 780M with the null device there was none after the
  forward jump in the 10.5 s it looked. With PipeWire's dummy output the
  check's pictures advanced at every look on both GPUs. Related PR:
  https://github.com/cjolivier01/HockeyMONStream/pull/690
- **A capture straight behind a seek, or in a run's first moments, could
  wait out its bound in a paced AMD run with sound, and with the sink as it
  was then the run ended with it.** The capture waits for a timeline's first
  picture to be drawn, on the thread that feeds the run. The paced mapping
  lets a picture through once sound up to its end has been admitted, and one
  pair in five got 800 samples, 16.7 µs short of its picture where it was a
  timeline's first: that picture went through with the next pair's sound,
  and the next pair could not come while that thread waited. The mapping
  waited for that sound as well, with a bound of
  its own, `runtime.local_playback.mapping_timeout_ms`, which the baseline
  sets to the same 30 s as the capture's `runtime.amd.operation_timeout_ms`.
  The two ran out together: the capture had no picture, the output failed
  with `Could not preserve paced audio/video presentation`, at the capture's
  own call or straight behind its answer, and by the runners' code, read and
  not run, the run ended. The review's two probes measured the output at the
  sink on the RX 9060 XT, with a first pair one sample short: in one, no
  picture after 30.000 s, and 40 ms later the output had failed, 3 of 3; the
  other's runs ended the same way. The mapping's bound
  stands still while the output's pipeline is asked to be PAUSED, which is
  where the pause protocol keeps an output until its timeline's first picture
  has come (Related PR:
  https://github.com/cjolivier01/HockeyMONStream/pull/693). On the three
  changes merged the first probe had no picture after 30.000 s and an output
  that went on, 3 of 3, and that change's runs of the desktop's seek check
  on such a merge stopped at a capture for 30 s with `GPU preview has not
  presented a frame` and then ended normally at the check's Stop, in 2 of 10
  runs on the 780M. The seek
  check asks for a capture right behind each seek. On the RX 9060 XT the new
  place's second pair is in before the command; on the 780M it often is not.
  In this change's own runs 3 of 17 seeks began with such a pair, and so did
  every run's own start, 7 of 7; the second pair came first each time. The
  cause was removed by giving a paced preview, with each pair, the sound up
  to its picture's end (`media/AudioCoverage.h`).
- **The seek check's two window runs on rocky said nothing of its virtual
  display.** Under `xvfb-run` the calibration preview's window took its
  first picture and none in the 10.5 and 10.9 s the two runs looked. Both
  were paced, with sound to the null device, and the offscreen run of the
  same check stood at one picture the same way. An unpaced window was never
  run here, and another change's runs have the 780M drawing under Xvfb. Both
  runners' previews draw into no window with
  `HSTREAM_AMD_PREVIEW_OFFSCREEN=1`, which is how every capture test of this
  change ran on both hosts, and every AMD run of the seek check that verified
  a picture after a jump. The seek check was started four times in a window
  under Xvfb: these two, a start on rocky that the ownership dialog stopped,
  and one on ripper whose preview ended as `not-negotiated`. None got past
  the check's first stage, the pictures at the start, and a window was not
  tried with a sound device that keeps time.
- **A bare click on Play can open the ownership dialog.** `requestPlay` opens
  the modal dialog when it cannot inspect the game's admission. The window's
  own load-time readers hold that lock for moments at a time, and for about
  twenty seconds while a copied game's artifact identity is first bound on a
  shared filesystem, so a person who clicks then gets the dialog too.
  `run_preview_transitions_e2e` clicked Play directly and then waited on the
  dialog: two of six starts on NFS copies ran to their 420 s limit, and a
  third was ended at 177 s by its run's time limit with the dialog on its
  screenshot. It now clicks through the test file's `play()`, which waits for
  the admission, as the other end-to-end cases do. A window that opened the
  dialog on every first click would now pass this check where it used to
  hang.
- **The shared-graph runner's lifecycle preview cases failed on a size.**
  `preview_protocol` and `preview_realtime` of
  `streaming_program_archive_test` wanted the Stitched preview fitted inside
  Program's size. The RX 9060 XT's run made Program 1192x670 and Stitched
  1778x468, the 780M's 3840x2160 and 7102x1874. `preview_protocol` failed
  so on both GPUs, and at `master` on the RX 9060 XT; `preview_realtime` on
  the 780M, where it was run by itself, since the list stops at its first
  failure. The default runner's two cases passed on both. The cases were
  given the runner's sizes since:
  [the desktop's cases on the shared graph](#the-desktops-cases-on-the-shared-graph).
  Related PR:
  https://github.com/cjolivier01/HockeyMONStream/pull/682
- **A game copy got a new generation on another host.** A private copy that
  rocky had played was given a new generation token by a plain CLI run on
  ripper, and its rink mask then counted as stale. The identity file binds each
  artifact's device number, which differs between hosts that mount the same
  home. It was seen once and is not explained: desktop runs on both hosts had
  played the same copy before.
- **`stitching_experiment_dialog_test` failed once in a full run on rocky** and
  passed five times alone.
- **The two backends' sources start one pair apart.** From the start of a
  recording whose left camera is offset by 1.06 frames, the NVIDIA source's first
  synchronized pair is the right camera's first frame with the left camera's
  second. The AMD source's first pair is one frame later in both cameras, and
  as well synchronized. At `--start-time=60` the NVIDIA application's first
  pair was four frames earlier than the AMD one's. The stills a calibration
  captures say so in their EXIF times. A fresh solve therefore matches other
  stills on the two backends and its control points and maps differ, where
  the two Radeons capture the same bytes.
- **The NVIDIA scan's detector identity changes with every launch.** Its
  model identity hashes the launch's runtime inference file, and that file
  names the detector's parser library under a directory made for the launch
  (`~/.hstream/runtime-lib-path/.../launch-<digest>-<number>/`). Two scans of
  one baseline by one build on the RTX 4090 differ in
  `detector_model_identity`, `detector_identity` and the plan's fingerprint,
  and in nothing else. The AMD identities name no per-launch path: a second
  launch from the same environment writes the same report byte for byte. Not
  changed here.
- **Promoting a player selection can take a minute on the network home.** The
  selected stills a Players candidate retains are 368 MB, and promotion copies
  and identifies them and the generation. With the game on the network home
  that took 9 and 10 s on the 780M host in two runs and about a minute in a
  third, past the minute the dialog test's real modes gave it; 33 to 49 s on
  the RX 9060 XT host and 20 to 37 s on the RTX 4090 host. The test now gives
  it five minutes and prints the time.
- **A shown passage on NVIDIA can present nothing.** In fifteen runs of the
  dialog test's `--gpu-player-smoke` with its passages shown in a window on
  the RTX 4090, three of 40 five-second passages showed no picture, and each
  failed its run at "Preview did not present frames". The runner re-armed its
  Stitched preview, played the passage at 60 frames a second and ended, and
  its renderer never started. Each of those three launches printed
  `GStreamer-CRITICAL **: gst_segment_clip: assertion 'segment->format ==
  format' failed` once while its graph started; no launch that showed its
  picture printed it.

  All three were launches of the CLI built with the shared scan: three of its
  19 passages, against none of the 21 passages of the CLI built just before
  it. By launch of any kind the line was about as frequent with both, 3 of 61
  and 1 of 63, and the earlier CLI's one was a solve, which has no window to
  lose. No passage of a CLI without the shared scan has been seen to lose its
  picture, so these runs do not show that the loss is older than the scan's
  change.

  That it is not that change's rests on the code, as an argument, and not on
  the counts. A passage's launch names no scan option, and the three changed
  places of `PipelineApp.cpp` beside the include are inside branches that need
  one; no changed or new object has a static initializer. The review of that
  change traced the critical to GStreamer's video decoder base class finishing
  a frame for NVIDIA's hardware decoder, on the decoder's own task, with no
  frame of this repository on the stack and the same stack with either CLI, at
  the place where a launch with a start time resets the decoder after its
  preroll seek (`deepstream_source_bin.cpp`). Alternating the two CLIs on that
  GPU, the review saw the critical once in 170 headless launches with each,
  and in 65 windowed launches with each no critical and every first picture:
  the conditions of the dialog's runs were not reproduced. Not changed here.
- **Cancel batch quarantines a candidate on NVIDIA.** With the dialog test's
  `--gpu-cancel` on the RTX 4090, the runner printed `User Interrupted..`
  three times after the interrupt, was still alive after the dialog's three
  seconds and was killed (exit status 137). The dialog could not then confirm
  that the process group had stopped, and kept the candidate as `Process group
  still active; workspace retained`. No game stayed claimed. The AMD runner
  stops within the three seconds, and its candidates solve when the batch is
  started again. Of four later runs on that GPU two ended the same way; in
  the other two the runner printed the line once and exited with status 0
  inside the three seconds, and the row read Cancelled. The counts are no
  rate: the later runs were repeated until the runner was killed. By the
  code, the dialog looks once for a solving runner's process group, 100 ms
  after it asks the process guard for the kill. In those runs the guard
  acted within its poll of about a second, so that look mostly came before
  the kill. A request now wakes the guard, which sends the kill at once; the
  runs have not been repeated since.
- **A second user of a game's experiment store can abort a promotion.**
  `OpenStitchingExperimentStore` ends by refreshing the game's inventory, which
  rewrites `manifest.json` by temporary file and rename beside the saved
  calibration, and so does every write of the experiment index. A promotion's
  transaction reads that directory's modification time twice while it
  synchronizes a journal marker, about 4 ms apart on the NFS home, and returns
  `Transaction recovery root changed while synchronizing its protocol marker`
  when it moved. The match editor's check opened the store in every 100 ms
  tick and lost three promotions of three that way on an RTX 4090; it opens
  the store once now. The dialog was not seen to open the store or write its
  index during its own promotion. By the code, a second dialog on the same
  game, or a web job that opens the store or writes its index, makes the same
  writes; neither was run.
- **A saved match set does not follow its game to another directory.** Its
  source context digests the canonical paths of the chapters. In the match
  editor's check in its `main` mode, on a copy of a promoted game, saving the
  edit gives `FAILED_PRECONDITION: Edited matches belong to different camera
  sources, synchronization, reference time or frame count`. No row is added,
  and the check then waits for one until its twenty-minute limit: that run
  was stopped by hand. The comparison of one edit on three GPUs therefore
  restored one saved game at the same local path on each host.
- **On ALSA's null device the 780M's paced previews stood still after two
  pictures.** A candidate's passage is paced and its clock is the sound
  monitor's (`common/PacedPlayback`). ALSA's null device takes sound as fast
  as it is written: 6.4 s of it in 11 ms, in a sample with GStreamer's test
  sources on the 780M's host, with GStreamer 1.28.2. The sound sink's clock
  ran further still there: 23 hours four seconds into one preview's process,
  and 640 to 700 hours at the end of a passage on the bare device. The AMD
  preview's `glimagesink` had GStreamer's lateness limit then, where every
  paced NVIDIA sink is told to keep late pictures (`max-lateness=-1`, QoS
  off); it has those two settings since. In five logged runs, four on the bare device and one on the null
  device behind the linear PCM wrapper that the desktop's own check writes for
  itself, the renderer drew the first picture and dropped what followed as
  late. One more picture reached it seconds later, hours late, and was drawn
  all the same, in three runs with base sink's warning that a lot of buffers
  are being dropped, which is its rule for a picture that comes more than a
  second after the last one drawn. That picture's quality-of-service message
  put the mark hours past the passage's end, so `glupload` skipped the rest.
  Four of the runs played their passage to the end: two pictures of 1,199, and
  28 to 43 s on the second. The fifth was stopped by the match editor's check,
  which passed it on its two pictures; the check now asks a screen capture
  for three. On the RX 9060 XT's host, with GStreamer 1.24.2, the bare
  device had another outcome: no picture at all. On an RTX 4090 a null device
  left the preview running ahead of the recording instead, 1.3 to 1.4 times
  its pace between the two pictures a run captured. A run that only counts the
  frames its outputs took sees none of this.
  [Program audio on AMD](amd-gpu.md#program-audio-on-amd)
- **ripper's rootless Xwayland shows a window to no reader of the root.** The
  match editor's check reads the dialog's window with `QScreen::grabWindow`,
  which asks for the root window's pixels. On the Xwayland that a headless
  sway starts for itself `xwd -root` fails. A second Xwayland started without
  `-rootless` inside the same sway has a root of its own, and the check
  passed on it.
- **A Stop of the Rink map editor's mask run left an NVIDIA game owned.** The
  run claims the game for itself, and **Stop** sent SIGTERM to its process
  group. Outside model preparation the shared application has no handler for
  that signal, so the run died with its claim: after a Stop three seconds in,
  or in the mask stage, `_hockeymon/game-operation.yaml` named a dead
  `pipeline` owner, the next **Use rink mask** failed with "Game is owned by
  pipeline ...; wait for confirmed completion or cancellation cleanup", and
  the game needed **Review ownership**. The AMD launcher installs a handler
  for both signals just before it takes its claim (`ClaimPipelineGame`) and
  gave the game back. The editor now asks by an interrupt first, which every
  runner ends in order once it has its handler for one, and starts the run
  with the interrupt ignored until then; see
  [Rink map editor's mask run](amd-gpu.md#rink-map-editors-mask-run). The
  root is the application's and stands: it claims the game before it can take
  an interrupt (`initializeInstances`, then `_intr_setup` in `createMainLoop`,
  with only model preparation's own handler in between), where the launcher
  installs its handler first. Whatever starts it so that it claims for itself
  and interrupts it in those first seconds leaves the game owned, a Ctrl-C in
  a direct `hstream-cli` run among them. Opening the application's route
  before its claim would mend that for every caller; it changes what the
  application does at a signal, so it owes the session comparison.
- **The editor ends a mask run it had to kill with the text of a clean
  stop.** "Stopped. Previous marks are retained." is what it shows after any
  Stop, for a run that ended in order and gave the game back and for one
  that was terminated or killed and may have left it owned. While the editor
  asked by a termination that was every NVIDIA Stop after the claim and
  outside model preparation; now it is
  a run that outlives `workflow.shutdown_timeout_seconds` of interrupts, on
  either backend, and the two ends of the shared application that the AMD
  page lists. The operator learns that the game is owned from the next
  attempt. `hm::run_command` already tells the two apart (it returns -1 for a
  run that died of a signal), so the editor could say it.
- **`//scripts:workflow_controller_test` failed once in a full run on rocky**
  (`test_unproved_local_retirement_retains_ownership_and_scratch`:
  `'running' != 'recovery'`) and passed five times alone. It had failed under
  load on monster before.
- **A stopped or failed mask run records `rink_mask_status` differently.** The
  NVIDIA configurator writes `rink_mask_status: pending` and
  `artifacts_invalidated: true` when it starts a mask over a complete
  alignment. The AMD launcher leaves the record as it found it until the mask
  is published. Both end at `complete` on success, and neither reads
  `complete` without checking the mask file against the output generation, so
  the next run on either backend makes the mask.
- **The ROCm desktop sets `GST_GL_WINDOW` once its application object
  exists**, because Qt's `-platform` option decides the window system. Qt's
  threads and the diagnostics writer run by then, and with glibc before 2.41
  a `getenv` in another thread at that instant can read an array that was
  just replaced. Setting the variable in the child's environment, and giving
  the camera tabs' player an X11 display through its GL context, would avoid
  the write.
- **The CLI's refusal of a named window with another `GST_GL_WINDOW` has no
  test**, and the element test of the header-only copy holds one video meta
  with no frame flags.
- **A paced AMD picture still waits for the next pair's audio on a sound
  device that does not take the track's sample rate.** The paced mapping
  admits audio where it reaches the device's sink, after `audioresample`,
  which keeps back the end of what it was given until more arrives: of a
  first buffer of 801 samples at 48 kHz it handed on 702 at 44.1 kHz, 15.9 ms
  of 16.7. The audio admitted for a picture then ends before the picture
  does at every pair position, as a timeline's first one did at one position
  in five before a paced preview was given the audio that covers its
  picture. ALSA's null
  device, the `default` device through its `plug` layer and PipeWire take the
  track's rate as it is, and every run here had one of those; a raw `hw:`
  device of another rate would not. An owner that waits for a picture's draw
  before it gives the next pair would wait there at every start and after
  every seek.
- **Whether a paced preview has drawn a timeline's first picture before the
  runner reports the second pair is a race**, and stays one. The lifecycle
  case `paced_audio` reports it for each of its five seeks and holds the
  mapping's log instead. On the Radeon 780M the draw came first at every
  seek, on both runners, in every run. On the RX 9060 XT it came second at
  one seek of five in the default runner's runs; in the shared graph's,
  where the second pair is reported sooner, at all five on this change's own
  code and at three of five on a local merge with the frame capture, the
  late pictures and the pause protocol.
- **Nothing shows how an unpaced AMD preview's audio is split between
  pairs.** A paced preview is given every sample that begins before its
  picture ends, and an unpaced one the sample nearest that end, as before. An
  edit of either runner that gives the unpaced one the covering audio too
  passes every test: an unpaced preview has no mapping, and its device takes
  the same samples either way.
- **On the shared graph a pair's last sample can still wait for the next
  picture.** Where a picture's end, cut at the nanosecond, lies less than a
  nanosecond past a sample's start, the covering count takes that sample,
  and in the bridge's single block the paced mapping gives it a time equal
  to the picture's end and keeps it for the next picture. The picture is
  drawn and a capture gets it. An owner that then gives no pair within
  `runtime.local_playback.mapping_timeout_ms` while it plays ends the output
  with `Could not preserve paced audio/video presentation`; a pause extends
  the bound. It is not new: with the nearest sample the same stall ended the
  output behind every short picture. The default runner gives that sample as
  a block of its own and does not wait there, and the bridge could do the
  same. The review of the change counted 707,052 such samples among
  39,252,960 pictures in the bridge's order, and on the RX 9060 XT the
  shared graph's own `paced_audio` log had three such lookups. The last
  picture of a recording can also still go through late: the playlist stops
  at its duration, so a covering sample past the recording's end is never
  given.
- **Two things about the covering read have no test.** The origin of the
  default runner's covering read where the audio camera starts late: the
  harness's game has no such offset, and with the offset left out of the
  origin `paced_audio` still passes; with an offset that edit would end the
  run at `Audio watermark cannot move backwards`, not play wrongly. And the
  128-bit products of `media/AudioCoverage.h`: made 64-bit they pass
  `audio_coverage_test`, whose largest product stays under 2^63; they would
  differ past 26.7 hours of a timeline at 96 kHz.
- **The NVIDIA cleaner does not look at a recorded stop request.** With a
  desktop-owned game whose owner has `cancel_requested: true`, `hstream-cli
  --clean` on NVIDIA removes the artifacts. The AMD cleaner looks for a
  signal once it holds its claim and for a stop just before its first write,
  and stops with the game as it was.
- **A pause of an AMD output could be lost on any sound device, not only one
  without a clock.** The renderer answered a pause asynchronously, and the
  pause stayed pending while it held no picture: at once on a device that
  keeps no time, and on a device that keeps time as soon as the last picture
  given had been shown. With its sound on PipeWire's dummy output, the sink
  master then had ended the sink test's case of a preview that holds no picture
  at the refused resume, as it did on ALSA's null device. The runners' own paused
  runs on the dummy output resumed with that sink, seven of seven here;
  the measurements of https://github.com/cjolivier01/HockeyMONStream/pull/690
  had eight of eight. That the runners pause within moments of giving a pair
  would explain it, and was not measured.
- **An AMD output's clock now starts at its owner's next call after the first
  picture is in the sink**, which for a runner is one pair later than the
  sink's own preroll started it. On a device that keeps time a paced preview
  is drawn as it was: 239 and 240 draws of a picture in runs of 240 on the RX
  9060 XT. On a sound device without a clock a paced preview already stood at
  a few pictures of a run, which
  https://github.com/cjolivier01/HockeyMONStream/pull/690 is about, and which
  pictures changed. The desktop's seek check shows it. It needs the frame
  capture of https://github.com/cjolivier01/HockeyMONStream/pull/691 and was
  run on local merges with that pull request, at `0e41822c6` and at its later
  head `7cc1849d4`. At `0e41822c6` alone, with the sink master then had, the second
  picture was the one a second after the first, the base sink's one late
  picture a second, and the check went on to its Resume. Merged with this
  change, at either head, the preview on the RX 9060 XT stood at the run's
  second picture for the ten seconds the check waits. With the late pictures
  of https://github.com/cjolivier01/HockeyMONStream/pull/690 merged in as
  well, the check passed on that device and on PipeWire's dummy output in
  every run on the RX 9060 XT, and on the Radeon 780M wherever the wait of
  the next entry did not stop it. A check that waits for a later picture on a
  device without a clock needs the late pictures kept.
- **A paced picture whose own sound ended short of it waited for the next
  pair's sound.** The paced mapping lets a picture through to the renderer
  once sound up to the picture's end has been admitted, and the runners
  rounded each pair's sound to the nearest sample. At 59.94 pictures a second
  and 48 kHz one pair position in five got 800 samples, 16.7 µs short of its
  picture, and that picture went through with the next pair's sound: the
  mapping's log on the Radeon 780M had `audio-end=16666667` against
  `end=16683333` at a run's first pair, with the pause protocol's change and
  without it. An owner that waits for a timeline's first picture to be drawn
  before it gives the next pair waited for sound it would give next. The
  frame capture of https://github.com/cjolivier01/HockeyMONStream/pull/691
  waits that way. On the 780M, where the capture reaches the runner before
  the second pair, the desktop's seek check on the three changes merged lost
  two of its ten runs there, both on ALSA's null device (four of six passed
  on it, and four of four on PipeWire's dummy output): each at a capture
  behind a seek that landed on such a position, 10,359,304,171 ns and
  20,953,220,838 ns, which got no picture for 30 s. The sound device had no
  part in it. A paced preview is now given every sample that begins before
  its picture ends (`media/AudioCoverage.h`), and the check no longer stops
  there on either GPU.
- **The NVIDIA launcher wants booleans in an application file spelled `1` and
  `0`.** `complete-configuration: true` is refused ("bad conversion"), and
  `hmstitcher: {enable: true}` ends the launcher on an uncaught yaml-cpp
  conversion in `complete_configuration`, for a cleanup with a reference edit
  after that edit was published. The AMD launcher takes both spellings. The
  NVIDIA cleaner now refuses `enable: 2`, which it read as enabled on `master`
  before (https://github.com/cjolivier01/HockeyMONStream/pull/666) and the AMD
  one reads as enabled.
- **The NVIDIA launcher trusted its record of a mask's rotation over the
  mask's own output.** It found a saved rink mask stale by its record alone,
  `stitching.generated_field_mask_post_stitch_rotate_degrees`, the rotation of
  the launch that last dropped a mask, and without a record by whether the
  launch or the game was rotated. A rotation during Play publishes the turned
  output's mask and writes no record. After one that was not saved, the next
  launch at the saved rotation kept the mask, could not reuse it and could not
  replace it: it waited five minutes and ended with status 13, at every launch
  until Clean Stitching. A mask without its record, or beside an older one,
  ended the same way. The launcher now also reads the rotation from the name
  of the saved output, and a launch that uses the mask makes it again:
  [a saved mask of another rotation](rink-mask-frame-time-design.md#a-saved-mask-of-another-rotation).
  It takes two rotations for the launch's there, the configured one and the
  one the stitcher is given for it, because the application hands the stitcher
  a float written at six significant digits and the stitcher names its output
  by that: a game saved at 2.4999999 has the output of 2.5. A rotation among
  the stitcher's own `properties` or `private-properties` no longer outranks
  the launch's on NVIDIA: `create_hmstitcher_bin` gives the stitcher the
  rotation the launcher resolved last, so the launcher knows the output for
  every launch.
- **The NVIDIA cleaner reads a pending solve's `status`, `stale_from`, cleanup
  mark and view edit from the launch's configuration**, so an option or overlay
  that names those stamp keys changes what it cleans, and so do user Defaults
  that name the mark. The AMD cleaner reads the saved game. No caller passes
  such an option, and no code writes the mark into the Defaults.
- **With `--stitch-frame-time` the NVIDIA cleaner reads the game twice and
  compares the two reads only when the game has a frame selection.** It reads
  when it starts and again under the locks. A writer that takes the game's file
  locks without its claim can change a pending solve in between. The cleaner
  then cleans the changed game, or, when the change took the recorded limit
  away, refuses after it dropped a redundant reference. Master did not compare
  the reads at all. The AMD cleaner compares its two reads and refuses.
- **`scoreboard_selector_test` fails now and then on the Jetson.** At master,
  run by itself on the Jetson host, it failed 2 times of 5 and 1 of 20 with
  "valid scoreboard selector POST must succeed". Seen while
  [https://github.com/cjolivier01/HockeyMONStream/pull/681](https://github.com/cjolivier01/HockeyMONStream/pull/681)
  was reviewed, whose build of that test for the Jetson is master's file.
- **An NVIDIA run that builds its detector engine at its start can end without
  a frame.** With an empty TensorRT cache, a one-second Program run on the RTX
  4090 built the engine in 104 s and then stood 60 s without video progress,
  until the timed run's watchdog stopped it: exit 0 and an archive of 336
  bytes. The same launch with the engine in the cache wrote its archive. Seen
  once, on master's NVIDIA code, and not looked into there; the entry above
  on a timed NVIDIA run whose engine takes more than a minute to build has
  the same ending, and names where the watchdog is armed.
- **An ordinary NVIDIA launch can publish a reference edit and then refuse.**
  With no saved frame count and a user default or
  `HM_STITCH_CALIBRATION_FRAME_COUNT` other than four, `--stitch-frame-time`
  stamps a count and the launch then fails on the conflict, leaving
  `config.yaml` changed. The same happens with `HM_MAX_CONTROL_POINTS` other
  than the saved limit. Master does the same. Neither cleaner ends that way.
  A cleanup that starts a solve on a game without a saved count stamps the
  default's or the worker's and cleans. One that owns a pending solve whose
  count the launch contradicts, or meets a worker variable that names another
  value than a saved one, refuses before it writes.
- **A cleanup's `--options=stitching.control_point_limit=N` does not replace
  a game's saved control-point limit** in the stamp of the solve its reference
  edit starts, on either cleaner: the saved
  `hstream_ui.stitching_calibration.control_points` wins, which is
  `read_control_point_limit`'s precedence. Naming that key in `--options`
  does replace it.
- **The two cleaners read a command line differently in four ways.** A
  refused cleanup exits 1 on AMD and 3, 9, 10 or 13 on NVIDIA. With several
  `-c` files the AMD cleaner takes the first eligible file on the command line
  and the NVIDIA cleaner the lowest `application.stage`; below stage 0 the
  NVIDIA launcher also drops every option but a short list. A game named
  twice is the first `-g` or `--game-id` on NVIDIA and the last on AMD. And
  the AMD launcher applies every check of its option parser to a cleanup:
  `--clean` with a sink or source only NVIDIA has (`--enable-sinks=RTSP`,
  `--enable-sources=CSI`), with a preview option and no preview sink, or with
  `--time-limit=0` is refused there and runs on NVIDIA.
- **A forced NVIDIA launch with a stale guard cancels a pending view edit
  before it is refused.** `complete_configuration` cancels the edit for a
  forced launch before anything compares
  `--clean-expected-invalidation-id`, so the launch exits 10 with the saved
  configuration changed. Master does the same. The desktop passes the guard,
  `--force-reconfigure` and `--stitch-frame-time` together.
- **An ordinary NVIDIA launch can be tested without a pipeline.** With a
  private home a launch ends at "Missing native calibration model", after it
  has configured and cleaned its pending generation, in about a second on the
  RTX 4090. `pipeline_clean_only_test` starts nine launches with a private
  home to hold a launch to what master does with a saved game: four end
  there and five at a refusal before it.
- **No non-manual test starts a ROCm Play.** What a valid ROCm launch does
  after its options are parsed is held only by the hardware tests tagged
  `manual`; `launch_config_test` holds what it does when it reads the game,
  and `output_config_test` how it resolves its playback start.
- **Beside a promoted frame selection, a cleanup that owns the pending solve
  reads a frame count that neither its stamp nor the game's canonical key
  records as the baseline's**, and not as the size of the selection's plan. So
  a launch that names the plan's own size is refused there ("Stitching
  calibration frame count changed before cleanup"), and one that names the
  baseline's cleans: with `--stitch-frame-time` it replaces the selection, and
  without it the selection stays. `CleanSelectedFramesTest.h` holds both
  cleaners to that. The review of
  [https://github.com/cjolivier01/HockeyMONStream/pull/666](https://github.com/cjolivier01/HockeyMONStream/pull/666)
  wrote the state by hand and found no code that leaves such a stamp and a
  selection in one game.
- **Eleven tests failed now and then** in the whole suites that ran for
  [https://github.com/cjolivier01/HockeyMONStream/pull/666](https://github.com/cjolivier01/HockeyMONStream/pull/666)
  on monster and on rocky. The counts below are of those suites. On monster:
  - `//scripts:side_by_side_video_test` times out at its 60-second limit in
    every suite, and alone, as on `master`.
  - `hstream_ui_test` lost `test_game_setup` in two suites and
    `test_camera_controls` in one. `test_game_setup` alone fails 4 of 20 runs
    on `master`.
  - `paced_playback_test`, which compares audio and video clocks, failed in
    four suites and passed 3 runs of 3 alone after each.
  - `pipeline_startup_error_test` failed in one suite and passed 10 runs of
    10 alone.
  - `process_diagnostics_test`, which wants a log rotated by a writer thread
    within four seconds, failed in one suite while 23 idle Bazel servers held
    37 GB and the host's swap was full, and passed 3 runs of 3 alone once
    they were shut down.
  - `//scripts:run_stitching_calibration_matrix_test` lost its SIGTERM case
    in one suite, where it read the file its child writes on the signal
    before the file was there, and passed 10 runs of 10 alone.
  - `//scripts:benchmark_detection_test` and `scoreboard_selector_test`,
    which each wait on a deadline, failed in one suite whose driver gave
    Bazel another `PATH`, so that it looked every action up again while the
    tests ran. Both passed in the suites before and after it.

  On rocky, three of those:
  - `paced_playback_test` failed in two of four suites at one commit, in a
    later one while another script ran on the host, and in 1 of 20 runs
    alone on the idle host.
  - `pipeline_startup_error_test` failed in one of those four suites and in
    a later one, and in none of 20 runs alone.
  - `hstream_ui_test` lost a check of `test_pipeline_buttons` in two suites,
    a different check each time, and passed 3 runs of 3 alone.

  And three that only rocky lost:
  - `webrtc_sender_clock_test`, which compares two clocks to a millisecond,
    failed in one suite while another job ran on the host, and passed 10
    runs of 10 alone.
  - `workflow_setup_test` failed in one suite with a `KeyError` in
    `scripts/hstream_workflow/local.py` `collect()`, where two threads of a
    worker pool reap the same child, and passed in the next suite.
  - `workflow_dispatch_test` failed in one suite and fails one run of ten
    alone, in `test_checkout_runs_and_exports_using_installed_controller`,
    where `run --plan` returns 2 with an empty standard error.

  Two more tests of this kind passed in all of those suites and are named
  elsewhere in this document: `stitching_experiment_dialog_test` above, and
  `preview_rtp_gate_test` under [Per-PR gates](#per-pr-gates).

  Five of the eleven have had a cause found and removed since
  ([https://github.com/cjolivier01/HockeyMONStream/pull/719](https://github.com/cjolivier01/HockeyMONStream/pull/719)):
  `paced_playback_test` (a cancellation its mapping wait could miss, and
  timing assumptions of the test itself), `pipeline_startup_error_test` (the
  error was read before the pipeline had put it on its bus),
  `run_stitching_calibration_matrix_test` (a signal that arrived while the
  matrix started its pipeline was not forwarded), `workflow_setup_test` (the
  `collect()` race) and `//scripts:side_by_side_video_test` (FFmpeg 6.1 does
  not end the script's padded audio at `-shortest`, so the script never
  returned on Ubuntu 24.04; for an FFmpeg before 7.1 it ends the padding itself
  now). So has `hstream_ui_test`'s
  loss of `test_game_setup`, a click on a button the window had fenced.
  `paced_playback_test` still loses PCM when every processor is busy for
  longer than its device model's buffer, and runs alone in a suite. The other
  five tests, and the other two cases of `hstream_ui_test`, are as they were.
- **A rotation's rink mask was announced as a calibration.** A playing
  stitcher makes the rink mask of an output a live rotation turned in the
  running graph, and it announced that mask with the records of a launch's
  calibration, with no restart to follow. The window claimed a calibration
  from them: it opened its progress window and waited for a playback restart
  that no runner sends for a rotation, and a Stop from there published
  nothing. With the real window and the NVIDIA runner on the RTX 4090,
  `master` as it was before the window's rule read `publication-offered=0
  published=0` after one turn of the control; the rotation work measured the
  same with the ROCm runner on both Radeons. HockeyMONWeb's supervisor read
  the same records the same way in `stream/interactive.py`: a first turn in a
  run that had not restarted before left the page's dialog at "Restarting
  playback", and a second turn left it open at the ice surface. Each got a
  rule that leaves such records to a rotation of its own
  ([https://github.com/cjolivier01/HockeyMONStream/pull/692](https://github.com/cjolivier01/HockeyMONStream/pull/692),
  [https://github.com/cjolivier01/HockeyMONWeb/pull/252](https://github.com/cjolivier01/HockeyMONWeb/pull/252));
  neither rule was run through a browser session with a GPU. The failure
  analyzer, which the web supervisor runs over the log of a run that ends
  failed, could have none, and took a second turn's start record for a
  calibration in progress. The stitcher now announces nothing of a calibration
  for such a mask: none of the three records and no completion message, for a
  stitcher that has no calibration of its own to complete and stitches a frame
  under a rotation's authorization (`docs/web-preview.md`). A failure of such
  a mask prints the calibration's failure wherever the mask ends, but for two
  returns inside a preparation pass's capture that only the pass guards: on
  NVIDIA an epoch set between a preparation pass's completion and its teardown
  would bring a rotation's mask to them, with no start and no failure record.
  The two rules stay: for a runner built before that, and for the stitching library's
  notice named below, and they can go when neither can reach their reader. The
  analyzer reads no calibration in a run that was turned. The window writes no
  line while such a mask is made, so the operator has the stitcher's lines in
  the runtime log and nothing else for the seconds the picture stands; a
  record of the rotation's own would bring one back and is not built. With
  that stitcher the desktop's hardware case passed
  its four modes on the RTX 4090 and on both Radeons, and two of them on the
  Jetson Orin, on December 24 (`docs/amd-gpu.md`, Rotation during Play). What
  remains: a Stop with publication during the mask is published only when the
  mask ends within the five seconds the NVIDIA application gives the end of
  the stream (`PipelineApplication::stopPipeline`). On the RTX 4090 the mask
  took 7 to 13 s with the game on an NFS home, where that Stop ended the run
  as failed with its working files and manifest retained, and 3 to 4 s with
  the game on local disk, where the same Stop was published. On an NVIDIA GPU
  without room for the rink model, the stitching library's notice that the
  model runs on the CPU is still a `rink-mask started` record inside such a
  mask: the two rules leave it to the rotation, and the analyzer keeps it. And
  the analyzer's report of a rotation mask that fails names the stage
  "calibration", where the start record gave it the rink mask's, beside the
  rink-mask row the window and the supervisor mark failed; a runner that
  crashes during the mask prints no `failed` record and is a failed run to the
  window and to the browser, and a failed mask to neither.
- **`parity-qt-latency-experiment` is a local branch with one commit
  (`6c261f7e7`) and no pull request**, in the checkout `~/src/hstream` on the
  development hosts' shared home. It defers the AMD sink's latency queries
  until its outputs preroll, and was written while the database-only desktop
  run stalled. The stall was the ALSA null device
  ([https://github.com/cjolivier01/HockeyMONStream/pull/669](https://github.com/cjolivier01/HockeyMONStream/pull/669)),
  so nothing waits on it.
- **GStreamer 1.24's VA encoders close a gap between two pictures.** They
  stamp each packet by its count, one frame length after the one before,
  whatever time its picture came with; 1.28's keep the pictures' times. No
  AMD archive had a gap between two pictures until a superseded rotation
  during Play dropped pairs: on the RX 9060 XT's host, which runs 1.24, every
  picture after the dropped pair was one frame early against the sound.
  `VaProgramSink` gives each packet its picture's time on the encoder's own
  scale. [Rotation during Play](amd-gpu.md#rotation-during-play)
- **Four lifecycle cases failed at `master` on an unrotated game.** With
  `hstream-cli-streaming` on the Radeon 780M at `ae015b6d8`,
  `preview_protocol`, `preview_realtime` and `preview_rink_map` stopped where
  they expected the Stitched preview fitted inside Program's size
  (`fitted_preview_size`): the runner sizes its previews by the desktop's
  budget (`NativePreviewSize`), 7102x1874 for a 12348x3258 panorama.
  `seek_camera` stopped answering at its first step. The first and the third
  failed the same way on a rotated game, before they read what was drawn.
  The four were repaired since, the preview cases' sizes and the recording
  that kept `seek_camera` from its camera:
  [the desktop's cases on the shared graph](#the-desktops-cases-on-the-shared-graph).
- **`nona` and `enblend` do not repeat their own pictures.** Two runs of
  `nona` on one host, from one project and the same stills, write the same
  coordinate maps and remapped pictures that differ by one count of 65,535 in
  a quarter of their samples: it rounds with a dither. `enblend` searches its
  seam differently each time, and now and then finds one well away from the
  others. A comparison of two backends can hold a view those tools render to
  its projects and coordinate maps, and to nothing else.
  [Saved-view edits on AMD](amd-gpu.md#saved-view-edits-on-amd)
- **A Stitched-only launch on AMD prints calibration records with nothing
  pending.** Every such launch that was run, with a completed calibration,
  printed `HSTREAM_CALIBRATION stage=calibration status=complete` and
  `playback-restart` `started` and `complete`, where the NVIDIA application
  prints no calibration record. By the code the AMD launcher goes through its
  calibration step for that mode whatever is saved. The desktop was not
  waiting for a calibration and shows nothing.
- **After a Stitched-only Play of an edited view the ice mask is `omitted` on
  AMD and `pending` on NVIDIA.** By the code, the AMD launcher records the
  optional mask it did not make, and on NVIDIA the stitcher's commit leaves
  `pending` and the desktop does not touch a record its runner completed.
  Program made the mask from either.
- **Program after a view edit stopped at the scoreboard on AMD.** A Save that
  changes the output geometry nulls the saved scoreboard corners on both
  backends. The NVIDIA Program then opens the selector. The AMD Program made
  the view and the ice mask and then ended with "AMD scoreboard requires a
  saved polygon; select it before playback", until
  [https://github.com/cjolivier01/HockeyMONStream/pull/681](https://github.com/cjolivier01/HockeyMONStream/pull/681)
  gave it the selector.
- **A run stopped during its playback restart still reports a failure on
  AMD.** The AMD launcher prints `playback-restart status=failed
  message=Playback did not start` for every run that went through its
  calibration step and ends before its first picture, one its operator
  stopped included, and by the code the main window takes that record for a
  failed calibration while one is pending. So on AMD the same Stop
  calibration button ends a run as stopped while it calibrates and as failed
  while its playback restarts. It was not run here. The record a stop gave
  during the calibration itself is gone:
  [Saved-view edits on AMD](amd-gpu.md#saved-view-edits-on-amd).
- **The desktop suite's crop helper gives the crop editor ten seconds**
  (`confirm_projection_crop` in `HStreamWindowTest.cpp`). On an 8K game the
  editor's preview and its Auto estimate took twelve on the RTX 4090's host,
  and the helper opened the editor eight times before one attempt got through.
  The saved-view case drives the editor itself and waits for the estimate.
- **Save Preset and the Stitched controls are disabled for a poll interval**
  right after a game loads and after a save. A plan that edited or saved in
  that interval found the control disabled; the saved-view case waits for it.
  By the code, that is the window's look at the game's admission finding the
  lock held by one of its own readers.
- **The crop editor does not honour the Hugin tool variables.** The
  calibration and Level rink take `pano_modify` and `nona` from
  `HM_PANO_MODIFY` and `HM_NONA`; Adjust crop's own preview takes them from
  the `PATH` (`ProjectionCropDialog.cpp`). On a host with two Hugin releases
  the editor's preview and the calibration it previews for can use different
  ones. The crop it saves is the typed trims.
- **A Save that changes only the ice mask frame retires the scoreboard
  corners too**, on both backends. The window treats a new mask time as it
  treats a new rotation: it logs "stitch rotation saved; invalidated N
  scoreboard/ice-mask artifact(s)" and nulls the saved polygon, though the
  output has not moved. The next Program Play then asks for the scoreboard
  again on NVIDIA. On AMD it stopped at it, as after a view edit, until
  [https://github.com/cjolivier01/HockeyMONStream/pull/681](https://github.com/cjolivier01/HockeyMONStream/pull/681)
  gave it the selector.
- **The pair a timed ice mask is made from is a frame later on AMD.** For one
  second before the recording's end (5,246,457,837,505 ns in both records)
  the NVIDIA pass names 633.8666 s and 633.8332 s in the two cameras' last
  chapters and the AMD pass 633.8833 s and 633.8666 s: one frame later on one
  camera and two on the other. Two seconds before the end and at the
  calibration's reference frame, both cameras are one frame later on AMD. The
  two Radeons' masks are the same bytes; the RTX 4090's differ from them in
  96 to 1,352 of two million pixels.
- **`parseMediaCtlOutput` reads an entity's number before one is set.**
  `src/libs/camera/MediaCtl.cpp` declares its current entity without an
  initializer and tests `currentEntity.id != 0` at the first entity of a
  listing (line 29) and again after the last line (line 62), which is the
  first read for a listing with no entity, as `media-ctl` gives where there
  is no media device. So a listing can come back with an entity nobody
  listed. Nothing uses the answer: its one caller,
  `findI2CBusForVideoDevice`, drops it and returns no bus on every path.
  `auto_focus_main`, the one program that calls that, therefore ends
  `Could not determine i2c bus for /dev/device0` with exit status 2 unless
  it is given `-i`, on either backend. Seen while the camera library got
  its test in unit 10 of the plan, and left: the test does not call it, and
  a change to that source would change NVIDIA's object.
- **`auto_focus_cameras` can return success without a camera.** On a host
  with GStreamer's plugins, no `nvarguscamerasrc` and an `i2cset` that only
  succeeds, OpenCV reports the capture open, no frame comes, the call prints
  `Failed to capture frame.` at 95 seconds and returns `OK` at 100. On the
  same host without an `i2cset` it returns `Could not focus camera` after
  35 seconds. Measured on both backends for unit 10 of the plan, and
  left: whether success is right there is not that unit's to settle, the
  application calls it only for a CSI source, and a change to
  `AutoFocus.cpp` would change NVIDIA's object.

This is revision 6, after six review rounds. Revision 5 changed the base of
the design: AMD does not get a new batch layer written here. It compiles the
one NVIDIA publishes. See [What NVIDIA publishes now](#what-nvidia-publishes-now)
and the [Review record](#review-record).

Three companions hold the detail:

- `docs/gpu-backend-element-contracts.md`: the testable contracts.
- `docs/gpu-backend-batch-contract.md`: every count quoted here about SDK
  names, generated by `scripts/batch_contract_inventory.py`.
- `docs/gpu-backend-provenance.md`: which sources share code with NVIDIA's
  samples, generated by `scripts/sdk_provenance_report.py`.

## What we want

`--config=rocm` builds the same plugins and offers the same features as the CUDA
build. NVIDIA behaviour, performance and features do not change along the way.

Four limits:

- **A feature** is anything reachable from the shipped configs, CLI flags, the
  desktop UI or the web workspace. [Feature ownership](#feature-ownership)
  lists every one with the milestone that delivers it on AMD.
- **Output is equivalent, not bit-identical.** The vendors have different
  decoders, colour converters, inference runtimes and trackers. Each stage gets
  a stated, testable tolerance.
- **No NVIDIA binary is part of an AMD build or loaded into an AMD process**,
  and no HIP handle reaches code built for CUDA. `src/libs/gpu/Runtime.h`
  already states the second half. Source that NVIDIA publishes under
  Apache-2.0 may be compiled for AMD from a pinned copy, as jetson-utils,
  NVIDIA's code under MIT, already is.
- **No file marked `LicenseRef-NvidiaProprietary` is compiled into or shipped
  with an AMD build.** `LICENSING.md` says such files may need an express
  NVIDIA licence.

Revision 4's third limit also kept every SDK header out of AMD builds. It was
written before the facts in the next section were known.

### What NVIDIA publishes now

DeepStream 9.2 is published as source. The repository is
`github.com/NVIDIA/DeepStream`; tag `v9.2.0` is commit
`bbcd9ad3eca558a394318f8a6274e180a1f7bd60` in the checkout the pin was made
from, and its licence file puts source code under Apache-2.0. The `sources`
directory of an
installed 9.2 SDK is the same text: every file compared was byte-identical.
Those were the files the pin holds. For the application's 74 files it is not
so: eight differ between the installed 9.2.0 SDK and that commit, the
installed ones being newer
([found on December 24](gpu-backend-one-application-plan.md#where-the-outline-was-wrong)).
Upstream has moved the tag since: it now names `2a77198174`, a commit of
November 5, 2026, and that SDK's eight files are that commit's text. The pin
is the commit `bbcd9ad3e`, and not the tag
([the plan's record](gpu-backend-one-application-plan.md#december-25-all-the-units-their-merging-and-performance)).

What that contains, for this design:

- **Every SDK header our code includes.** There are 28, counting the SDK
  headers those include. All are Apache-2.0 and identical to the installed
  ones.
- **The batch metadata library** (`nvdsmeta`, 2,071 lines), **its GStreamer
  glue** (`gst-nvdsmeta`, 820) and **the events, queries and messages**
  (`gstnvdshelper`, 1,130 in the four sources used here). None of them touches
  a GPU.
- **The mux and the demux.** This repository already builds both from SDK
  source with its own patches; `hstreamlosslessmux` is that mux.
- The sample applications and sample plugins that some of our files descend
  from, and `gst-nvvideoconvert`, `gst-nvinfer` and `gst-nvtracker`.

What it does not contain:

- The surface library: `NvBufSurfaceCreate`, `NvBufSurfTransform` and the rest
  of `libnvbufsurface` and `libnvbufsurftransform`.
- The buffer pool behind `gst_nvds_buffer_pool_new`. The repository has a
  directory called `gst-nvbufferpool`; it is a different, older pool.
- Decoders, encoders and display sinks.

By function, from the inventory: portable code calls 41 SDK functions. 33 are
defined in the published sources. Eight are not: two Jetson EGL mappers, which
are compiled only on ARM, and six that AMD has to provide:

| Function | Uses in portable code |
| --- | ---: |
| `gst_nvds_buffer_pool_new` | 4 |
| `NvBufSurfaceDestroy` | 3 |
| `NvBufSurfaceCreate` | 2 |
| `NvBufSurfaceCopy` | 2 |
| `NvBufSurfTransform` | 1 |
| `NvBufSurfTransformSetSessionParams` | 1 |

The types, macros and enumerators, 87 names, come from the headers.

Three limits on that count. It is a search of text; what proves the list is the
AMD link, which fails on a missing function. It is for x86-64: on ARM a macro
in `gst-nvcommon.h` also calls `NvBufSurfaceGetDeviceInfo`, and AMD on ARM is
not a target. And it is the portable tier's list. The application files that
route 1 of [Decision 4](#4-the-application-layer-one-application-or-two) adds
call more of the SDK: 60 calls to 37 functions in their 196 files, none of
them to a closed function in a file AMD would compile
([the count](gpu-backend-one-application-plan.md#where-the-outline-was-wrong)).

**This was tried before it was written down.** On `rocky`, which has an AMD GPU,
ROCm 10.2, GCC 15 and no NVIDIA SDK:

- 24 source files of the pinned commit, 9,844 lines, were compiled as
  published: the metadata library, its glue, the helpers and the mux. One
  line of one header was changed, a forward declaration of CUDA's stream
  type. The mux got the same patches and symbol renames the NVIDIA build
  gives it.
- A 101-line stand-in implemented `NvBufSurfaceCreate` and `Destroy` on HIP.
- `HStreamLosslessMuxInputsTest.cpp`, unmodified, passed all 21 of its cases
  against that build: unequal inputs, three formats, restarts, cancellation.
  A small test-only element stood where the test names `nvvideoconvert`.
- Five first-party sources that use the metadata API compiled unchanged
  against those headers, `PreviewOverlayMeta.cpp` with its 40 uses among them.

The following milestone 2 changes are on master:

- The metadata library, glue and helpers build under Bazel from the pinned
  files, into one shared library. The pinned files equal what DeepStream 9.2
  installs on ripper, file for file.
- One behaviour test of what first-party code relies on passes against
  NVIDIA's own binaries, DeepStream 9.2 on x86 and 9.1.1 on the Jetson, which
  has had 9.2.0 since December 2, 2026, and against the pinned build on both
  AMD hosts.
- The mux and the demux build from the pin with the shared patches, and the
  repository's four mux and demux tests pass on AMD. The NVIDIA CLI is the
  same file, byte for byte, before and after.
- The six functions are written on HIP. A second test records what NVIDIA's
  closed surface library and pool do, on an RTX 3060 Ti, and holds the HIP
  versions to it on a Radeon 780M and an RX 9060 XT: plane layouts for six
  formats at ten sizes, the pool's format for 37 combinations of caps and
  colorimetry, which entries a copy takes, and a scale with source and
  destination rectangles. For everything a first-party element uses, the two
  backends print the same.

So on AMD the plugins can keep every SDK name they use. What is written here is
the six functions above.

### The fourth limit, and what the provenance measure says

The tag is what a build can check, so the tag is what the plan enforces. It
was applied by hand and does not track where code came from. The report
measures overlap by runs of ten code tokens, with comments removed, so that
reformatting does not hide it.

- 62 source files carry the tag, 19,248 lines, and four config files and a
  Makefile.
- 13 of the 62 have at least 99.5% of their runs in one file DeepStream 9.2
  ships. 52 share more than half their runs with one. Over all 62, 52% of
  their distinct runs occur somewhere in the 9.2 sources.
- The two largest are the exception by size. 23% of the runs of
  `deepstream_source_bin.cpp` (5,694 lines) are in the sample's file, and that
  is 90% of the sample's. For `deepstream_sink_bin.cpp` (2,446) it is 27% and
  80%.
- Untagged files overlap too. `deepstream_app.cpp` had no notice and shares
  53% of its runs with the sample; since
  [unit 6](gpu-backend-one-application-plan.md#unit-6-the-three-application-sources)
  it is built on the sample's file and says so. In the videoprep base,
  `hmcustomlib_factory.hpp` shares 80% with the video template's header,
  `hmcustomlib_base.hpp` 58% and `CustomAlgorithmBase.cpp` 45%.

Those are the numbers of December 24, 2026, which the plan was made from.
Since December 25 the 13 and the version header are the pinned commit's own
files and carry its Apache-2.0 notice
([unit 2](gpu-backend-one-application-plan.md#unit-2-replace-the-thirteen-and-the-version-header)).
48 source files carried the tag then, 18,497 lines, with the four config
files and the Makefile. In the report regenerated with that unit none of the
48 has 99.5% of its runs in one file of 9.2, 39 share more than half, and
50% of their distinct runs occur somewhere in the 9.2 sources.
[Unit 3](gpu-backend-one-application-plan.md#unit-3-rebuild-the-models-headers)
took the tag off sixteen headers the same day: each is built on a file of
the pinned 9.2 commit and opens with that file's notice,
`deepstream_dsfieldmask.h` on the sample header its first version was with
other names and this project's bins added. 32 source files carried
the tag then, 16,159 lines, with the four config files and the Makefile. In
the report regenerated with that unit, 27 of the 32 share more than half
their runs with one file of 9.2, and 51% of their distinct runs occur
somewhere in the 9.2 sources.
[Unit 4](gpu-backend-one-application-plan.md#unit-4-rebuild-the-parsers)
rebuilt nineteen configuration parsers on their 9.2 files the same day,
fifteen of them tagged.
[Unit 5](gpu-backend-one-application-plan.md#unit-5-rebuild-the-helpers-and-small-bins)
took the tag off fourteen sources the same day: thirteen are built on their
9.2 files and open with those files' notice, and `WebRtcSignaling.cpp`
carries none. With unit 5 alone 18 source files carried the tag, 12,635
lines, and in the report regenerated with it 15 of the 18 share more than
half their runs with one file of 9.2, and 47% of their distinct runs occur
somewhere in the 9.2 sources. With both units 3 source files carry the tag
now, 8,639 lines, with the four config files and the Makefile: the bins of
the sources and of the sinks, and the field mask's plugin. In the report
regenerated from the two together, none of the 3 shares more than half its
runs with one file of 9.2, and 26% of their distinct runs occur somewhere in
the 9.2 sources.
[Unit 7](gpu-backend-one-application-plan.md#unit-7-the-structural-files)
rebuilt two of the four config files the same day and removed the Makefile:
the two that still carry the tag are the dewarper's sample configs. The
report measures sources and does not change with it.

What the measure is, and is not. It compares sets of runs with string contents
emptied, so a full share is not "the same file": two of the 13 differ from
upstream in the order of their includes. A comparison of tokens with string
contents kept shows the other eleven equal to their 9.2 files. A high share is overlap consistent
with copying or common ancestry. It says nothing about the rest of a file:
not who wrote it, and not which release it came from. The repository's
history says the second. On master the application enters as one squash
commit, `8c1fdf27d`, with the files already changed. The 1,609 commits behind
it are kept as `refs/pull/2/head`, and they show each file's first version
([the history](gpu-backend-one-application-plan.md#the-files)). A clone does
not fetch that ref. Since December 24, 2026 the annotated tag
`history/pre-squash-pull-2` names its last commit, `0e383deeb`, so the
history is kept in the repository.

The tagged files carry NVIDIA's proprietary notice. Their baseline is
DeepStream 7.1.0, and the history establishes it. Commit `eb711b13f` of
December 20, 2024 adds the deepstream-app sample and commit `c84a55097` of
February 28, 2025 adds 64 files of the common application sources. Of the 70
application files the plan measures, 45 were 7.1.0's files byte for byte when
first committed. `deepstream_app_version.h` among them still was on
December 24, 2026, and 58 of the 62 files tagged then had the copyright
years of their closest file in 7.1. In 7.1
`deepstream-app`, the common application sources and `gst-dsexample` were
proprietary. Every file the tagged files are compared with is Apache-2.0
today: all 144 C, C++ and CUDA files under `sources/apps`, and every sample
plugin. Whether the files here may be relabelled or rebuilt on that basis is
the owner's decision, not this document's.

The current AMD build follows these source-permission rules.

- The AMD build uses no tagged file and takes no code out of one.
- An untagged file the report lists is audited before the AMD build compiles
  it: its closest sample, that sample's licence today, and the licence the
  sample carried in the release the code was taken from, which is established
  by hand. Each file ends as one of: kept, with the notice it should carry;
  held out of the AMD build; or replaced.
- `docs/gpu-backend-provenance-audit.md` is that audit, against the sources
  of four releases. The samples were relicensed at 9.1: before it the video
  template and the dewarper were MIT, and `deepstream-app` and `gst-dsexample`
  were proprietary. The original ROCm build named two listed files, neither of
  which descends from a sample. The owner accepted 7.1 and 8.0 as provenance
  for the ten untagged files derived from the MIT templates and dewarper.
  They may be compiled for AMD with the bundled upstream notice.
  `gstplaytracker.cpp`
  descends from `gst-dsexample` and is held out, which costs nothing: the
  graph makes `vpplaytracker`, not that element. One macro and three
  functions of `pipeline_utils.cpp` are replaced. The tagged files' baseline
  is 7.1.0, by the history above. It was read; nothing older was.
- The same rule applies whenever a later milestone admits a file to the AMD
  build, not only to the first set.

Keeping separate launchers let milestone 7 proceed under these permissions.
Sharing the NVIDIA application required a separate decision, which the owner
made on December 24, 2026.
[Application routes](#4-the-application-layer-one-application-or-two) · [Source permissions](#open-questions-for-the-owner)

## Where we are

The counts below describe the original design baseline. The [December status](#current-status) records subsequent merges.

Measured on master at `cd0633469` against DeepStream 9.2. Lines are `wc -l`
over C, C++ and CUDA sources and headers, tests excluded.

| | NVIDIA at the design baseline | AMD at the design baseline |
| --- | --- | --- |
| Application | `PipelineApp.cpp` (10,555 lines), `configurator.cpp` (10,580), `deepstream_app.cpp` (2,990), plus `apps-common` | `AmdPipelineApp.cpp` (886) over first-party source, sink and config libraries |
| Graph | One streaming GStreamer pipeline with tees, preview routes, WebRTC and calibration graphs | A loop that pushes one stereo pair at a time through six thin elements (`gst-amd-program`, 861 lines) |
| Our plugins | `gst-videoprep` (14,020), `gst-dsxvideoconvert` (2,630), `gst-playtracker` (1,998), `gst-player-analytics` (1,487), `gst-fieldmask` (973), `gst-rink-map` (507) | `hmamdstitch`, `hmamdinfer`, `hmrinkfilter`, `hmobjecttrack`, `hmcameratrack`, `hmamdcrop` |
| Kernels | CUDA-only: `cudaHighBitStitch.cu`, `cudaPlayCropper.cu`, `ScoreboardCuda.cu`, `cudaDrawText.cu`, `PreviewTexture.cu` | Nine `gpu_library` targets already build for both |

The AMD port began on 2026-10-23, after telemetry, Camera Experiments,
analytics, Highlights and WebRTC already existed on NVIDIA. Features added since
(tiled inference, hockey roles, scoreboard camera) landed on both. So the gap is
a backlog that was never ported, sitting behind a second application that
rejects it in `AmdProgramAdmission`. What would close it structurally is having
the feature code compile for both backends instead of being written twice.

The legacy AMD application measured the following on [the reference run](reference-run.md):
**5.28 frames per second** on ripper's RX 9060 XT. Three runs gave 5.284,
5.271 and 5.285. Memory peaked at 6,308 MiB of the card's 8 GB, 5,550 MiB
above its idle reading. The GPU was about a
third busy when sampled, which suggests the one-pair loop is the limit and not
the GPU. Two of the application's threads are busy for the whole run, and a
run that follows a build on the host measures slower, which points the same
way. No stage timing has established it. The 16.3 fps in
`docs/amd-gpu.md` came from 120 frames of another recording.

How the application divides under the fourth limit:

| Directory | Free of tagged files | Includes a tagged header | Tagged |
| --- | ---: | ---: | ---: |
| `src/apps/apps-common` | 10,078 | 2,722 | 17,338 |
| `src/apps/hstream-cli` | 7,336 | 27,631 | 1,143 |

Tests are left out. Of the 10,078 lines, 365 stay NVIDIA-only for another
reason: the tiled-inference probe and the check of NVIDIA's preprocessing
library, which exist because `nvinfer` is closed.
"Includes a tagged header" is 18 files that are untagged but cannot be compiled
for AMD as they are, because they include a tagged header directly or through
another header. `PipelineApp.cpp`, `configurator.cpp` and `deepstream_app.cpp`
are 24,125 of those lines. No plugin element and no library is in that state.

The DeepStream names that code uses:

| Tier | Files | Distinct SDK names | Uses |
| --- | ---: | ---: | ---: |
| Portable: must compile for both backends | 76 | 128 (38 types, 41 functions, 10 macros, 39 enumerators) | 878 |
| Includes a tagged header | 10 | 70 | 222 |
| NVIDIA-tagged | 17 | 50 | 126 |
| NVIDIA's side of a seam, and SDK-driving directories | 9 | 133 | 291 |
| Unbuilt sources | 7 | 73 | 180 |
| Tests, fixtures, benchmarks | 48 | 81 | 838 |

The inventory is a lexical census of the sources, not a build. Which files are
targets, and which rules list them, it takes from `bazel query`: `unbuilt`
means the file is no target, and a test is a file whose path says so or one
that only test rules list. It is reproducible and matches independent
recounts; milestone 1b's target tags are what the build itself will enforce.

Other measured facts the design depends on:

- 20 casts to `NvBufSurface*` outside tests. `memory:NVMM` is in 93 string
  literals, 52 of them outside tests.
- NPP: two functions (`nppiResize_8u_C4R_Ctx`, `nppiWarpAffineBack_8u_C4R_Ctx`).
  TensorRT outside the nvinfer parser: five files.
- 30 files outside `deepstream_config.h` name an NVIDIA element inside a string
  literal, 14 of them as the whole literal and the rest inside a longer one
  such as a launch string. Highlights, Camera Experiments and
  `WebPreviewTarget` are among them.

## Decisions

### 1. The same batch types on both backends, from NVIDIA's published sources

**On NVIDIA nothing changes.** Plugins include the installed SDK's headers and
link its libraries, as today.

**On AMD the same source files include the same headers**, from a copy of
the pinned commit, and link one first-party shared library,
`libhstream_dsbase_9_2_0.so`, in place of the SDK's five. Portable targets
depend on one name, `//src/libs/dsbase:deepstream`, which is that library on
AMD and the installed SDK on NVIDIA. The library is:

| Part | From | Size |
| --- | --- | --- |
| Batch metadata: pools, add, remove, copy, lock, the user-metadata registry | The pin: `nvdsmeta` | 2,071 lines |
| `GstMeta` glue and latency timestamps | The pin: `gst-nvdsmeta` | 820 |
| Stream events, batch queries, messages, the memory-type and interpolation enums | The pin: four sources of `gstnvdshelper` | 1,130 |
| `NvBufSurfaceCreate`, `Destroy`, `Copy` | Written here, on HIP | New |
| `NvBufSurfTransform`, `NvBufSurfTransformSetSessionParams` | Written here, on HIP kernels | New |
| `NvBufSurfTransformGetSessionParams` | Written here. No product code calls it; the behaviour suite does, to show on both backends that session parameters are per thread | New |
| `gst_nvds_buffer_pool_new` and its allocator | Written here | New |

No source file in the portable tier is edited for this. There is no alias
layer, no rename of the 878 uses and no migration script. A new SDK call in
portable code either resolves in that library or fails the AMD link, which is
the check wanted. Each target is admitted to the AMD build on that evidence:
it links against the base library with nothing undefined.

What the names mean on AMD, where the name says NVIDIA:

- `NvBufSurface` is the batch descriptor, with `dataPtr` pointing at HIP
  device memory.
- `NVBUF_MEM_DEFAULT` and `NVBUF_MEM_CUDA_DEVICE` both mean device memory of
  the process's GPU runtime, and a surface created with either reports the
  second, as the SDK's does. Every other memory type is refused by
  `NvBufSurfaceCreate` until a caller needs it.
- `memory:NVMM` stays the caps feature for a buffer whose memory is an
  `NvBufSurface`, and `nvbuf-memory-type` keeps its property values. Shared
  configuration then means the same thing on both backends.
- A surface's colour format is the one the SDK would give it. The pool's
  choice was recorded from the SDK for each caps format and colorimetry, and
  the AMD pool makes the same one. That includes its limits: packed 10-bit RGB
  gets the 709 name whatever the caps say, and the mux drops colorimetry from
  its caps. So an enumerator does not carry all the colour information on
  either backend. [Risks](#risks-and-known-limits) says where the rest has to
  come from.
- The SDK version macros say 9.2. `ApplicationPayload.h` enables the field-mask
  payload, the camera arena and the telemetry mask checkpoint from that
  version, so on AMD they are enabled without touching the code.

**The pin.** 72 files of the pinned commit are copied into
`third_party/deepstream/`, unmodified and under their upstream paths: 24
sources and 48 headers, 32 of them the SDK's public ones. That is 22,364
lines, all Apache-2.0. The first PR brings the 43 that the metadata library,
the glue and the helpers need; the mux and demux bring theirs. With them go
NVIDIA's licence file and a manifest: the upstream repository, the commit, a
SHA-256 for every file, and everything the build changes on a copy: each
compile definition, each patch with its hash and what it applies to, and the
notice a changed copy carries. A script copies the files from a checkout at
that commit; a test checks the tree against the manifest without one, rejects
a file the manifest does not list, and checks each file's licence line.

The build has no patch list of its own. One step runs the same script, which
copies the pinned mux, reads the patches from the manifest, applies each with
no fuzz and only if it has the recorded hash, and marks the copies it
changed. A test then compares the copies the build made with what the
manifest's patches make of the pinned files, byte for byte, so a build step
that did anything else to them fails. Definitions cannot be driven that way,
because one of them has to reach every target that includes the headers. For
those a check reads the build files, as syntax and not as text: the pin's,
the `.bzl` files of this repository that it loads, and the installed SDK's.
A definition is written only in a named list, assigned once at the top of a
file and used in one of two ways, and compiler options are a short closed
list. A list changed or used otherwise, a definition flag or forced include
written out, a patch named inside a command, a load of anything else, or a
load that renames what it loads fails it. That
check catches drift between the lists and the manifest; it does not read what
a rule's command does, which is what the comparison of the copies is for. A
further test breaks a small pin in each way the check, the apply step and the
comparison must refuse, and expects each to be named.

They are copied, not fetched at build time. A cold build of this repository
already needs the network, so that is not the reason. The reasons are that the
pin check and the licence scan then run offline on any host, that a re-pin and
every patch's context are reviewable diffs, and that nothing here breaks if a
young upstream repository moves. The tree already carries NVIDIA files under
Apache-2.0 in `gst-dsxvideoconvert`.

The files in the tree stay as published. A change the AMD build needs is made
by the build and named in the manifest. The complete list:

- `nvbufsurftransform.h` forward-declares CUDA's stream type. A compile
  definition makes that declaration name HIP's type, so that it agrees with
  `gpu/Runtime.h`'s mapping.
- The mux's header includes CUDA's runtime header and one of its sources
  includes NPP, and the mux uses neither: its one CUDA call is behind a
  definition no build here sets. A patch for the pin's copy removes both
  includes. It is a second patch list, for AMD only: applied to NVIDIA's copy
  it would move lines and change its objects.
- The mux and demux patches this repository already carries, unchanged, with
  the same symbol renames. Every patch applies with no fuzz, or the build
  fails.

What Apache-2.0 asks of this repository and of the AMD package, and how it is
met:

- The licence text travels with the files and with the package.
- Notices are kept: the copies in the tree are unmodified, and a patch touches
  no notice.
- A changed file says so. No file in the tree is changed; each patch states
  at its head what it changes and why; and a copy the build has patched
  carries a notice in its first line. The notice's text is in the manifest,
  and the step that applies the patches writes it on the line that opens the
  file's licence comment, so that no line number moves. A file whose first
  line is anything but the comment's start fails the build. The NVIDIA recipe
  is the same step: both builds patch through one macro.
- Each package carries a notice for what it contains. The AMD package names
  the repository, the commit, the files compiled, and the patches and
  definitions applied. The NVIDIA package names the installed SDK's version,
  whose sources its mux and demux are built from, and the patches applied to
  them; it does not describe the pin.
- Upstream has no NOTICE file at this tag. A re-pin checks again, and the
  pin's README lists that with the other steps of a re-pin.
- `LICENSING.md` gains an entry for the pin, apart from the installed SDK,
  which stays a separately obtained dependency.

The NVIDIA build keeps taking the mux from the installed SDK's sources, which
match the installed binaries on that host. The Jetson had DeepStream 9.1.1
when this was written and has had 9.2.0 since December 2, 2026. The headers and
the mux sources do not differ between 9.1.1 and 9.2 in any way the portable
sources can see: of the 32 pinned public headers, 31 were identical on the
Jetson and `nvds_version.h` differed only in its version numbers, and the mux
and demux sources were identical.

**One shared library, and only one.** The glue registers the `GstMeta` that
carries batch metadata once, under one type name and one quark, and the
helpers register their enum types by name. A second copy of that code in one
process gets no type and a zero quark. Plugins are separate `.so` files that
link first-party code statically, so a static library would give each plugin
its own copy. `DecodedFrameSequenceMeta.cpp` already works around exactly
that.

- Its sources are private to it, and it exports the SDK's families of names
  and its own `hm_dsbase_*`, and nothing else. Those are four: two counts of
  what steady playback must not do, the number of surfaces allocated, and a
  hook with which a test has one allocation refused. A test fails if
  any other object defines one of its
  symbols: plugin, application or test, static symbols included, because a
  stray static copy in an executable would shadow the library for every
  plugin.
- It has its own SONAME and never one of the SDK's, so the loader cannot
  substitute NVIDIA's binary on a host with both SDKs. The SONAME carries the
  pinned version, so a plugin built against another pin fails to load instead
  of running against the wrong structures.
- The fence runs both ways. The pin and the base library are incompatible with
  every configuration but ROCm's, and the NVIDIA application fails startup if
  the base library is mapped into it.
- The CLI stages plugins as symlinks, which breaks their `$ORIGIN` RUNPATH,
  and `gst-plugin-scanner` blacklists what it cannot load. The library's
  directory goes on `LD_LIBRARY_PATH` before the registry scan, through the
  helper milestone 1 added.
- The AMD application fails startup if an object from an NVIDIA SDK directory
  is mapped into the process. See section 10 of the contracts.

What the six functions must do is sections 2 and 3 of the contracts document.
They are checked against NVIDIA's closed library by one suite run on both
backends. Where the SDK's behaviour could be observed it was recorded first and
then matched, down to the padding of a row.

### 2. AMD memory model

Two kinds of video memory on AMD:

- **VA surfaces as linear DMA-BUF** at the edges: from the decoder, to the
  encoder and the display.
- **HIP device memory** in between, described by `NvBufSurface` and allocated
  by the first-party `NvBufSurfaceCreate`. `gst_buffer_map` returns the
  descriptor, as it does on NVIDIA. A batch is N independent entries that may
  differ in size; consumers read pitch and plane layout from each entry.

`hipFree` waits for the whole device, so the graph does not allocate or free
device memory per frame. Three things follow, each with a counter that
steady-state playback must leave at zero:

- HIP memory is pooled, and a consumer that shares a pooled buffer's memory
  pins the buffer with `GstParentBufferMeta`, or GStreamer's pool discards it.
- Copying a buffer does not copy device memory by accident. The first-party
  allocator copies a descriptor, as the SDK's does.
- VA imports are kept. Every importer uses one library facility that keeps one
  import per pooled VA surface, stored on the surface's `GstMemory` and
  destroyed with it. `AmdVideoStages`, `RinkMapHip` and `CameraImages` are on
  it, and its cases pass on two drivers. `runtime.amd.va_import` names how a
  process imports; `per-use`, an import for each use, freed after it, is what
  they did before and what a driver that fails the cases falls back to. The
  contracts document has its rules, its cases, how a stale mapping is detected
  and the fallback.

**The converter imports, not the batcher.** The VA frame is imported inside the
element that consumes it. That element is the converter at the decode
position, in front of the mux. The mux only gathers descriptors, on both
backends. Source taps for the Source preview channels sit before the
converter, on VA surfaces, as NVIDIA's sit on decoder surfaces; they never pin
a HIP pool.

**Bounds.** Every pool has a maximum that comes from configuration, never from
a compiled-in default. The contracts document lists each pool with the key
that bounds it. Three do not meet that today. The VA pool behind each reader's
`vapostproc` is unbounded, because its allocation query ends at the reader's
own `appsink`. The converter's bound of four is compiled into the element. And
videoprep's extra-buffer count defaults to a compiled four, for the variants
that have an output pool; the play tracker runs in place and has none.

**Lifecycles.** Stop, seek and abort are three sequences, not one. Stop drains
and loses nothing. Seek drops work in flight and keeps workers, pools and
compiled models. Abort cancels and lets storage come back later. Two
constraints hold in all three: wake a waiter before joining its thread, and
complete GPU work on a buffer before releasing the last reference to it.

**Memory headroom is thin on ripper's validation card.** Both AMD hosts run
the AMD hardware tests; of their two GPUs, ripper's RX 9060 XT has
8 GB. At the design baseline the path peaked at 6,308 MiB on the reference
run with one archive; on December 22 the shared graph peaked at 6,777 MiB of
the card's 8,144 ([the measurement](#the-desktops-cases-on-the-shared-graph)).
AMD is qualified there with the buffer counts the low-memory profile selects.
Today's AMD CLI reads the profile for the desktop preview's byte cap alone,
so the harness sets those counts itself until the application does.

### 3. AMD elements at the positions NVIDIA's closed elements occupy

Our plugins become single-source. NVIDIA's closed elements cannot be built for
AMD, so AMD gets first-party elements in the same graph positions. The mux and
demux are not closed, and AMD builds them.

| Position | NVIDIA | AMD |
| --- | --- | --- |
| Decode | `nvv4l2decoder`, in the source bin | `vah264dec`/`vah265dec` + `vapostproc` from the private VA build, inside `VaStereoVideo` as today, feeding one `appsrc` per camera |
| Convert / scale | `nvvideoconvert`, or `dsxvideoconvert` | `dsxvideoconvert` with a HIP/VA backend, in two modes |
| Batch | `hstreamlosslessmux`: the SDK's mux source with our patches | The same source and the same patches, from the pin |
| Unbatch | `hstreambatchdemux`: the SDK's demux source with our patch; SDK `nvstreamdemux` in one place | The same source and patch, from the pin, where a graph has one |
| Inference | `nvinfer`, with ROI tiling | `hminfer`: the same inference YAML through `ProgramDetectorSettings`, `HipDetector`, object metadata out; tiles are its batch-two mode |
| Tracker | `nvtracker` (NvDCF) | `hmtracker`: `tracking/NativeTracker` |
| Encode and mux | `nvv4l2h264enc`, `nvv4l2h265enc`, in the sink bin | `VaProgramSink` as today, behind a first-party handoff sink and a bridge at the end of each output branch |
| Preview sink | `hmgpupreviewsink` over GLX and CUDA/GL interop | The same element over EGL: HIP renders into a VA surface, NV12 or P010, which becomes an `EGLImage`; a GL fence orders the read before the surface returns to its pool |

So the graph that changes on AMD is the middle: convert, batch, stitch, infer,
mask, track, policy, crop. Decode and encode keep the first-party owners that
are already qualified, at both ends, behind `appsrc` and a bridge.

**The batcher is no longer a new element.** Revision 4 specified a first-party
AMD aggregator and where it would differ from the SDK's mux. With the mux built
from the same source, AMD batching is NVIDIA batching: the same frame fields,
the same events, the same carried input metadata. The repository's mux tests
run on both backends.

**The converter.** `dsxvideoconvert` carries an NVIDIA copyright under
Apache-2.0, already has a backend seam and is already a selectable converter.

- On NVIDIA it keeps calling its backend class, unchanged.
- VA to HIP, at the decode position, is new element code: pad templates, caps
  handling and pools are NVMM-or-raw today.
- HIP to HIP, inside the graph, goes through `NvBufSurfTransform`. The NVIDIA
  backend's surface-to-surface code is written against that function, so
  milestone 4 decides whether the AMD backend shares it, by what that code
  needs beyond the function.
- HIP to VA is a library conversion, not an element mode. Its only callers are
  the sink bridge and the preview sink, and each must write into a surface the
  sink's own pool handed out, on the sink's own thread. Section 8 of the
  contracts says why.
- It is a product path on Jetson, where it handles packed 10-bit input. Its
  PRs need a Jetson hardware run with a 10-bit source.

**The source side** keeps `VaStereoVideo`, which yields exact pairs with a
sequence number. The contracts document states what it guarantees to the
graph, what each buffer carries, and defines seek by what holds afterwards. At
a seek AMD does what NVIDIA does: the mux and the elements in front of it are
replaced, and the application sends flush-stop and the tracker's stream events
downstream itself. How the mux behaves under a flush is then not relied on, on
either backend.

**Inference and tracking** must reproduce two SDK behaviours. `hminfer` orders
serialized events with buffers, as `nvinfer` does; seek recovery relies on it.
`hmtracker` resets a stream's history on the pad-deleted and pad-added events
the application sends at seek. Both write the SDK's object metadata through the
SDK's own functions. Tiling is simpler on AMD: `hminfer` submits both tiles as
one tensor and merges them with the shared `detection::MergeTileProposals`.
The region objects and the merge probe in `TiledInference.cpp` exist because
`nvinfer` is closed, and stay NVIDIA-only.

Everything else in the graph is ours and builds from one source: `hmstitcher`,
`vpplaytracker`, `playcropper`, `hmplayeranalytics`, `hmrinkmap`,
`hmpreviewisolation`. Factory names are the same on both backends, as
`hmrinkmap` already is. `RuntimePropertyAllowlist.h` and the Pipeline tab key
on first-party instance names and are unaffected.

The field mask is the exception while its element shell is tagged. Only the
shell is: `gstdsfieldmask.cpp`. The library under it, `dsfieldmask_lib`, is
not, and it does more than prune detections. It attaches the payload from
which `vpplaytracker` takes its arena and telemetry its geometry, checks the
mask's generation, and creates the mask. So NVIDIA keeps `dsfieldmask`, and
AMD gets a first-party shell over the same library. An element over
`ProgramRinkFilter` alone would leave the play tracker with the whole frame
for an arena, which today's AMD path does not do.

Each single-source element replaces its AMD twin when it is qualified in the
streaming graph: `hmstitcher` for `hmamdstitch`, `vpplaytracker` for
`hmcameratrack`, `playcropper` for `hmamdcrop`. `hminfer` and `hmtracker` are
`hmamdinfer` and `hmobjecttrack` rehoused onto the SDK's metadata, and the
field-mask shell replaces `hmrinkfilter`. The old factories and
`hstreamamdprogram` are deleted together, at milestone 12.

### 4. The application layer: one application or two

With Decision 1, every element on AMD speaks what the NVIDIA application
already speaks: the same surfaces, the same batch metadata, the same events.
What still separates the two applications is which files may be compiled for
AMD. The NVIDIA application is sample-derived at its base: the source bin, the
sink bin, the config model and `AppCtx` are tagged files, and 30,353 more
lines of application code include them.

**Route 1: one application.** The NVIDIA application also builds for AMD.
Option parsing, runtime commands, preview routes, telemetry's application
half, calibration staging and jobs are then the same code on both backends. It
is not a table of element names. AMD's decode stays inside `VaStereoVideo`
behind `appsrc`, and its encode inside `VaProgramSink` behind a bridge; neither
is an element the application could name. The application is written against
its source bin: `PipelineApp.cpp` makes 32 calls to 16 of its functions and
names `multi_src_bin` 41 times. So route 1 cuts seams in it, each with an
NVIDIA and an AMD side: sources with their playlist barrier, pause accounting
and seek; audio branches; sinks and encoders; model preparation; preview and
process initialisation; the detector's and tracker's configuration. A feature
then reaches AMD when its elements and its seam do. It needs the tagged files,
or rebuilt replacements, in the AMD build, which is what question 1 asks of
the owner.

**Route 2: two applications.** The AMD application stays separate and grows.
Feature logic moves out of `PipelineApp.cpp` into first-party libraries both
applications call. It needs no decision. It costs more, and two graph builders
can drift.

**Route 1 is followed from December 24, 2026.** On that day the owner was
shown [question 1](#open-questions-for-the-owner) with the two routes side by
side and what each needs from him. The question asks whether the tagged
files may be replaced by, or rebuilt on, the Apache-2.0 files of DeepStream
9.2 and then compiled for AMD, and says that yes means route 1. Beside route
1 he was shown what it needs from him: "Your decision, including code that
is in neither the 9.2 file nor identifiably ours". He answered "one
application", and then "i want one application". Those two sentences are the
whole record. This document takes them as the choice of route 1, which is
yes to the question as it was asked. It does not read into them what they
cover of code that is in no release and not identifiably written here.

That code was the first of ten things the plan then left to him. The same
day he was shown the ten, with a recommendation beside some of them, and
answered "do what you think should be done", and then "do what you think
should be done wrt 1-10". So the ten choices are the plan's own, made on
that word, and nothing more is read into it:
[the ten choices](gpu-backend-one-application-plan.md#the-ten-choices-and-how-they-were-made)
gives each with its reason. The units proceed on the reading that the
residue is his. Each lists its own such lines in its description, by file
and line, and he merges each unit himself. Each choice is his to overrule.

That paragraph is a record of December 24 and stays as it was written. On
December 25, 2026 he gave a direction for the whole plan
([the plan's record](gpu-backend-one-application-plan.md#december-25-all-the-units-their-merging-and-performance)).
Where the paragraph has him merge each unit himself, a unit's pull request
is now merged once its review rounds are complete: its residue list stays
in its description, where he can read it, and the reading stays his to
overrule at any unit.

**Every milestone merged up to that day followed route 2,** which needed no
decision: the AMD launcher `src/apps/hstream-cli/AmdPipelineApp.cpp` with its
default runner, and the shared graph of
`src/libs/program/StreamingProgram.cpp`. Both ship until the one application
does what they do. Milestones 2 to 6
build the base library, the portable libraries and plugins, the AMD elements
and the streaming graph, and test that graph in a harness that is not an
application. Both routes keep the first-party source and sink owners, so both
use all of it. What milestones 5 and 6 write to drive the graph, the source
pump, the seek driver and the configuration of each element, is written as
libraries, not as harness code, so that the application of either route calls
it and no third implementation is qualified.

#### Route 1, the plan

[`docs/gpu-backend-one-application-plan.md`](gpu-backend-one-application-plan.md)
is the plan, written from the code on December 24. It replaces the outline
this section held, and says where that outline was wrong. In short:

- **Files.** Of the 67 tagged files, 14 are replaced by upstream's text, 45
  are rebuilt on their 9.2 counterparts and 8 need neither: the source bin
  and the sink bin stay NVIDIA's side of a seam. Eight untagged files of the
  application get the same treatment as a rebuilt one. A replacement is
  checked on its own: the file keeps its name and its language, its content
  equals the pinned file by hash, and for a source its NVIDIA object is equal
  by `cmp` when base and head are compiled with `__LINE__` fixed for that
  file. A rebuilt file keeps its content and gets its base's notice. Its
  residue is the text that came with the file's first commit and that no
  release has. It is measured against four releases and the 1,609 commits
  behind master's squash commit. By the plan's tables, which are of
  `a565d5625`, against the pinned commit's `src/` and by runs alone, it is
  356 lines in 17 of the 51 files to rebuild, 290 of them in
  `deepstream_dsfieldmask.cpp`, and 4 lines of the application's structural
  file. The units proceed on the reading that it is the owner's, and each
  lists its own lines in the description of its pull request, where he can
  read them. Since December 25, 2026 a unit's pull request is merged once
  its review rounds are complete, and the reading stays his to overrule at
  any unit.
- **Seams.** Twelve, not six. The four files both builds compile make 106
  calls to 60 functions that only NVIDIA's build defines. Those are the
  interfaces that exist: a bin builder and the functions over the bin it
  filled, and the AMD side of a seam is another definition of them over the
  first-party owners. The same files reach past those interfaces in 322
  places: fields of the source bin and the sink bin, methods of the browser
  session, elements and direct names. Each such place is a cut in NVIDIA's
  code, because a unit of AMD-only code may add no line to those files. The
  seek's replacement of its sources is split: 125 lines of surgery on the
  bin become the seam's operation, and the 101 lines of orchestration around
  them stay shared, so that AMD does not write a second seek.
- **Order.** 34 units to the retirement of the AMD launcher: seven for the
  files, the session comparison, a build split, three fenced libraries made
  portable, eleven cuts in the shared NVIDIA files under the plugin and
  application gate, and thirteen on AMD. The one application first runs on
  AMD at unit 22, which needs units 1 to 14. It plays a graph at unit 24 and
  becomes the ROCm build's `hstream-cli` at unit 32. Seek comes after
  preview, because the application admits a seek only when every sink
  renders. Eleven cuts is a floor: a place a search of the text could not
  see is one more.
- **Choices.** Ten things the plan had left to the owner were settled on
  December 24, on his word "do what you think should be done"
  ([the ten choices](gpu-backend-one-application-plan.md#the-ten-choices-and-how-they-were-made)).
  The residue is read as his and listed unit by unit. A line that only an
  earlier release has is tried one at a time and takes 9.2's text where
  there is one and NVIDIA's object stays equal; otherwise it stays and is
  listed. A rebuilt file is `Apache-2.0 AND GPL-3.0-or-later`. `--version`
  says 9.2.0. `WebRtcSignaling.cpp` loses the tag, and the 108 lines that
  came with its first commit on master are listed. The source bin and the
  sink bin are not rebuilt. The six places where the two applications
  differ on purpose are kept behind their seams, the admission of a seek
  among them. The seek's other answers are not kept: a reading of the plan
  found five that the launcher gives its own way, and by a choice made the
  same day on the same word the seek on AMD gives the application's from
  unit 29 on, each listed there as a change of AMD behaviour. Until the
  cutover the runtime half of a change that lives in the application's own
  files has its AMD half in the one application's units and is not also
  built into the launcher; its pull request names the seam and the unit,
  and adds the row to the cutover's gate. No AMD package ships from the
  launcher. The tag `history/pre-squash-pull-2` keeps the history.
- **SDK calls.** The application's files make 60 calls to 37 SDK functions.
  None is closed in a file AMD compiles. 21 calls are to functions the pin
  does not hold. Version printing gets an AMD answer. Smart record, the
  broker and eight custom messages are compiled out on AMD with the sample
  features they serve. Refusing a feature at run time does not remove a link
  dependency.

Milestones 7 to 11 deliver a feature by making its elements and its seam
available on AMD and removing its refusal, with the NVIDIA budget and the
session comparison as the gate for every change to shared application code.

#### Route 2, followed until December 24, 2026

This section is the record of what was built and why. It is not the plan any
more. Its unfinished parts stop: the default runner's cutover to the shared
graph, the first-party structural files, the configurator's split with a
first-party reader, and the moves of logic out of `PipelineApp.cpp` into
libraries for a second application to call.
[What ships meanwhile](gpu-backend-one-application-plan.md#what-ships-on-amd-meanwhile)
says what continues.

**The AMD streaming application is today's AMD application with its frame loop
replaced by a graph.** It is not a new program and not a port of
`PipelineApp.cpp`. `AmdPipelineApp.cpp` already owns first-party sources, audio,
sinks, publication, runtime commands and game ownership, and includes no tagged
header. Milestone 7 replaces `AmdProgramGraph`, which pushes one pair at a time
through six elements, with the streaming graph of milestones 5 and 6.

What is shared, and what it costs:

- **Already shareable.** Preview routing (`PreviewRouteGraph`,
  `PreviewRouteOwner`, `SelectedPreviewStream`), `WebRtcEndpoint`, progress,
  publication and paced playback include no tagged header and take plain
  handles and callbacks. `WebPreviewTarget` names SDK elements and is fenced.
- **Configuration.** `configurator.cpp` knows the layers and the
  canonical-to-native mapping, and its product is a resolved YAML document.
  The remaining native dependencies are:
  - the source selectors, including the two public methods that take
    `std::set<NvDsSourceType>`;
  - a 300-line tail that works on `NvDsConfig`, which moves to an NVIDIA-only
    file;
  - a query of CUDA for device memory, whose answer it writes into the
    document;
  - its driver: dozens of ordered calls from `PipelineApp.cpp`. The driver
    becomes one shared function, or AMD writes a second one and drifts.

  The native configurator and AMD Program archive reader use the saved sink
  numbers in `program/SinkSchema.h`. NVIDIA builds check all ten sink types
  and the container, codec and encoder selectors against the native enums.
  Desktop EGL and Jetson 3D render both use type 2.
  Converter-name validation and interpolation parsing now live in first-party
  `program/VideoConverter` and `program/ArchiveInterpolation`. The configurator
  uses the shared stitching declarations in `ConfigureStitchingCore.h`.
  Its native runtime and graph driver still require the SDK.

  The native configurator writes private state, claims archive paths and emits
  the effective tracker and inference configuration. The [configuration
  comparison](reference-run.md#native-configurator-comparison) runs the
  production startup through configuration and checks these files, the
  resolved YAML, ordered protocol records, and accepted and rejected outcomes
  on desktop NVIDIA and Jetson under both memory profiles. The AMD application
  then reads the resolved document with a
  first-party reader. The `Program*Config` resolvers become that reader, and
  the rules they hold today, such as `runtime.amd.output` ranked against
  `video_out`, move into the configurator's mapping where NVIDIA's rules
  already are.
- **The structural YAML.** `configs/ds_hockey_app_config.yaml` and
  `configs/ds_hockey_configure_stitching.yaml` were both tagged, until
  [unit 7](gpu-backend-one-application-plan.md#unit-7-the-structural-files)
  of the one-application plan rebuilt them. The first has
  AMD consumers today; [Build rules](#build-rules) lists them. The second had
  one, the desktop's clean helper, until the desktop invalidated in process,
  and no ROCm target names it now; `run.sh` and the installed launcher still
  pass it for the two-stage flow. The AMD build
  gets first-party structural files for both at milestone 7. They are not
  derived from the tagged ones: they are written from the keys the
  configurator and the readers consume, with values from the baseline, and a
  test fails on a key no first-party reader consumes. An NVIDIA-side test
  checks that sections both files have agree. Writing the calibration file at
  milestone 7 does not enable calibration there.
- **Trapped in tagged files.** Sources, playlists and the stereo rendezvous;
  every sink and encoder setup; the mux's property set; signalling. AMD has
  first-party equivalents for the first two and needs one for signalling at
  milestone 11.
- **Welded to tagged types.** Runtime commands, seek and calibration staging
  in `PipelineApp.cpp`, which refers to `AppCtx` about 580 times; graph
  assembly in `deepstream_app.cpp`, with the choice of track-colour producer;
  the stitcher, play-tracker and cropper bins in `deepstream_dsfieldmask.cpp`;
  the scoreboard camera's timeline, which every seek rebinds. Where a feature
  needs this logic on AMD, the logic moves into a first-party library that
  both applications call. Of the NVIDIA seek function, only the part that
  sends flush-stop and the tracker's events is shareable as it stands.

Moving logic out of `PipelineApp.cpp` is the part of route 2 that can regress
NVIDIA. Each such move:

- Records a scripted NVIDIA session before and after: start, pause, seek,
  preview route switch, stop. The two are compared in a normal form: the
  `HSTREAM_*` records that are acknowledgements, generations, outcomes and
  state changes, in order, with measured fields such as rates, ETA and elapsed
  times removed and progress records dropped but for the one each wait of a
  session finds, at a start and after every seek. Reset acknowledgements stay.
  Base against base comes first: the base's recordings that ran to their
  session's end must compare equal, or the normal form is wrong. A recording
  that did not run to its end, as when the application crashed, is set aside
  and counted on both sides and never compared.
  `scripts/session_comparison.py` is that comparison, and
  [the session comparison](session-comparison.md) has its sessions, its
  normal form, the one failure at master its table knows, and what it
  cannot see.
- Keeps the order of backend operations. The seek sequence is spelled out in
  the contracts document so both backends can be checked against it.
- Returns attachment points, such as `RouteTap` values and retained peer
  links, from the backend's graph builder instead of reaching into its bins.

Features inside a plugin's algorithm arrive on AMD when the plugin is
single-source. Complete features mostly do not, because they span the plugin
and the application. Telemetry is the example. `vpplaytracker` writes the
database, and the application owes it:

- detection snapshots, including the one for a frame with no detections
  (`deepstream_app.cpp:1297`, `:1318`);
- configuration snapshots (`PipelineApp.cpp:1847`);
- finalisation, with the end-of-stream and failure outcome events
  (`deepstream_app.cpp:242-259`, `:540`);
- refusing seek while capturing (`PipelineApp.cpp:7390`); on AMD an archive
  keeps both runners from seeking, and the capture, which only the opt-in
  streaming runner has, keeps that one from it too;
- admission of the database for publication, which the default AMD CLI passes
  as false today and the opt-in streaming runner as true.

Each row in [Feature ownership](#feature-ownership) is delivered with its
application half and an end-to-end test, or it is not delivered.

#### Either route

**Backend operations are part of the interface**, because matching pads and
properties does not reproduce them: detector flush recovery, tracker stream
reset, decoder pool retirement before source replacement, encoder
configuration (NVENC and VA disagree on bitrate units, keyframe properties,
profiles and I/O modes), model preparation before graph construction, and
process initialisation (NVIDIA forces the GLX vendor; AMD needs EGL and, on a
host with two GPUs, the AMD render node).

Rules the AMD application follows from its first streaming build:

- **A fail-closed capability table**, the successor to `AmdProgramAdmission`:
  every feature the backend does not yet deliver is refused at startup by name,
  never silently skipped.
- **A check of where each element came from**, by plugin file and plugin
  name, at construction and whenever an element is added.
- **Configuration values that name factories** resolve through a per-backend
  table or fail startup naming the key. `runtime.video_converter` ships as
  `nvvideoconvert` in the shared baseline.
- **AMD-only settings stay under `runtime.amd`** in the shared baseline, which
  stays byte-identical with HockeyMON's.
- **Every NVIDIA CLI option is accepted or refused by name.** At the design
  baseline the NVIDIA CLI had 54 options and the AMD CLI 14; the 40 it lacked
  are assigned under [Feature ownership](#feature-ownership), which says
  which of them the shipped AMD runner has since.

Under one application the cutover is the point where the ROCm build's
`hstream-cli` becomes the one application, unit 32 of the plan, and until then
that application is a separate ROCm target too. The rest of this paragraph is
about route 2's streaming application, which stays as it is.
Until cutover the streaming application is a separate ROCm target. `make
perf-rocm` and the desktop keep today's CLI; the desktop can already launch an
alternate native CLI through `--backend-runner`, which is how the new one was
to be qualified before it replaces the old. It cannot start this one for
playback yet: the entry point refuses the application YAML every desktop
launch passes, so the cases that qualify its previews launch it themselves.
The desktop's own cases reach the shared graph through today's CLI instead,
which `HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks for it
([the desktop's cases on the shared graph](#the-desktops-cases-on-the-shared-graph)).

### 5. Kernels

- Move four CUDA-only kernels to `gpu_library`: `cudaHighBitStitch`,
  `cudaPlayCropper`, `ScoreboardCuda`, `cudaDrawText`. All four are
  moved. Each kernel's header is in a header library among its dependencies,
  as the other shared kernels' are: the scoreboard's and text kernel's became
  separate header targets, and the other two had theirs. `ScoreboardCuda`
  needed nothing new of `gpu_library`: the one option its rule set changed
  nothing in what nvcc made. The other two needed one thing. Their rules
  asked the host compiler for position-independent code, without which the
  object a test links comes out another, and the play cropper's rule had nvcc
  keep its intermediate files. So `gpu_library` takes options for nvcc alone,
  `nvcc_copts`, and the two kernels keep the options they had.
  `cudaPlayCropper` has no kernel of its own: it hands a surface of the batch
  layer to the Program kernel, and is compiled as a kernel source so that
  NVIDIA's object stays what it was. The text kernel keeps its existing nvcc
  options too. An earlier draft also gave the HIP objects a
  dependency file, to hold a kernel to the files its target declares. The
  kernels are compiled in the sandbox for that instead; [Per-PR
  gates](#per-pr-gates) says why.
- `PreviewTexture.cu` stays NVIDIA-only. Its input is a surface object from
  `cudaGraphicsGLRegisterImage`, which the AMD stack rejects. AMD preview does
  not use it.
- New conversion kernels: NV12 and P010 to RGBA and RGB10A2 and back, with
  matrix, range and chroma siting from caps. They are written, in
  `gpu/ColorConvert`, for both backends. The matrix and range come in the
  descriptors the other kernels take, and the siting says for each direction
  whether a chroma sample sits on the first of its two luma samples or
  half-way between them. To RGB, a pixel takes chroma from the two samples
  around its place in each direction, by its distance from each. To 4:2:0, a
  chroma sample takes the pixels around its place: two alike where it sits
  between them, and three weighted 1, 2, 1 where it sits on one. They do not
  resize in those calls. The sink's separate call scales directly into the
  centered NV12 or P010 output with nearest, bilinear or area filtering.
  Its HIP adapter returns the active VA import for overlays and completion
  before the frame reaches the sink. `VaProgramBridge` calls it from the VA
  sink's owner thread. The one-camera `va_camera_encode_graph_test` carries
  BT.2020 through conversion, mux, demux and HEVC encoding. The saved stereo
  graph also checks the fitted archive after stitching.
  `color_convert_test` holds them to a reference worked from the standards'
  definitions, within one code, for three matrices, both ranges, the four
  sitings and every pair of formats, and to results worked out by hand.
- NPP has no AMD equivalent. NVIDIA keeps NPP. AMD gets the two functions the
  plugins call, the bilinear resize and the affine back-warp of four 8-bit
  channels, as kernels. They are written, in `gpu/Resample`, for both backends,
  and follow NPP's arithmetic and not only its rule. NPP works in single
  precision, and makes one operation of a multiply and an add in some places
  and not in others; which, decides the last bit of a place and now and then a
  code. The kernels write each of those operations out, so their output is the
  same bytes whichever compiler builds them and whichever GPU runs them.
  `resample_test` holds them byte for byte to the same arithmetic on the host,
  and to results worked out by hand, on either backend; a build that has NPP
  also runs NPP on the same inputs. There the back-warp gives NPP's bytes on
  every host tried, and the resize those of NPP 13.2, which CUDA 13.5 brings
  and the x86 hosts build with. NPP 13.1 and earlier, the Jetson's among them,
  place the samples of a resize otherwise: sample i is taken from i times the
  scale where they reduce, and a quarter of a sample before that where they
  enlarge, and not from the middle of what it covers. So the Jetson's NPP and
  the x86 hosts' resize differently today, and on the Jetson the test compares
  the back-warp alone, which is the same in every NPP tried, 12.3 to 13.2. The
  high-bit canvases are turned by `cudaHighBitStitch.cu`'s own kernels, which
  are portable already.
- Interpolation on AMD, by the names configuration uses:

  | Name | Meaning on CUDA | On AMD | Milestone |
  | --- | --- | --- | --- |
  | `default`, `nearest` | Nearest | Nearest | 4 |
  | `bilinear` | Bilinear | Bilinear | 4 |
  | `algo2` | Supersampling. The baseline's 4K branch asks for it | Area average, which `ProgramGpu` already does for steep reductions | 4 |
  | `algo1` | Cubic | Cubic | 7 |
  | `algo3` | Lanczos | Lanczos | 7 |
  | `algo4` | GPU SDK ignores the requested filter. Its sampling can differ from `default` at fractional scales | As `default`, with a startup note | 7 |

  Cubic and Lanczos are implemented in the HIP converter and in direct-to-VA
  archive conversion. SDK impulse tests on x86 and Jetson match four-point
  Lagrange cubic and six-tap Lanczos-3 for RGBA8. `ProgramArchiveConfig` and the NVIDIA sink
  parsers use the same interpolation names. The VA bridge accepts a resolved
  archive method at construction. The limited AMD CLI still renders directly
  into each output size.
- hm-cupano's HIP build already covers fused RGB10A2 remap, borrowed canvases,
  the three blend modes and the compact workspace; those tests are in
  `portable_gpu_tests`. The same suite runs jetson-utils’ hardware checks for
  offset crops, affine translation, clipped pitched overlays, rectangles, lines,
  circles and glyph displacement on both backends.

### 6. Inference, tracking and analytics runtimes

- **Detector.** The shipped AMD pipeline supports MIGraphX FP32 and FP16
  through `HipDetector` and `MigraphxCache`. The shared primary element passed
  its shipped hockey-roles FP32 comparison and missed the CrowdHuman FP16
  comparison. BF16 and INT8 fail startup by name until qualified.
  [Detector measurements](panorama-detector-qualification.md)
- **Model preparation.** NVIDIA prepares TensorRT engines before graph
  construction (`TensorRtModelCache`, `PlayerModelCache`). The AMD equivalent
  compiles and caches MIGraphX programs at the same point.
- **Player analytics.** A MIGraphX session beside the TensorRT one. Callers
  send any batch from one to eight. `MigraphxSession` is static-shape, so the
  AMD session compiles a few sizes and pads to the next one.
- **Tracking.** `NativeTracker` on AMD, NvDCF on NVIDIA. They are different
  algorithms; see [Risks](#risks-and-known-limits).
- **Appearance tracking** is new tracker code on AMD: `NativeTracker` is
  metadata-only, and `tracker_reid` only writes NvDCF configuration. The
  owner selected a redistributable alternative for both backends. DINOv2-S/14
  is under [qualification](appearance-backend-qualification.md).
- **Calibration models** (feature matchers, rink segmentation, scoreboard
  proposals, landmarks) run through ONNX Runtime, which here has CPU and CUDA
  providers. On AMD they run on CPU, as they already do. The default matcher,
  AKAZE, is CPU on both.

## Build rules

- **Every target is one of three kinds: NVIDIA-only, portable, or AMD-only.**
  Never two. A library built in both configurations is harmless until one
  binary links both copies, then loads one per SONAME and silently runs the
  wrong backend. A target whose sources are switched by `select`, such as
  `hstream-cli`, is portable.
- **A target that is not portable says so,** anywhere in the workspace, not
  only under `src/`, in two attributes from `bazel/backend.bzl`: a tag,
  `nvidia-only` or `amd-only`, and the matching `target_compatible_with`. A
  target with neither is portable. The tag is the declaration; the other
  attribute makes a build leave the target out. The licence check below reads
  neither: it reads the files a target names. Bazel also leaves out, without a word, whatever depends on a target it
  left out, so `scripts/check_target_kinds.py` asks Bazel what each
  configuration leaves out and fails unless that is exactly what is tagged
  for the other backend, apart from a rule that a constraint of its own, such
  as a CPU, leaves out on the host. An earlier draft put a tag on portable targets too.
  The check makes that unnecessary: a target without a tag has to build for
  both.
- **The SDK is two targets.** `@deepstream`, the installed SDK, is
  NVIDIA-only. `//third_party/deepstream`, the pin, and the base library are
  AMD-only. Portable targets depend on one portable name, an `alias` over a
  `select` as `gpu_library` already uses, so that on NVIDIA it adds no node to
  the graph. Switching a target to that name is a BUILD-only change on NVIDIA
  and goes through that gate.
- **One recipe for the mux and the demux.** `bazel/deepstream_mux.bzl` holds
  what may not differ between the two builds: `patched_mux_sources`, the copy
  and patch step that both `buildfiles/third_party/deepstream.BUILD` and the
  pin instantiate; the definitions that rename NVIDIA's types; and the labels
  of the shared patches. The manifest stays the one list of patches, of what
  each applies to and of their order, so the shared patches cannot diverge.
  The libraries that compile the copies stay each build's own. On NVIDIA the
  copies keep their output names, because generated paths reach compile lines.
- **A ROCm build builds no NVIDIA-only target.** Each is incompatible under
  `//:use_hip` by its own marker, so nothing has to load an SDK root to find
  out. `--config=rocm //...` is the set that needs no NVIDIA SDK, on any
  host. This retired the mixed build, in which a ROCm build compiled
  NVIDIA-only consumers through the `cuda_only` transition and configured 310
  targets twice. Nothing is lost: those targets are covered by the CUDA
  configuration, which the gates run on the same host. The `cuda_dependencies`
  wrappers are NVIDIA-only themselves, so a ROCm build never takes the
  transition. The `cuda_only` flag and the wrappers stay until a PR of their
  own removes them; both external-repository patches define `use_hip` on that
  flag.
- **The licence limit is checked by the build.** `build:rocm` applies the
  `licence_check` aspect of `bazel/licence.bzl` to everything it builds. For
  each target, each source file of this repository that it names, in `srcs`,
  `hdrs`, `data` or any other attribute, is read with
  `scripts/check_licence_tags.py`, and the build fails if one carries the tag.
  It reads the file, not the dependency graph and not the target's kind:
  `//src/apps/apps-common:webrtc_signaling` compiled a tagged file over
  portable dependencies, for no AMD consumer, and is NVIDIA-only now. Its
  source lost the tag at unit 5 of the one-application plan; the target stays
  NVIDIA-only, because nothing in an AMD build uses it yet. It reads
  what the configuration selects: the test that no Python is used at run time
  took the NVIDIA application's sources as data in a ROCm build, two tagged
  files among them, and now takes the sources that build compiles. It
  follows a generated file to the sources of what made it. Nothing reads
  compiler dependency files, which an earlier draft called for: a C++
  compilation runs in a sandbox that holds the files its target and what it
  depends on declare, so a header of this repository that nothing declares is
  not there to include, and reading every declared source covers it. The HIP
  kernels are compiled in the sandbox for the same reason, below. The check of
  a staged package comes with the package, at milestone 8.
- **The licence check had one stated exception** until December 25, 2026,
  a tagged structural YAML file that ROCm targets take as data.
  `TAGGED_ALLOWED` in `bazel/licence.bzl` held it, by file and by target,
  and is empty now:

  | File | Targets of a ROCm build that name it | Carry it in their runfiles through those | Other consumers |
  | --- | --- | --- | --- |
  | `configs/ds_hockey_app_config.yaml` | 12: the ROCm CLI, `hstream-job`, five tests in `src/libs/program`, five in `src/apps/hstream-ui` | Three: the desktop, `job_script_test` and `no_python_runtime_test` | The AMD application's default path (`AmdPipelineApp.cpp`); the desktop, which passes it with `-c` and reads it; `run.sh` and the installed launcher that packaging generates; `WebJobMain.cpp` and workflow setup by name; packaging, which copies `configs/` whole |

  There were two. `configs/ds_hockey_configure_stitching.yaml` was allowed to
  four of those desktop tests, for the `-c` the desktop gave its clean helper.
  The desktop invalidates in process and passes the file to nothing, so the
  tests stopped naming it and the exception ended; `run.sh`, the installed
  launcher and packaging still use the file, outside any ROCm target.

  A target on the list that stops naming its file fails the build, and so
  does a listed file that loses its tag. The exception ended with unit 7 of
  [the plan](gpu-backend-one-application-plan.md#unit-7-the-structural-files),
  before the package gate at milestone 8: the file is built on the pinned
  commit's sample configuration, carries no tag, and its entry went out in
  the same change. Under two applications it was to end with first-party
  structural files, which are no longer written. Nothing is exempt now, and
  the exception never allowed a tagged file into a package: the two
  tagged sample configs that packaging also copies today leave the AMD package
  at milestone 8.
- **Fences come off bottom-up.** A plugin cannot be portable while it sits on
  fenced libraries. Milestone 3 does the libraries first. The first to lose
  theirs are the ten that use the batch metadata and nothing else of the
  SDK; `docs/amd-gpu.md` names them.
- `gst_cc_plugin(portable = True)` injects the portable SDK and GPU runtime
  aliases. Its default keeps the existing NVIDIA dependencies, ordering and
  configuration wrapper. Two production plugins opt in, both AMD-only: the
  HIP `dsxvideoconvert` (`gst-dsxvideoconvert/hip`) and the AMD videoprep
  plugin (`gsthstreamvideoprep`). NVIDIA's plugins keep the default; each
  needs its own portability and provenance checks before its fence is
  removed.
- `@local_cuda` is generated by rules_cuda and referenced from 21 BUILD files;
  it is marked through a wrapper `cc_library`, after checking how Bazel 6.5
  treats `target_compatible_with` on an alias.
- `build:rocm --platform_suffix=rocm`, so the backends stop sharing an output
  directory. Done.

## Equivalence and validation

Tolerances are defined on decoded code values, per frame, on fixed inputs.

**Fixtures.** A cross-backend comparison needs a reference that exists on both
hosts:

- The NVIDIA host writes it. A manual target per stage records the reference
  with its provenance: revision, SDK versions, GPU model, model hash.
- Numeric references (boxes, hashes, small tensors) are committed beside the
  test. Frames and anything large are release assets pinned by SHA-256, the way
  model assets are. No video is committed.
- Two tests read each one. On AMD the consumer test compares its own output
  with the reference and fails on the AMD host. On NVIDIA a drift test
  regenerates the reference and fails when NVIDIA's output has moved, which
  means re-recording deliberately. A drift test runs only on the GPU model the
  reference was recorded on.
- **A fixture's manifest is a deliverable of the milestone that first uses its
  gate**, and is frozen before the port it gates begins: the files with their
  hashes, the model and configuration, the target that produces the reference
  and the test that consumes it.

| Stage | Definition |
| --- | --- |
| Batch metadata, events, queries | Same source on both backends. One behaviour suite runs against the SDK's binaries on NVIDIA and against the base library on AMD, which also checks that NVIDIA's binaries do what its sources say |
| Surfaces, pool, transform | Not the same source: NVIDIA's are closed. The same suite states what first-party code relies on and runs on both |
| Batching | Same source. The repository's mux and demux tests run on both backends |
| Stitch, crop, tone, overlays | Same kernel source. 8-bit: at most 2 on at least 99.9% of samples in every channel, no sample over 8. 10-bit: the same at 8 and 32. Extends `ConvertImageTest`, `ProgramGpuTest`, `HighBitStitchCudaTest`, `RinkMapGpuTest` with paired outputs |
| Colour conversion | Not the same source. The AMD converter is gated against a CPU reference for each matrix, range and siting, within 1 code value. The NVIDIA converter is measured against the same reference and recorded, not gated |
| Resize, affine | The two NPP functions: the kernels against NPP's output, at most 1 on at least 99.9% of samples, no sample over 2. NPP runs on NVIDIA alone, so that comparison is of the kernels built for CUDA; the build for AMD is held byte for byte to the arithmetic on the host that the build for CUDA is held to as well. The interpolation names: against a CPU reference of the definition in Decision 5, since on CUDA `default` and `algo2` are the SDK's own filters and not NPP's |
| Detector | A pinned model and 32 pinned frames. Compare the boxes TensorRT `nvinfer` and MIGraphX `hminfer` attach at the same configured precision and parser threshold. The shipped hockey-roles FP32 and CrowdHuman FP16 comparisons each have their own result. Within a class, candidate pairs with IoU of at least 0.5 are sorted by IoU, highest first, ties by reference index then candidate index, and taken greedily. Over all 32 frames pooled, 99% of matched pairs have IoU of at least 0.95 and confidence within 0.02. An unmatched box on either side must be within 0.05 of the threshold, and unmatched boxes may number at most 1% of the reference's. A frame with no reference boxes must have none. `DetectorGpuTest` is synthetic and does not serve for this; the comparison is a new test |
| Tracker | Not comparable box for box with NvDCF. `NativeTracker` is deterministic on metadata, so AMD is gated on exact equality with its own recorded track ids and boxes for a fixed detection sequence. Nothing gates track quality or the camera trajectory across backends at cutover; that needs labelled sequences and stated metrics, which is separate work |
| Analytics | Defined in milestone 10's manifest before that work starts: real model execution through padded batches of one to eight, the temporal outputs, and the appearance and team model that replaces NVIDIA's. The DINOv2-S/14 candidate has [standalone batch and hockey retrieval results](appearance-backend-qualification.md). Temporal analytics and streaming identity remain open |
| Telemetry | Identical schema. Replay through `playtracker_replay` within the 0.02 pixels `ReplaySession` already accepts; extends `ReplaySessionTest` and `PlayTrackerTelemetryDbTest` with AMD recordings |
| Archives | The MP4s a named run produces on each backend, read with `media/Mp4VideoTrack` and the audio reader. Equal frame count, dimensions and colour tags. First PTS zero, and frame n within one container tick of n divided by the frame rate. Audio length within one AAC frame of the video's, and audio starting within one AAC frame of the video after the priming edit. The AMD bridge and graph tests reopen HEVC archives, and the bridge test verifies decoded audio. The named full Program comparison across backends remains open |

<a id="which-frames-a-bounded-run-holds"></a>

**Which frames a bounded run holds.** The archive row's equal frame count
needs one answer to what a time limit and a clip end deliver, and every
runner gives this one:

- A run is bounded by a length. `--time-limit=T` is the length `T`.
  `--clip-end-time=B` is the length `B` less the run's start, which is
  `--start-time` or else the saved Playback start; with both options the clip
  end decides, and the limit only has to cover it. A length comes from times
  read to the nearest nanosecond, so times written with at most nine
  decimals give their exact difference. A start the desktop saved does too:
  it saves a double, which its YAML writer puts out with seventeen digits,
  and the reading is the millisecond that was set. A time written with ten
  or more decimals is read to the nearest nanosecond; one that lies halfway
  between two can read differently on x86-64 and on the Jetson, and times in
  milliseconds read the same on both. The times a run seeks with are cut at
  the nanosecond instead, by a parser that works in floating point, and
  their difference can be a nanosecond long. Whether a clip end lies after
  the start is read from the nearest readings too: one that reads no later
  is refused. Whether a clip end, or an AMD time limit, is positive is still
  asked of the time cut at the nanosecond: a clip end that is cut to zero is
  refused whatever it reads, so from a start of zero, which is the shipped
  Playback start, there is no clip under a nanosecond. On NVIDIA
  `--time-limit` takes whole seconds; the AMD runners take fractions.
- A bounded run delivers the frames whose time, counted from its first frame,
  is less than its length, and no frame after them. That is the first
  `ceil(length × rate)` frames, where the rate is the one the camera pairs
  are delivered at. One second at 60000/1001 is 60 frames and 0.25 s is 15.
  A length of a whole number of frame periods holds that many frames: the
  frame at its end is the next clip's first. `media/ClipFrames.h` is the
  count, in integers, and the three runners call it.
- Every output of the run holds those frames and no other: the Program, 4K,
  mobile and stitched archives, and one telemetry sample for each. The audio
  ends within one AAC frame of the last frame's end.
- A recording that ends first ends the run. The AMD runners deliver every
  pair up to the end of its shorter camera. The NVIDIA runner loses the
  pictures its graph holds when the cameras end: in the review's run to the
  end of the recording the cropper rendered 34 pictures and the archive held
  29 ([Seen along the way](#seen-along-the-way)).
- `HSTREAM_CLIP_RESULT`, which a run with a clip end prints, says
  `end-boundary` when the run delivered that many frames, `source-eos` when
  the recording ended first and `interrupted` when it was stopped.

The AMD runners stop reading camera pairs at that count. A seek, which only
a run that writes nothing takes, leaves a time limit counting the pairs
delivered before and after it, and makes a clip end a place: the run ends
before the pair that lies that many frames or more after its first pair.
With historical telemetry reuse they do not hold the count: both loops end
first at the replay's own end, which is a time, the start plus the length,
so a run whose first pair lies late after its start holds one pair less, 59
for one second at 60000/1001 where the first pair lies 15.7 ms or more after
the start. That is by reading, and `master` has the same line; no run of
this change reuses telemetry. The
NVIDIA runner bounds its source instead, because its graph holds pairs
between the cameras and the encoders, 2 to 13 over the count in the runs
measured and 49 in one reference run: the exact-pair barrier of
`deepstream_source_bin.cpp` commits no pair past the count, parks each camera
there, and clips the audio at the last pair's end. The application retires
the readers once both frames of the last pair are in the mux, the audio has
reached their end, and every picture of the run has arrived at the outputs.
It waits for the last of those because a camera's end, sent while a picture
is still in the graph, can pass that picture and cost it
([Seen along the way](#seen-along-the-way)). A bounded run whose bound never
reads as delivered is ended by the timed run's 60-second no-progress
watchdog, with exit 0 and no result of its own. That holds for a graph that
plays the run from its first pair. A graph that still calibrates or makes its
rink mask before it plays keeps the earlier stop, and the graph that
replaces it is bounded. Cameras that are not paired exactly, which is
anything but two recorded playlists, cameras that no stitcher joins, and a
graph a seek rebuilt keep the earlier stop too: the application asks for it
when the pair that reaches the length arrives at the outputs, and that pair
and the pairs then in the graph follow it to the encoders. The pictures
that have arrived are counted where a processing instance ends. A sink
linked to the batch demux (`link-to-demux`) adds an instance beside it,
where each pair would count twice and the readers could retire at half the
run's pictures; no shipped configuration has such a sink, and nothing
refuses a bound there.

The count does not depend on which source frame the run begins with, and the
two backends do not begin with the same one. For a start between two frames
the AMD runners take the first pair at or after it (`media/StereoFramePlan`)
and the NVIDIA runner, for cameras of one rate, takes for each camera the
frame that contains it. [Seen along the way](#seen-along-the-way) has what
follows from that.

**The reference run** for budgets is one frozen manifest: the recording by
hash, the calibration generation, the model and precision, the overlays, the
bitrate, the audio selection and the memory profile. `docs/reference-run.md`
is that manifest, with the command, what each backend makes of the same
inputs, and the results. `scripts/reference_run.py` measures it and applies
the budgets below.

- 60 seconds of video starting 60 seconds in, about 3,600 frames, into the
  3840x2160 Program archive only, on local disk, telemetry off. That sink is
  `ENCODE_PROGRAM_4K_FILE` on both backends.
- Speed is the video time between the first and the last progress record
  divided by the wall time between them, so model preparation is excluded.
  Frame rate is that speed times the source rate. The records carry processed
  time, not frames, and NVIDIA emits them periodically and only with the
  progress protocol on, so the run enables it. This is sustained throughput;
  it is not the `fps` field the applications log.
- GPU memory is device-wide: the peak of `mem_info_vram_used` on AMD and of
  `nvidia-smi --query-gpu=memory.used` on NVIDIA, sampled once a second, less
  the reading before the run.
- Three runs. The median is the result, for frame rate and for memory. Each
  has a noise floor: the range of the three over their median.
- Base and head are run back to back on the same host, each built in a
  checkout of its own, with no user configuration, and with only the eight
  variables of the caller's environment that `docs/reference-run.md` lists
  and the ones the run sets.

Budgets:

- NVIDIA, for any PR that changes a plugin or the application: frame rate and
  peak GPU memory no worse than the base by more than the larger of 2% and the
  noise floor.
- AMD at cutover: no slower than today's CLI on the reference run, which is a
  median of 5.284 fps with a noise floor of 0.26%, and within the card's
  memory.

Hosts: `ripper` has an RTX 3060 Ti with DeepStream 9.2 and an 8 GB RX 9060 XT
with ROCm 6.4.1 on the shared checkout. Its NVIDIA card builds, and runs what
does not infer: the driver, 580.196.11, does not load the preprocessing
kernel of DeepStream 9.2's inference library, so the detector does not start.
NVIDIA runs of the pipeline, the reference run among them, are on `monster`,
whose RTX 4090 selects the standard memory profile; `mini` and `meshy` have
RTX 5090s. The RTX 4090 also produces a 4K HEVC/AAC file when the
low-memory profile is explicitly selected. The 8 GB NVIDIA card still
needs an end-to-end run on a compatible driver.
`rocky` has a Radeon 780M with ROCm 10.2 and no NVIDIA SDK, which makes it the
check that AMD targets build without one; the AMD hardware tests run there and
on `ripper`. `stubby` is the Jetson. Validation runs use a
private copy of a game's calibration state, so an aborted run cannot leave a
claim on a real game.

### Per-PR gates

The December 3 baseline failed `debian_packaging_policy_test` on both backends.
Its assertion still expected the installer’s old inline comparison. The check
now follows the install plan’s package allowlist and its removal matcher.
Some tests also fail in some full runs and pass by themselves, and a failure
of one of those is run again by itself. On NVIDIA `hstream_ui_test` is one:
it takes more than half of its 900 seconds, and has timed out in a full run.
Every gate is "no new failures against the recorded base", not "all green". A
PR that is of two types passes both gates.

"NVIDIA deliverables" is a fixed set: every output of the NVIDIA and Jetson
configurations that `aquery` lists for the product and manual targets, the
hardware tests among them, since `//...` skips at least thirty. An output that
is missing at the head fails the comparison like one that differs. A test the
PR itself edits leaves the comparison and is run instead, on every backend
that builds it.
Reproducibility is confirmed first, for every hash gate, by building one
commit in two output bases, nvcc included. The Jetson half runs where a
Jetson sysroot is installed, which is `meshy`, or natively on `stubby`;
ripper's sysroot directory is empty.

| PR type | Gate |
| --- | --- |
| An edit claimed to leave NVIDIA's objects unchanged: a restored notice, a comment, a CUDA include that becomes `gpu/Runtime.h` | Every compile output equal by `cmp`, base against head, under `--config=opt` and `--config=opt --config=jetson`. Line counts do not change, because `__LINE__` reaches object code. No hardware run |
| An application file replaced by upstream's text or rebuilt on it | The manifest check. A header: NVIDIA deliverables hash-equal to base. A source: its object equal by `cmp`, base against head, both compiled with `__LINE__` fixed for that file, since its lines move; then a normal build, in which only the deliverables that link that object differ, and the CUDA suite. Both configurations. A rebuilt file's residue is in the pull request before it merges. [The check](gpu-backend-one-application-plan.md#whether-the-replacement-check-is-practical) |
| BUILD only: fence removal, `gst_cc_plugin` portable mode, the portable SDK name, the mux macro, target tags | NVIDIA deliverables hash-equal to base under both configurations above. If any differs, link order included, the PR takes the plugin gate instead. AMD targets build on `rocky` |
| The pin and the base library | The manifest check. The library builds on `rocky` with no NVIDIA SDK. The behaviour suite passes on both backends. The four mux and demux tests pass on NVIDIA, and on AMD with a test-only upload element. NVIDIA deliverables hash-equal to base |
| AMD-only code | NVIDIA deliverables hash-equal to base. AMD targets build on `rocky` without an NVIDIA SDK. The ROCm test set, and the element's conformance suite |
| A library both backends compile, other than a kernel | The plugin gate |
| Tooling and documents: a script, the reference harness, the audit | The script's own test on the three hosts where it has one. NVIDIA deliverables hash-equal to base |
| Structural configuration | The harness or application that reads the file loads it and runs its test, on each backend that reads it. A file NVIDIA reads is byte-equal to the base's, or the PR takes the plugin gate. Once a package exists for the backend, which for AMD is milestone 8, the packaging gate as well |
| Packaging | The package builds for each backend it changes, and the staged tree of a backend that is not meant to change equals the base's. From the installed package: version, a short run, a managed run that publishes. The scan for tagged files on the AMD package |
| Portable kernel | Equal object from nvcc, base against head, with nvcc keeping its intermediate files in both builds, and with the object its device payload: the whole fat binary section, which is three native images and one PTX on x86 and one native image and one PTX on the Jetson. Both kernel suites pass |
| Plugin or application | CUDA suite, both NVIDIA memory profiles, the NVIDIA budget, [the session comparison](session-comparison.md) where orchestration moved, the AMD suites (the ROCm test set, `make test-amd-kernels`, `-video`, `-inference`, `-tracking`, `-driver-interop`), AMD end-to-end, Jetson cross-build, and a Jetson hardware run where a Jetson path is touched or shared code runs there |

"The ROCm test set" is `make test-rocm`, which is `bazel test --config=rocm
//...`, on `rocky`: the tests `//...` names, which leaves out those tagged
`manual`. The target kinds are what make it mean something: before
them the installed SDK's repository rule failed outright on a host without the
SDK. `make check-target-kinds-rocm` asserts that the set is not empty and
fails if a build left out a target that is not NVIDIA-only. The December 3 packaging failure in this
set is recorded above. `hstream_ui_test`
timed out in the first runs of the set and has not timed out since; it takes
about 500 seconds. Its limit was 900 seconds then and is 3600 since
[https://github.com/cjolivier01/HockeyMONStream/pull/719](https://github.com/cjolivier01/HockeyMONStream/pull/719). `pipeline_startup_error_test`,
`preview_rtp_gate_test`, `paced_playback_test` and `workflow_setup_test` have
each failed in a full run there and passed by themselves.
[Seen along the way](#seen-along-the-way) has the later failures of that set,
`hstream_ui_test`'s among them.
`make test-amd-import` names the manual AMD hardware tests that import and are
in no other target, `rink_map_gpu_test`, `camera_decoder_test` and
`camera_seek_test`, with the import suite, for the gates that touch them.

The HIP kernel compilations of a ROCm build ran outside the sandbox, where a
kernel could include a file of the checkout that its target does not declare,
and the licence check would not have seen it. They run in the sandbox now, as
the C++ compilations do, and each checks that for itself: it looks for the
BUILD file of its package, which no kernel declares, before the compiler
starts, and fails if the file is there. `build:rocm` asks for the sandbox for
them by name, so that a build given another strategy for the rest still
compiles its kernels. An earlier draft gave `gpu_library` a compiler
dependency file to check against what the kernel targets declare. A HIP
compilation is a pass for the device and a pass for the host, and the file it
leaves is the host pass's, so a header included for the device alone would
have passed.

The gate for a portable kernel has nvcc keep its intermediate files because
nvcc, as these rules run it, does not make the same object twice. It names the
temporary file of its host pass after its own process, and the name stays in
the object's symbols and in whatever is linked from it, whose build ID then
differs too. Told to keep its intermediate files, nvcc names them after the
source instead, and the same kernel then compiles to the same object. For
kernels in an anonymous namespace, nvcc also hashes the resolved source path
into its symbols. Compare base and head from the same source path, compiling
each revision there in turn with its own recorded arguments; separate
worktrees alone do not satisfy that condition. Compare the untouched objects
and their complete fat binary sections, without rewriting symbol names. Two
rules ask for that, with `-keep`: the play cropper's and the one for drawn
text. No other does yet. So the comparison gives the option to both builds,
with `--@rules_cuda//cuda:copts=-keep`, and is then of whole files by SHA-256
like any other. The first kernel moved showed both. Without the option its
object differs from one compilation to the next; it holds the same fat binary
section each time, and the same as with the option, and after `strip
--strip-unneeded` it is the same file each time, and the same as with the
option. With the option the kernel came out the same two objects under its
new rule, and the plugin that links them the same file. The comparison is of
the optimised build on both hosts, which is how the Jetson's package is built
too. An unoptimised kernel carries line information, and with it the path its
source had in Bazel's sandbox, which is numbered anew for every action.

Until cutover, `amd_program_lifecycle_test` continues to exercise the
default ROCm CLI. The opt-in `streaming_program_archive_test` runs the same
Python harness with `--streaming` against `hstream-cli-streaming`: the single
archive's cases, the three archives together and aborted, `FAKE`, a run to
the end of the recording, an archive without audio, the saved scoreboard
and the scoreboard camera by where their pixels land, the scoreboard's
selection in three cases (`scoreboard_select`, `scoreboard_reselect` and
`scoreboard_faults`; `amd_program_lifecycle_test` runs the first and the
third with the standard CLI, which plays a game without corners on the
shared graph), a telemetry
database from a run that completes and from one that is aborted, and the
stitched archive beside Program's, alone and aborted. In the same list: the
preview channels, the rink map and the rink framing, the players' drawing,
the property commands with the tone sliders and the Pipeline tab, the camera
seeded from a recording at a seek, the detector interval, and the progress
screen, whose case is written for either runner. Three more cases are in both
lists: a paced preview's audio at five seeks (`paced_audio`), the
scoreboard's readings in four modes (`scoreboard_readings`) and the
runner variable (`runner_variable`). The graph fixture covers
additional branches. `amd_program_lifecycle_streaming_test` runs the same list
through the standard CLI, asked for the shared graph by
`HSTREAM_AMD_PROGRAM_RUNNER=streaming`, and the desktop's
`HSTREAM_UI_E2E_AMD_*` case runs against either runner under the same
variable. [What both found on the two GPUs](#the-desktops-cases-on-the-shared-graph).

## Feature ownership

"M" is the milestone that delivers the feature on AMD. "Have" means today's AMD
CLI already does it, and cutover must keep it. Where a row distinguishes the
default and streaming runners, a telemetry capture through the desktop or
default CLI uses the streaming runner, and so do a default CLI run whose
stitched output is rotated after stitching, one that draws or reads a
scoreboard nobody has chosen corners for, and one that
`HSTREAM_AMD_PROGRAM_RUNNER=streaming` asks for it. Other default CLI runs use
the legacy runner.
"Refused" means startup rejects the feature by name.

Milestones 5 and 6 exercise the streaming elements in the graph fixture.
Milestone 7 exposes the first subset through the opt-in archive CLI. Under
two applications the default ROCm CLI was to switch to the shared graph at
cutover. Since December 24, 2026 the cutover is the ROCm CLI becoming
[the one application](gpu-backend-one-application-plan.md#the-order), and
"AMD today" describes the AMD launcher, which ships until then. The M column
names the milestone as before. One feature row and one option row move, and
say so. The cutover gate at 8 covers every row with M of 8 or less, not
only the "Have" rows. A row marked with a dagger depends on how long a track
survives, which differs between NativeTracker and NvDCF; see
[Risks](#risks-and-known-limits).

| Feature | AMD today | M |
| --- | --- | --- |
| Recorded stereo sources: chapters, playlists, trims, mixed rate and resolution | Have | 5 keeps the source owner |
| Single-panorama playback, without stitching | Refused | 7 |
| Stitching from saved calibration: three blend modes, high bit depth, compact workspace | Have | 5 |
| Saved calibration with post-stitch rotation | Have, through the shared graph: the default CLI and the desktop select it when the launch's output is rotated. A launch at another rotation than the one the saved mask was made for drops that mask and the scoreboard corners and makes the mask again, as the NVIDIA launcher does | 5 |
| Detector FP32 and FP16, tiled inference, hockey roles, the `[1,N,6]` output contract | Have | 6 |
| Other detector output contracts | Refused | 6 |
| Detector interval other than every frame | Refused by the default CLI. The opt-in streaming CLI's detector passes by the frames `pipeline.primary-gie.interval` names, and its tracker predicts each track over them rather than measuring it from the image as NVIDIA's NvDCF does, and drops one whose box collapses; an interval of `runtime.amd.tracker.keep_lost_frames` or more, which is how long a track the detector missed may wait for the next detection, is refused | 6 |
| Detector BF16 and INT8, INT8 preparation | Refused | 9, if MIGraphX can |
| Field mask | Have | 6 |
| Geometric tracking | Have | 6 |
| Camera policy † | Have | 6 |
| Rink framing: anticipation, goal framing, adaptive zoom † | Refused by the default CLI. The opt-in streaming CLI frames through the shared play tracker | 6, with `vpplaytracker` |
| Telemetry recording (DriveGPT database) | The default CLI uses the shared play tracker for capture. Managed Play can publish the database by itself or alongside the requested video. | 6: a complete database from the harness that replays within tolerance. Publication at 7 |
| Telemetry-backed seek history | Missing in the default CLI. At a seek the opt-in streaming CLI gives the play tracker the camera a fitting recording of the game holds for the new place | 8, after seek |
| Program crop, tone, scoreboard camera | Have | 6 |
| Saved scoreboard overlay with bilinear filtering | Have | 6 |
| Scoreboard overlay with other filtering or sharpening | Refused. No native code has another filter or a sharpening: the shared cropper refuses them for the scoreboard camera on both backends, and the NVIDIA application does not read `rink.scoreboard.resize_filter` or `sharpen_amount` for the saved overlay. The two keys and the comments describing them stay in `configs/baseline.yaml`, which is byte-synchronized with HockeyMON's copy and is read by its producers too | Not applicable until an element has them |
| Watermark on Program and on the stitched archive | The opt-in archive CLI draws the Program watermark in the shared cropper, and the VA bridge of its stitched archive draws that archive's at encoder resolution. Both routes remain outside the default CLI | 6 and 7 |
| Watermark on the stitched preview | Missing in the default CLI, which has no Stitched preview. The opt-in streaming CLI's Stitched preview draws it in its bridge | 8, with the preview sink that draws it |
| Program and 4K Main10 HEVC; mobile 8-bit H.264 in MP4; managed publication | Have | 7 |
| Other codecs, containers and profiles | Refused | 7 for additional formats. `VaProgramSink` supports discard, preview, HEVC in MP4 and H.264 in MP4 |
| Interpolation `algo1`, `algo3`, `algo4` in the archive branches | Kernel and direct-to-VA conversion available. The existing CLI renders at archive resolution. The opt-in streaming CLI resizes its 4K and mobile branches from Program with each archive's filter | 7 |
| Audio: one source-linked track from one camera, with source start offsets | Have | 7 |
| Audio: independent file or ALSA input, routing | Refused | 7 |
| Stitched archive | The opt-in streaming CLI writes it. The default CLI refuses the sink | 7 |
| Running without rendering | Have | 7 |
| Running with a mandatory stage off | Refused | 7 |
| Encoded rink map overlay | Have. The opt-in streaming CLI draws it in each archive's bridge | 7 |
| Program preview with player boxes, normal-speed playback, pause, local seek † | Have | 8 |
| Normal-speed preview: a picture that comes late is drawn late | Have. A paced preview dropped late pictures, and skipped the ones behind them, until December 22: the paced NVIDIA sinks keep them | 8 keeps it |
| Ice-mask review | Have | 8 |
| Source camera player in the idle camera tabs | Have | 8 keeps it |
| Game ownership, recovery and forced release | Have | 8 keeps it |
| Stitched preview channel, with player boxes † | Missing in the default CLI. The opt-in streaming CLI shows it | 8 |
| Source preview channels | Missing in the default CLI. The opt-in streaming CLI shows each camera's picture | 8 |
| Diagnostic preview frame capture (`@capture-preview-frame`) and its receipt of the camera pair and crop | Have. The default CLI answers for Program; the opt-in streaming CLI and calibration playback answer for every channel they show | 8 |
| Play diagnostics † | Missing in the default CLI. The opt-in streaming CLI draws the play tracker's drawing on its Program and Stitched previews | 8 |
| Rink diagnostics | Missing in the default CLI. The opt-in streaming CLI tints the ice with the saved field mask on its Program and Stitched previews | 8 |
| Preview mini-map † | Missing in the default CLI. The opt-in streaming CLI draws it on its Program preview and on its Stitched preview | 8 |
| Diagnostic drawing: the three switches of the shared cropper and play tracker † | Refused by the default CLI. The opt-in streaming CLI gives them to those elements, and its cropper draws the tracked players' boxes on the Program picture | 8 |
| Five canonical drawing switches no native code reads: boundaries, all detections, trajectories, speed, ice mask | Refused when on | Not applicable until an element draws them |
| Runtime property controls, live tone controls, Pipeline tab | Missing in the default CLI. The opt-in streaming CLI takes the desktop's property commands, with them its tone sliders, the players' drawing command, and the Pipeline tab's requests. The scoreboard's corners stay refused; `scoreboard-reselect` opens the selector, and `stitched-output-epoch` is the desktop's rotation control | 8 |
| Terminal progress UI and its options | Both AMD runners draw the NVIDIA application's screen under `--progress-ui`, with its options. The opt-in streaming CLI's graph panel shows its graph | 8 |
| AMD package, installed runtime layout, installed `run.sh` | Missing | 8 |
| Automatic calibration, stitching calibration mode, reframe, and their CLI options | Fresh Program and Stitched-only calibration work. Both AMD GPUs and the RTX 4090 produced identical maps for saved leveling and projection edits with the same Hugin tool. Standalone clean passed with and without an expected generation. Every saved-view edit the desktop saves reframes on both AMD GPUs with the alignment kept ([table](amd-gpu.md#saved-view-edits-on-amd)). | 9a |
| Timed rink mask | The graph passed on both AMD GPUs. Normal CLI Play generated its timed mask and reached Program on the Radeon 780M. | 9b |
| Live rotation | Have, on the shared graph: the desktop's Rotation control turns a running Play through the NVIDIA transaction, and the stitcher makes the changed output's mask. Missing in the default CLI's own runner, which refuses the command | 9b |
| Rink map editor's mask assistance | Have. The editor starts the AMD CLI's mask run for a missing or stale mask, shows its progress and takes the mask after the same check as on NVIDIA. A stopped run and a failed run give the game back. | 9b |
| Stitching experiments, player frame scan, match editor | The desktop's candidates calibrate in their private games through the AMD CLI, replay in the dialog's Stitched preview and promote. The player frame scan runs in the AMD CLI, through the scan both applications share, and a Players candidate solves from the pairs it selected. The match editor's real-media check passes on both Radeons with the default screen capture; its `native-gl-front` capture is NVIDIA's. The distributed task still refuses every GPU stage on a ROCm profile | 9c |
| Interactive scoreboard selection and proposals | The shared graph selects, with the shared cropper and selector: at the first picture of a game without saved corners, with the corners the CPU proposes, and when the desktop's footer asks. The standard CLI plays a game without saved corners on that graph. The default runner draws saved corners and refuses the footer's two commands by name | 9d |
| Player analytics: pose, jersey, action, team, and their overlays † | Refused | 10. DINOv2-S/14 has standalone team results on both GPUs. Streaming team assignment is open. |
| Appearance tracking | Refused | 10. DINOv2-S/14 has hockey retrieval measurements. Reassociation through occlusions is open. |
| Browser preview and WebRTC | Missing | 11. Its target is an H.264 RTP encoder inside the graph, the first place AMD needs one |
| Exported jobs, `hstream-job`, `hstream-web-job`, distributed GPU stages, Stitched-only jobs | Missing or fenced | 8 for jobs that ask for an encode job and for `hstream-job`: `--encode-job` is the application's and comes at its cutover. 11 for `hstream-web-job` and the distributed stages |
| Cluster setup and node qualification, which require the NVIDIA runtime | NVIDIA only | 11 |
| Highlights, Camera Experiments † | Disabled | 11 |
| Original-camera replay, in Camera Experiments, of a database the streaming runner recorded | Refused | 11. The refusal is on the archived launch envelope, so an NVIDIA desktop refuses it too. Panorama and metadata-only replay of the same database are not refused; `docs/amd-gpu.md` says what differs |
| RTMP, RTSP and YouTube outputs; USB and RTSP live inputs | Missing | 11, with the mux's deadline mode, which the lossless patch turns off |
| `RENDER_DRM` | Jetson only | Not applicable |
| TensorRT helpers for the HockeyMON Python backend | NVIDIA only | Not applicable |
| CSI capture | Jetson only | Not applicable |

The NVIDIA CLI options originally missing on AMD. Braces abbreviate
separate options.

| Options | M |
| --- | --- |
| `version`, `version-all`, `dump-pipeline-dot`, `gpu-id` | 7 |
| `settings-overlay`, which applies a bounded YAML overlay | 7, available in the shipped AMD runner |
| `clip-end-time`, a source time whose distance from the start is the run's length | 7, available in the shipped AMD runner |
| `input-uri` | 7 for a single panorama; 11 for a live source |
| `stitch-rotate-degrees` | 7, available in the shipped AMD runner. A value that differs from the saved mask's rotation drops the rink mask and the scoreboard polygon and makes the mask again at the launch; where it draws or reads the board and has no scoreboard camera, the Program that follows asks for the polygon again |
| `show-stitching`, `show-playtracker`, `show-scaled`, `ui-preview-realtime`, `source-render-window-ids` | 8. `show-scaled` is available in the shipped AMD runner, for Stitched calibration playback |
| `headless-render-video`, which keeps render audio routing without a window | 8 |
| `progress-ui`, `progress-bar-lines`, `progress-ui-{lines,refresh-ms,start-threshold,graph,no-graph,no-capture}` | 8, available in the shipped AMD runner |
| `stitching-calibration-only`, `force-reconfigure`, `clean`, `clean-from-control-points` | 9a, available in the shipped AMD runner |
| `stitching-calibration-with-ice-mask` | 9b, available in the shipped AMD runner |
| `stitching-materialize-selected-frames`, `stitching-player-scan-{output,reference,playback-start,interval-ms,frame-count}` | 9c, available in the shipped AMD runner. Nothing shipped starts a materialization there yet: the distributed task refuses GPU stages on a ROCm profile and exported GPU jobs are open. It ran on the RX 9060 XT alone, through a stand-in runner |
| `int8-sample-{output,count,width,height}` | 9, with INT8 preparation |
| `encode-job`, `web-preview-run-id` | 8 for `encode-job`, with the one application; 11 for `web-preview-run-id` |
| `tiledtext` | Refused by name: it belongs to the sample tiler, which is out of scope |

The application has 58 options. On AMD they exist from unit 22 of
[the plan](gpu-backend-one-application-plan.md#the-order), in milestone 7,
and each is refused by name until its row is delivered. The AMD launcher
names 41 of them and gains no more.

Two ordering notes. The shipped default for the rink mask is one second before
the end of the recording, so automatic calibration at 9a cannot play Program
until 9b; the two are delivered together. Stitched-only jobs need 9a's
calibration-only graph and 11's jobs.

Sample elements with no product path are out of scope: `nvdsanalytics`,
`nvmsgconv`, `nvmsgbroker`, `nvdewarper`, `nvspot`, `nvaisle`, `nvbboxfilter`,
`nvsegvisual`, `nvinferserver`, `nvinferaudio`, `nvmultistreamtiler`,
`nvdsosd`, secondary inference, `ds-example` and `hm-image-meta-merger`.
`configs/ds_hockey_app_config.yaml` disables each; the packaged sample
`configs/deepstream/deepstream_app_config.txt` enables tiler and OSD.
Configuration that asks for one on AMD is refused by name.

## Milestones

The following entries define the scope and acceptance criteria of each milestone.
The [December status](#current-status) records delivered subsets.
The AMD launcher stays tested through cutover.

1. **Runtime discovery.** The CLI and the desktop select the private VA
   runtime and MIGraphX core themselves. Done.
   **1b. Build isolation,** as separate PRs with different gates:
   - the output-directory suffix. Done;
   - the reference run. Done: `docs/reference-run.md` and
     `scripts/reference_run.py`;
   - the target kinds, their check, and with them the set that builds on
     `rocky`. Done: `bazel/backend.bzl`, `scripts/check_target_kinds.py`,
     `make build-rocm` and `make test-rocm`;
   - the licence check, with its two exceptions and their consumers listed
     from the configured build, data and runfiles included. Done:
     `bazel/licence.bzl` and `scripts/check_licence_tags.py`. One exception
     has ended since, with the desktop's clean helper, and the other with
     unit 7 of the one-application plan, which rebuilt its file;
   - the provenance audit of every file that set compiles, and its outcomes.
     Done: `docs/gpu-backend-provenance-audit.md`. The ten sample-derived files listed in
     `LICENSING.md` are admitted with the bundled MIT notice.
2. **The base library on AMD.** The pin with its manifest, sync script and
   check, and a test on NVIDIA hosts that the pinned files equal the installed
   SDK's where the versions match; the build of the metadata library, glue and
   helpers; the six first-party functions, with the transform limited to
   same-format scale and crop of four-byte formats; the mux and demux from the
   pin; the portable SDK name; the behaviour suite on both backends; the mux
   and demux tests on both, with a test-only element that uploads raw frames
   into surfaces on AMD, since the converter arrives at milestone 4. No plugin
   changes. Done, but for the cases `docs/gpu-backend-element-contracts.md`
   lists as still owed. The mux recipe arrived as a second copy of NVIDIA's
   and the PR that followed replaced both with one macro. NVIDIA's outputs
   stayed hash-equal through it, except for the first line of the five
   patched sources, which now carry the manifest's notice.
3. **Portable foundations.** The libraries plugins sit on lose their fences,
   bottom-up, and their tests run on AMD: `common:status` and
   `common:surface` have lost theirs; `gst_cc_plugin`'s portable mode is done; the
   four kernels are moved; the conversion kernels and the NPP
   equivalents, which are written; the HIP kernel compilations in the
   sandbox, which is done.
4. **AMD edge elements,** each with its conformance suite: the import facility
   first, with `hmrinkmap`, the scoreboard camera and the legacy renderer
   moved onto it, which is done; then the converter's two modes, the HIP to VA
   conversion, the sink bridge, and the interpolation names this milestone
   owns. Which source of colour information is authoritative is settled here
   and tested with an input that is not BT.709. Proven in a small graph:
   decode, convert, batch, unbatch, bridge, encode. That graph uses a batch of
   one; batches of two and mixed sizes are exercised without the encoder until
   the stitcher arrives.
5. **The streaming graph, in a harness.** `VaStereoVideo` into `appsrc`,
   convert, batch, `hmstitcher`, fake sink, driven from a private copy of a
   saved calibration. The source pump, the seek driver and the stitcher's
   configuration are libraries; the harness only calls them. The parts of the
   first-party structural file that the mux and the stitcher need are written
   here, and each element of milestone 6 brings its own. The
   lifecycles and the parts of the source contract that a stitch-only graph
   can show are tested here; the camera policy's and telemetry's parts follow
   at 6.
6. **The Program path, one element per PR:** `hminfer`, which also attaches
   the detection snapshot; the field-mask shell, which requires an existing
   mask until 9b can make one, and for which `//src/libs/stitching` must be
   portable by now; `hmtracker`, with a fixture
   for the frames the detector skips; `vpplaytracker` with rink framing and
   telemetry recording, the harness sending the outcome event and
   finalisation; `playcropper`. The old AMD camera path is the reference for
   the new one: both wrap the same policy, so the rectangles must match. The
   change that stops videoprep carrying `GstParentBufferMeta` onto its output
   is one of these PRs, under the plugin gate with both NVIDIA memory profiles
   and a Jetson hardware run. The reference run's graph goes through the
   harness at the end of this milestone, into milestone 4's bridge and the 4K
   sink, with the harness timing frames itself, since the progress records are
   the application's. That is an early reading of the frame-rate floor, not
   the gate, which stays at cutover.
7. **The one application, and outputs.** By
   [the plan](gpu-backend-one-application-plan.md#the-order), units 1 to 26:
   the application's files replaced or rebuilt, with which the licence check
   loses its last exception; the session comparison, the split of the
   application's library and three fenced libraries made portable; the
   eleven cuts in the shared NVIDIA files, of which the two for preview and
   for the seek can wait for milestone 8; then the application linked for
   AMD with sides that refuse by name, and its configuration, sources,
   detector, mask and tracker, sinks and audio on AMD.
   The features are the ones this milestone had: archives, audio, publication
   including the telemetry database and telemetry's application half,
   watermark, encoded rink map, single-panorama playback, runs with a stage
   off, and the options this milestone owns. What was built for it under two
   applications, the opt-in streaming CLI with its archives and the
   configurator's guard, ships in the AMD launcher until cutover. The
   configurator's split, a first-party reader of its document and first-party
   structural files are not written.
8. **Preview and control,** then the **cutover gate**, units 27 to 33 of the
   plan, with seek after preview:
   - Every row with M of 8 or less passes in the one application, the
     "Have" rows among them, including ice-mask review with the lifecycle
     test's `review_sigint` and `review_sigterm` cases, which its default list
     omits.
   - `amd_program_lifecycle_test` and the `HSTREAM_UI_E2E_AMD_*` cases run
     against it. The desktop case expects "GPU preview unavailable" for the
     Stitched channel today; it is parameterised by runner, so the legacy
     runner keeps that expectation and the streaming one expects the channel.
     The parameter is `HSTREAM_AMD_PROGRAM_RUNNER`, which the standard CLI and
     the case both read.
   - The frame-rate floor holds on the reference run.
     [The December 22 measurement](#the-desktops-cases-on-the-shared-graph)
     is from the build tree.
   - The package is the list in `scripts/make_deb.sh` with each entry marked
     included, ported or absent on AMD: the CLI, the desktop, the experiment
     task, the runtime plugins, the base library, `hstream-process-guard`,
     which the desktop needs, `hstream-finalize`, the runtime worker; the
     TensorRT helpers are absent, and `hstream-job` is in, since the one
     application takes the encode job every script it exports asks for. It builds on a
     host with no NVIDIA SDK, carries no tagged file, carries NVIDIA's
     Apache-2.0 licence text and the notice for the pin, and every library it
     needs resolves inside the package or on a stated list. The NVIDIA
     package gains its own notice here, for the SDK sources its mux and demux
     are built from.
   - From the installed package on a clean host: `hstream-cli --version`,
     `run.sh` on a game for a few seconds, and a managed run through
     `hstream-finalize` that publishes and cleans up. Runtime discovery finds
     the private runtimes at their installed location, which milestone 1 does
     not search.
   The one application then becomes the ROCm CLI.
9. **Calibration family,** as deliveries a to d above, a and b together. Live
   rotation comes with 9b, because a changed output generation regenerates the
   mask. On December 6 the owner moved a and b ahead of the cutover gate of
   milestone 8; [Stitching calibration on AMD](#stitching-calibration-on-amd)
   has what is there and what was run. Of the order planned then, the AMD
   patterns for `CalibrationFailure` remain
   ([Risks](#risks-and-known-limits)). What is delivered runs on the AMD
   launcher's own staging. The one application gets the family from its own
   stage flow at unit 30, and the launcher's staging goes at unit 34.
10. **Analytics and appearance tracking,** after its manifest, through the
    application's analytics bin once that has an AMD side.
11. **Browser preview, jobs, cluster setup, Highlights, Camera Experiments,
    live I/O.** The browser overlay painter needs GL to GPU, which EGL DMA-BUF
    import does not give; a linear GBM render target imported like a VA
    surface is spiked before this milestone is committed.
12. **Retire the AMD launcher,** unit 34: both of its runners,
    `AmdPipelineApp.cpp`, the loop of `StreamingProgram.cpp`, its
    configuration resolvers and its second calibration staging, 14,320 lines
    with the default runner's graph. The element shell that `hmrinkmap` uses
    on both backends, the detector that `hminfer` runs and the clean that
    starts no runtime are not part of that. What became a seam's AMD side stays, and so do the VA fixes:
    `EncodedColorimetry`, render-node
    selection, the unused-stream valves, the `vapostproc` NULL cycle and the
    seek-prefix discard in `VaVideoReader`.

Milestones 7 to 11 keep their feature lists. Their work is the plan's: each
feature's elements and its seam become available on AMD, its refusal is
removed, and the shared application code is what runs it. Jobs that ask for
an encode job move from 11 to 8. Milestones 1 to 6, and 9 as far as it is
delivered, were built under two applications and stand.

## Risks and known limits

- **The six functions are written against a closed library.** What the SDK's
  surface library and pool do is known from their headers, from disassembly
  and from behaviour, not from source. The contract states only what
  first-party code relies on, and the suite runs on both backends, so a
  difference fails on the backend that differs.
- **NVIDIA's binaries may not match its sources.** The trial and the contracts
  assume they do. Every statement checked so far agrees: the locking, pool
  growth, the copy's parent table and the carried input metadata are the same
  in the 9.2 binaries and the 9.2 sources. The behaviour suite keeps checking.
- **AMD carries NVIDIA's names.** `memory:NVMM` and `NVBUF_MEM_CUDA_DEVICE`
  mean HIP memory there. Decision 1 states each meaning once, and the cost is
  a line in `docs/amd-gpu.md`, against 878 edits avoided.
- **The pin is third-party code in the tree.** 72 files, 22,364 lines. They
  are never edited in place, the manifest check proves it, and an update is a
  deliberate re-pin with the behaviour suite as its gate.
- **Colour information does not all travel in the surface.** The mux drops
  colorimetry and chroma siting from its caps, the pool names packed 10-bit
  RGB as 709 whatever the caps say, and videoprep writes `bt709` on its
  high-bit output on the SDK path. An RGBA surface cannot say which primaries
  and transfer it holds. The AMD converter attaches per-frame colour metadata
  that survives mux and demux. The camera-to-HEVC test checks BT.2020, and
  equal-colour stereo inputs retain their colour through stitching.
  Mixed-colour stitched output still needs a policy.
- **The metadata library is less thread-safe than its lock suggests.** Adding
  to a frame from two threads at once can lose an entry, and a deep copy does
  not keep an object's parent in the usual order. Both are DeepStream's own
  behaviour, on both backends, found by reading its source and confirmed
  against its binaries. Nothing in the plan depends on the stronger reading,
  and the contracts now state the real one.
- **A later DeepStream may move.** NVIDIA hosts follow their installed SDK and
  AMD follows the pin, so the two can differ by a version, as desktop and
  Jetson already do. The portable sources must compile against both, which
  the gates check.
- **Until cutover there are two applications, and three AMD code paths.**
  Two graph builders preserve today's divergence, because important behaviour
  lives in orchestration and lifecycle. One application confines that to its
  seams, but only once the AMD launcher is retired. Until then the default
  runner, the shared graph and the one application pass the same lists, and
  the launcher's hardest-won behaviours are earned a second time.
- **The AMD source and the order of a run are driven by their caller, and
  the application drives by a pipeline.** The NVIDIA application is a main
  loop over an asynchronous pipeline. The AMD launcher's loop serves
  commands, reads a pair and pushes it on one thread, and a pause, a seek
  and the end of a run are steps of that loop. Under one application the
  stereo source needs a thread of its own, and those three arrive as state
  changes and messages. The outputs are closer: each has a thread already
  and posts its failure to the graph's bus. What they gain is an end of
  stream and a pause carried from the application's pipeline to their own.
  [The plan's risks](gpu-backend-one-application-plan.md#risks-and-what-would-make-this-wrong)
- **Cutting seams in `PipelineApp.cpp` and `deepstream_app.cpp` can regress
  NVIDIA.** Eleven units do, for 322 places a search of the four shared
  files finds, and eleven is a floor: a place the search cannot see is one
  more cut. The
  configurator guard, the budgets and
  [the session comparison](session-comparison.md) exist: unit 8 of the plan
  wrote the last before the first cut. It holds what the application prints
  and leaves behind, and no picture; its page lists, unit by unit, what a
  recording shows of a cut and what it does not.
- **Residue.** By the plan's tables, which are of `a565d5625`, against the
  pinned commit's `src/` and by runs alone, 356 lines of the 51 files to
  rebuild came with a file's first commit and are in no release read: 290
  in `deepstream_dsfieldmask.cpp`, 6 in `PipelineApp.cpp`. So did 4 lines
  of the application's structural file. The units proceed on the reading
  that this text is the owner's. Each lists its own lines in its
  description, where he can read them, and since December 25, 2026 its
  pull request is merged once its review rounds are complete
  ([the plan's record](gpu-backend-one-application-plan.md#december-25-all-the-units-their-merging-and-performance)).
  Another 72 lines are in an earlier release and not in 9.2: one takes
  9.2's text only where NVIDIA's object stays equal, and otherwise stays
  and is listed. The reading stays his to overrule at any unit: a file
  whose list he does not accept is rewritten or stays on NVIDIA's side.
- **Videoprep shares code with the MIT dewarper.** 17% of
  `gstvideoprep.cpp`'s token runs occur in `gstnvdewarper.cpp` and comprise
  28% of the dewarper's runs. The owner accepted the 7.1 and 8.0 dewarper
  as provenance. The portable shell now loads the shared stitcher on AMD.
- **Appearance, precision and application ownership.** The redistributable
  DINOv2-S/14 candidate has standalone hockey retrieval results. Streaming
  appearance tracking and team affiliation still need qualification. BF16
  and INT8 require MIGraphX validation. Milestone 7 follows the
  one-application plan from December 24, 2026. Until its cutover the separate
  AMD launcher ships under the existing source permissions.
- **MIGraphX and Mesa.** On ROCm 6.4.1 the GPU module's LLVM collides with
  Mesa's; the private core fixes it and milestone 1 selects it. MIGraphX 2.19
  built without MLIR exports no LLVM symbols and passes the interop tests
  unpatched. Both startup orders now compile and run a model, draw with a
  GLES shader on the same device and check the inference and pixel results.
- **The import facility is qualified on two drivers.** A driver that cannot
  keep an import across uses runs `per-use` and pays a device-wide wait per
  frame. A driver not yet seen runs the import suite before it is trusted.
- **Memory.** 6,308 MiB of 8 GB at the design baseline with one archive, and
  6,777 MiB of the card's 8,144 through the shared graph on December 22
  ([the measurement](#the-desktops-cases-on-the-shared-graph)). By arithmetic every
  archive and analytics together need 10 to 13 GB. The single-source cropper
  also writes an intermediate Program frame that today's AMD path renders
  straight into the encoder's surface: 126.5 MiB for one buffer at 7678x4320,
  and 380 to 886 MiB at the structural and compiled defaults of three to
  seven. The mux adds a wait of its own: a camera can have three buffers in
  front of it, a gigabyte of 8K at the converter's default of four.
- **The Radeon 780M** ran the current path at about 2 fps. Its host, `rocky`,
  is the check that AMD targets build without an NVIDIA SDK, and it runs the
  AMD hardware tests as `ripper` does.
- **Tracker parity is functional.** AMD tracks will not match NvDCF's. NvDCF
  is a visual tracker that keeps a lost target for 51 frames in the shipped
  profile; `NativeTracker` uses metadata only, keeps one for 30, and never
  reports a predicted position for a lost target. The rows marked with a
  dagger in the feature table inherit that difference: the camera policy,
  rink framing, the preview's boxes and trajectories, and the analytics that
  accumulate over a track.
- **Jetson is only built** in the gates, while its EGL paths sit in plugins
  being single-sourced. A Jetson hardware run is added for the PRs that touch
  those paths.
- **`CalibrationFailure` classifies by CUDA and SDK log text.** Calibration
  runs on AMD since milestone 9a, and AMD failures still have no patterns of
  their own.
- **Web.** The workflow kernel hard-codes NVIDIA GPU stages and is mirrored in
  HockeyMONWeb, and the precision catalogue is in the generated contract.
  Milestones 9 and 11 owe companion PRs there.

## Alternatives considered

- **A first-party batch layer, `hm::batch`.** Revisions 1 to 4: aliases to the
  SDK's names on NVIDIA and structs written here on AMD. It renames 878 uses
  in 76 files behind an object-comparison gate, and reimplements 117 names,
  metadata semantics included, from disassembly. Its one advantage is AMD
  headers without NVIDIA's names. Dropped for Decision 1, which changes no
  NVIDIA object and gets the metadata semantics by compiling them.
- **Fetch the pin at build time** instead of copying 72 files. No third-party
  code in the tree. The pin check and the licence scan would then need the
  fetched files, a re-pin would no longer be a diff a reviewer can read, and
  the build would depend on a young upstream repository staying where it is.
  It remains the fallback if copying is refused.
- **Build more of NVIDIA's elements for AMD.** `gst-nvinfer` is TensorRT
  throughout. `gst-nvtracker` is published, and DeepStream 9.2 installs the
  NvDCF library's source under Apache-2.0 as well, 53,808 lines; it needs VPI,
  which is closed, cuFFT and TensorRT. Porting it would make AMD's tracker the
  same algorithm as NVIDIA's. That is a project of its own and is not planned
  here; it is recorded because nothing else would close the tracker gap.
  `gst-nvvideoconvert` needs far more of the transform library than our own
  converter does.
- **Keep adding features to the AMD application as it is.** Every feature is
  written twice.
- **Two applications.** Route 2 of Decision 4, followed until December 24,
  2026. It needed no decision, and it delivered the AMD launcher, the shared
  elements and the shared graph. Every feature's application half is written
  twice, and two graph builders drift. Dropped on the owner's answer to
  question 1. What it built ships until the one application's cutover.
- **A new accessor API over both backends.** Cleaner in isolation. It rewrites
  878 NVIDIA uses semantically, each a regression risk, for no gain in AMD
  capability.
- **A separate AMD converter element.** No risk to the Jetson path, at the
  cost of a second property surface that must be kept identical by hand.
  Rejected in favour of one element and a Jetson hardware run for its PRs.
- **Encoders inside the AMD graph.** Nothing needs one through cutover, and
  `VaProgramSink` is qualified. The browser preview at milestone 11 is the
  first that does.

## Open questions for the owner

The owner answered question 1 on December 24, 2026, accepted the source
provenance in question 2 and requested a redistributable model for question
3.

1. **One application or two?** That is: may the tagged files be replaced by,
   or rebuilt on, the Apache-2.0 files DeepStream 9.2 ships, and then compiled
   for AMD? `docs/gpu-backend-provenance.md` lists each file with its closest
   sample and the share. Yes means route 1. No, or no answer, means route 2.

   **Answered on December 24, 2026: "one application", and then "i want one
   application".** The owner was shown this question with the two routes of
   Decision 4 side by side and what each needs from him. For one application
   that was: "Your decision, including code that is in neither the 9.2 file
   nor identifiably ours". He said nothing more. Route 1 is followed from
   that day. Every milestone merged before it followed route 2.
   [The plan](gpu-backend-one-application-plan.md) says what the answer
   starts. It left ten things to him, the first being what his answer
   covers of that code, which is not read into the two sentences. Shown the
   ten the same day, with a recommendation beside some of them, he answered
   "do what you think should be done", and then "do what you think should
   be done wrt 1-10".
   [The ten choices](gpu-backend-one-application-plan.md#the-ten-choices-and-how-they-were-made)
   are the plan's own, made on that word, and each is his to overrule.
2. **Which untagged sample-derived files may AMD compile?** The owner
   accepted the DeepStream 7.1 and 8.0 MIT sample provenance for ten files.
   [LICENSING.md](../LICENSING.md#deepstream-mit-sample-material) lists
   them with their bundled notice. The audit records which other files
   stay NVIDIA-only or require replacement.
3. **Appearance model selection.** The owner requested a redistributable
   alternative qualified on both backends. The first candidate is Meta's
   DINOv2-S/14. [Qualification results](appearance-backend-qualification.md)
   record the graph conversion, hardware and hockey measurements.

Revision 5 made one assumption that is the owner's to overrule, and it is two
permissions. That NVIDIA's Apache-2.0 sources may be compiled for AMD: without
it the design returns to revision 4's first-party batch layer. And that they
may be copied into this repository: without that alone, the same files are
fetched at build time by the manifest, under a megabyte with a hash for each,
and nothing else changes.

## Review record

Round 1: seven reviewers, all "agree with changes". What changed in response:

- Import VA frames in the converter, not the batcher; new conversion kernels;
  `PreviewTexture.cu` stays NVIDIA-only.
- The batch layer on AMD is one shared library with a behaviour suite.
- The contract is a measured inventory, not "about seventy" names.
- Build rules: three target kinds, bottom-up fences, a platform suffix.
- A feature table, a cutover gate that keeps what AMD has today, and a
  reordered plan with the streaming graph before plugin ports.
- The application layer was redesigned around the NVIDIA-tagged files.

Round 2: the same seven, all "agree with changes". What changed:

- The inventory was wrong and is fixed. Every count now comes from its report.
- Contracts moved to their own document.
- VA imports are cached; the source side has a contract and seek is defined by
  postconditions.
- The application section publishes the split with sizes and makes the
  configurator the shared producer.
- The licence limit covers shipped files and is checked by the build.
- Validation has a fixture protocol, concrete comparators and a defined
  reference run.

Round 3: the same seven, all "agree with changes". None disputed the
architecture or the order. What changed:

- Two contract statements were the opposite of what the SDK does, and were
  corrected from its binary.
- Lifecycles are three sequences instead of one five-step order.
- The import cache is a library facility for every VA importer.
- The source contract gained the scoreboard camera's timeline, per-buffer
  orientation and chapter identity, and the pause rule.
- Sinks stay the existing first-party ones behind an `appsink`.
- The plan audits sample-derived files instead of claiming to need no answer.
- The reference run is a manifest with defined measurement, and its AMD floor
  is measured: 5.25 fps, not 16.3.

Round 4: the same seven. Four agreed; three agreed with changes, all to the
documents and none to the architecture. What changed:

- **The provenance measure under-reported.** It compared lines, and reformatted
  copies hid from it. It now compares token runs, and the text that called the
  tagged files "mostly written here" is replaced by the numbers above.
- **The licence check's exceptions** are two files, with their consumers and
  one end date before the package gate.
- **Metadata concurrency** is stated as what it is: the API's operations are
  serialized, a caller's list walk is not.
- **The sink bridge has a contract**: who owns the pool and the thread, how
  audio is bounded against video, and how a seek wakes it.
- **Every missing CLI option, every interpolation name and `RENDER_DRM`** has a
  row.
- **The benchmark** is a measured floor whose reproducible manifest is still
  owed, with its noise from the unrounded results.

During round 4 the facts in [What NVIDIA publishes now](#what-nvidia-publishes-now)
were found and tried. Revision 5 is the result: Decision 1 is new, the AMD
batcher of revisions 2 to 4 is gone, the rename and its gate are gone, and the
application question is put to the owner as one application or two.

Round 5: the same seven, on revision 5. None disputed the new base; one
agreed outright and six agreed with changes to the documents. What changed:

- **Two statements about the metadata library were wrong**, and building the
  first test against NVIDIA's source showed it at the same time the reviewers
  did. Adding metadata is not atomic, and a copy keeps an object's parent only
  when the parent was added after it. The contracts state what the source
  does, and the suite tests only what holds.
- **Route 1 was undersold.** It is not a table of element names: AMD's sources
  and sinks stay first-party owners, so the NVIDIA application would gain
  seams for sources, audio, sinks, seek and pause, and it calls more of the
  SDK than the portable tier does.
- **Rows at milestones 5 and 6** are delivered in the harness and reach users
  at cutover, and the cutover gate covers every row up to 8. What drives the
  graph in the harness is written as libraries both routes call.
- **The field mask on AMD** is a first-party shell over the untagged library,
  because the play tracker and telemetry need the payload it attaches.
- **The six-function count is scoped**: the portable tier, on x86-64, proved
  by the link. A probe of NVIDIA's own preprocessing library was counted as
  portable and is not.
- **The provenance wording** speaks of overlapping runs, not identical files or
  authorship, and quotes each figure from the column it comes from.
- **The pin**: why it is copied, what Apache-2.0 asks of the tree and the
  package, the changes the build applies, and a fallback that fetches the same
  files if copying is refused.
- **The sink bridge** ends a branch in a first-party handoff sink, not
  `appsink`, which keeps the last buffer it handed out and so would stall a
  pool of one, and which a flush does not wake. It says how a seek reaches the
  bridge in each of its waits, when a buffer's generation is taken, and where
  a frame's time comes from. **Batching** says what `batchSize`, the batch's
  timestamp and the system timestamp really are.
- **Gates**: a fallback that could not be met is gone, "NVIDIA deliverables"
  is defined, every kind of PR has a row, and the ROCm test set waits for the
  tags that make it mean something.
- **Colour information** across the graph is a named risk with a milestone.

Round 6: the same seven, on revision 6, asked only whether anything must still
change before work proceeds on it. Three agreed outright. Four agreed with
changes to the text, all applied:

- **Measured, not argued.** Three statements rested on reading source: a
  transform is complete when the call returns even on a stream the session
  names, session parameters are per thread, and a pooled buffer shared without
  a parent meta is freed and allocated again. Each is now a case that runs
  against NVIDIA's binaries on x86-64 and on the Jetson, and against the AMD
  build. All hold. One difference showed and was fixed: the SDK refuses
  session parameters for a GPU that does not exist.
- **Surface statements carry their platform.** The default memory type, the
  default compute mode and the row padding are the SDK's on x86-64; a Jetson
  differs in all three.
- **The handoff sink** parks its buffer on a pause and offers it again in
  PLAYING; only a flush or a change to READY withdraws it. Milestone 4 carries
  four more points about the base class it sits on.
- **The structural-configuration gate** asked for an installed package three
  milestones before one exists. It is split.
- **Apache-2.0**: a patched copy says so in its own first line, and each
  package's notice describes what that package contains.
- **The manifest** names every definition and patch the build applies, and
  the check holds the build file to it.
- **Numbers** that had drifted from the generated reports are corrected.

The four reviewers who had asked for changes then checked them. None reopened
the design. Two found defects in the milestone-2 code and its tests, all
fixed on that branch before it is proposed:

- The AMD `NvBufSurfaceCopy` returned before a device-to-device copy had run.
  It waits now, and a build without the wait fails the suite 20 times in 20
  on both ROCm releases.
- The completion case read its result back on the default stream, which waits
  for other streams and so could hide an SDK that used one of its own. It now
  asks the named stream whether it is idle and reads through a stream that
  waits for nothing. NVIDIA's binaries pass it, for the transform and for the
  copy, on x86-64 and on the Jetson.
- Four observations the suite printed are asserted: what the pool does with a
  shared buffer, that refused session parameters leave a thread's own, and
  what a copy does with a partial count and with surfaces of different sizes.
- The manifest check read the build file as text, and missed a flag in single
  quotes and a patch whose invocation had been deleted. The build now applies
  the patches from the manifest itself, and the check reads the file as
  syntax.
- The notice guard accepted a first line that was not the comment's start;
  the notice was not in the manifest; four patches had no head.
- The check for a second base library belongs where plugins are loaded, not
  after `gst_init`.

The first review of the pull requests found no fault with the design. It
found more in the milestone-2 code, fixed there: a row length that wrapped at
32 bits, a pool that kept its first buffer when its second could not be
allocated, a `size` parameter that was ignored, an exception that could cross
the C interface, and several ways the build file could change a pinned copy
or set a definition without the manifest's check seeing it. A new test of a
transform after a failed allocation found one more: the runtime's stale error
was taken for the launch's. In the report generators it found that a match
could be dropped when a larger file failed the thresholds a smaller one
passed, which had hidden one untagged file, and that a declaration holding a
lambda could be read as a definition; neither changed a count the design
quotes except the share of tagged runs found in the SDK, 53% and not 52%.

