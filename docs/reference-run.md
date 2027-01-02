# The reference run

One fixed piece of work for measuring how fast Program processing is and how
much GPU memory it takes. A change is held to its base on this run, and a
backend to its own earlier result.

It is one recording, one output and one host for each backend. It says nothing
about another game, another set of outputs or another GPU, and
[GPU throughput and occupancy](gpu-throughput.md) is where kernels are
profiled.

## The run

- Program processing of 60 seconds of one recorded game, starting 60 seconds
  in. Two 7680x4320 cameras are decoded, stitched into a 12348x3258 panorama,
  searched for players, tracked, and cropped into Program by the camera.
- One output: the 3840x2160 Program archive, `ENCODE_PROGRAM_4K_FILE`, with
  the recording's audio, written to a local disk.
- Telemetry off, no preview, not paced to the clock.
- No user configuration.

## Inputs

The recording and its calibration are not in the repository. They are 154 GB
and 1.3 GB. `scripts/reference_run_inputs.sha256` lists every file by SHA-256,
by its path under the game's directory, so that whoever holds them can tell
they are these:

```sh
cd GAMES/GAME && sha256sum -c REPOSITORY/scripts/reference_run_inputs.sha256
```

That reads all of it. The run decodes only the first chapter of each camera
and opens the others for their headers.

| What | Files | |
| --- | --- | --- |
| Recording | `GX010106.MP4` to `GX070106.MP4`, the right camera, and `GX010107.MP4` to `GX070107.MP4`, the left | Two GoPro cameras, seven chapters each, 87 minutes. HEVC Main 10 at 7680x4320 and 60000/1001 frames per second, about 117 Mbit/s, with AAC stereo |
| Calibration | The files in `_hockeymon/` | Generation token `566d09086e8fc297452196ba7869e3c9f27806e219f35351ef2eb628981b3965`: the Hugin project, the NONA maps, the seam and the rink masks. `config.yaml` is the game's saved configuration |
| Rink-mask input | `_hockeymon/rink-mask-input/624b2cf8…17c90/` | The stitched frame the rink mask was made from. Without it NVIDIA makes the mask again before Program starts, and the one it made on an RTX 3060 Ti was not byte for byte this one |
| Camera file | `_hockeymon/hstream-ui/play_tracker_config_ae4a655e-….yaml` | The play-tracker settings `config.yaml` names |

One file belongs to the calibration and is not in the list:
`_hockeymon/stitching_generation_id`. A copy of the game has to have it.
Without it the applications give the calibration another identity than the
token above, and the saved rink mask, which names that token, is refused.
It cannot be hashed, because beside the token it records each artifact's inode
and times as a fast path: it differs from copy to copy, and the applications
rewrite it when they first open one. Its token is the one above, and its last
line is `51ccd94c826d831d678118a2a764e8dc791d36550f1111f42ce33c15c6825f6a`.

`manifest.json`, which is the game's inventory, and the locks and journals are
not in the list either. A run writes them, and a copy needs none of them.

A game is a directory under a games root. The chapters can be hard links. Each
backend gets a copy of its own, since a run claims the game while it has it.

The AMD application leaves every listed file as it was. The NVIDIA application
saves `config.yaml` again as it starts, with the same values in other bytes,
so check a copy before its first run: afterwards that one file no longer
matches.

## Configuration

The run's settings come from four places:

1. the configuration the application was built with: `configs/baseline.yaml`,
   the structural `configs/ds_hockey_app_config.yaml`, and the files those
   name, which here are the detector's `configs/config_infer_yolov8_hockey.yaml`
   and, on NVIDIA, the installed SDK's tracker file;
2. the game's `_hockeymon/config.yaml` and the camera file it names;
3. `scripts/reference_run_user_config.yaml`, which is a user configuration
   with nothing in it. `HSTREAM_USER_CONFIG_SNAPSHOT` names it, so both
   applications read it in place of `~/.hstream/hstream.yaml` and
   `~/.config/hstream-ui/defaults.yaml`, and the result does not depend on
   whose account measures;
4. the command line below.

The measuring script keeps the caller's environment out of it. The command
gets `HOME`, `PATH`, `USER`, `LOGNAME`, `LANG`, `LC_ALL`, `TMPDIR` and
`XDG_RUNTIME_DIR` from the caller, the four variables the command line sets,
and nothing else. So none of the variables that tell an application where its
configuration is reaches it, `HM_CONFIG_ROOT`, `TEST_SRCDIR` and
`BUILD_WORKSPACE_DIRECTORY` among them. Each application then finds its
configuration from where its executable is, which is the configuration it was
built with, for a base as much as for a head.

What the two applications make of that today. The detector's engine, the
memory profile, the bitrates and the frame counts are from their output and
from the archives they wrote, and what is drawn is from a frame of each. The
rest is from the configuration and the code that reads it:

| | NVIDIA, on monster | AMD, on ripper |
| --- | --- | --- |
| Detector model | `hm_crowdhuman_yolov8_m_1984_736_epoch90-4b701af53e11cd79.onnx`, SHA-256 `4b701af53e11cd79dbdd011c3169aaed70dd0fb09a2a0d1da4a9e6c71028b01f` | The same |
| Detector precision | FP32, a TensorRT engine for batch 2 | FP32, a MIGraphX program, cache entry `231111c86a5242f8c4a0932666753e058644bc91f0f38ab89038462aca874e2b` |
| Memory profile | `runtime.gpu_memory_profile: auto` gives the standard profile on a 24 GB card. A card of 8 GB or less gets the low one: an FP16 detector at batch 1 and smaller pools | Not read. The stitch workspace is the compact one, which is the baseline's `runtime.amd.compact_stitch_workspace` |
| Object tracker | NvDCF, the SDK's `config_tracker_NvDCF_perf.yml` | `NativeTracker`, tuned by `runtime.amd.tracker` |
| Archive video | HEVC Main, 8 bits, limited range, 29,505.5 kbit/s asked for, 3,597 frames | HEVC Main 10, 10 bits, full range, 29,372 kbit/s asked for, 3,597 frames |
| Archive file | `program_4k_output-with-audio.mkv`, the working file that publication would turn into an MP4 | `program_4k_output.mp4` |
| Archive audio | AAC-LC, stereo, 48 kHz | AAC-LC, stereo, 48 kHz, 192 kbit/s, from the camera with the smaller synchronisation offset, which is the right one |
| Drawn into the picture | The watermark | Nothing |

Both ask for the camera's bits per pixel. The saved scoreboard polygon is the
unset one, so neither draws a scoreboard, and no player drawing is on.

The two columns differ because the AMD application is a separate program with
readers of its own, not because the settings are meant to. Where they differ,
the two results below are not measurements of the same work.

## The command

```sh
scripts/reference_run.py measure --runs 3 --source-fps 59.94 MEMORY \
    --env HM_GAME_DIR=GAMES \
    --env HM_OUTPUT_WORK_DIR=SCRATCH/run-{run} \
    --env HSTREAM_USER_CONFIG_SNAPSHOT=$PWD/scripts/reference_run_user_config.yaml \
    --env HSTREAM_UI_PARENT_PID={pid} \
    --log-prefix SCRATCH/log- --output RESULTS.json -- \
    CLI -g GAME --enable-sources=URI-MULTIPLE --enable-sinks=ENCODE_PROGRAM_4K_FILE \
    --options=telemetry.enabled=0 --start-time=60 -t 60
```

- `MEMORY` is `--nvidia-gpu 0`, or `--vram-file` with the AMD card's
  `/sys/class/drm/cardN/device/mem_info_vram_used`.
- `CLI` is the `hstream-cli` that was built. The AMD one selects its private
  VA runtime and MIGraphX core itself from `~/.hstream`, where
  `make perf-rocm` puts them, as [AMD status and tests](amd-gpu.md) describes.
  Runtimes kept elsewhere are named with `--env HSTREAM_AMD_VA_RUNTIME=` and
  `--env HSTREAM_AMD_MIGRAPHX_RUNTIME=`.
- `SCRATCH` is a directory on a local disk that exists and is empty: a new one
  for each measurement, the first run below included. The script writes its
  logs there before it starts anything, and the AMD application refuses to
  write over an archive that is already there. Use local ext4 or XFS: the
  recorded results below were measured on one, and the 2% gate `compare`
  applies has no headroom for a different filesystem's write path. A
  filesystem without `O_TMPFILE` still works, through a hidden named
  temporary with the same no-replace publication boundary, but its numbers
  are not comparable with these.
- `HSTREAM_UI_PARENT_PID` is what makes the NVIDIA application print progress
  records. It has to name the process that starts the application, which here
  is the measuring script.

Run it once before measuring. The first run on a host compiles the detector
for that GPU, which takes minutes, and is no measurement. Until the timed
run's no-progress watchdog left the models' initialization out of its minute,
that run then stopped itself on monster, having seen no video progress for 60
seconds, and printed no progress record.

## How it is measured

`scripts/reference_run.py measure` runs the command once for each run and
reads what it prints. The command runs in a process group of its own. What it
started and left there is killed when it ends. A measurement that is cut
short, by an interruption or by SIGTERM or SIGHUP to the script, asks the
group to end, gives it 20 seconds or `--grace-seconds`, and kills what is
left. After the first such signal a second changes nothing. A signal the
caller
ignores stays ignored, so a measurement started under `nohup` outlives its
terminal. With `--log-prefix`, each run's output is written line by line to
`PREFIXn.log`, so it can be followed, and each memory reading that counts to
`PREFIXn.memory`: seconds since the command started, and bytes.

- **Speed** is the video time between the first and the last
  `HSTREAM_PROGRESS` record divided by the wall time between them. Model
  preparation and teardown lie outside that interval. Frame rate is speed
  times the recording's rate. This is sustained throughput, not the `fps`
  field the applications log. The AMD application prints a record for every
  frame; the NVIDIA one prints one every five seconds, so its interval is 52
  to 57 of the 60 seconds.
- **GPU memory** is device-wide: the largest reading of the AMD card's
  `mem_info_vram_used` or of `nvidia-smi --query-gpu=memory.used`, taken as
  the command starts and once a second until it has ended, less the reading
  taken before it started. A reading counts when it was finished while the
  command ran: one still being taken as it ended may be of what came after.
  A reading that fails fails the measurement. So does memory that never
  reaches the reading before, since something else then gave memory back, and
  so does a command that ended before its memory was read once.
- **The result** is the median of three runs, for frame rate and for memory.
  A run's frame rate is recorded to a thousandth and its memory to a MiB, and
  the median is of those. Each has a **noise floor**: the range of the three
  over their median.

`scripts/reference_run.py compare BASE.json HEAD.json` holds a head to its
base, from the runs the two files record. The head may be slower by no more
than the larger of 2% and the two frame-rate noise floors, and may use more
GPU memory by no more than the larger of 2% and the two memory noise floors.
A head exactly at a limit is within it. It exits 1 otherwise. Base and head
are measured back to back on one host, from one copy of the game. Each is
built in a checkout of its own: a built application reaches its configuration
through links into its checkout, so two revisions built in turn in one
checkout would both read the second's.

`//scripts:reference_run_test` checks the timing, the memory readings, the
budget and the two files beside the script on made-up commands. It runs no
pipeline.

## Results

Measured on 2026-11-29 at master `8d21cd67d`, built with `--config=opt`, and
`--config=rocm` for AMD.

| | NVIDIA | AMD |
| --- | --- | --- |
| Host | monster: Threadripper PRO 7955WX, Ubuntu 24.04, kernel 7.0.0-44 | ripper: Threadripper PRO 5955WX, Ubuntu 24.04, kernel 6.8.0-151 |
| GPU | RTX 4090, 24 GB, driver 595.99.02, DeepStream 9.2.0 | RX 9060 XT, 8 GB, ROCm 6.4.1 |
| Frames per second, three runs | 57.011, 57.125, 57.108 | 5.284, 5.271, 5.285 |
| Wall seconds between the records | 55.007, 55.072, 55.841 | 680.328, 681.997, 680.239 |
| Video seconds between the records | 52.319, 52.486, 53.203 | 59.974 in each |
| **Median frames per second** | **57.108** | **5.284** |
| Its noise floor | 0.20% | 0.26% |
| GPU memory before the run | 543, 541, 539 MiB | 757, 758, 758 MiB |
| Peak GPU memory above that | 8,020 MiB in each | 5,551, 5,550, 5,550 MiB, which is 6,308 MiB on the device each time |
| **Median peak GPU memory** | **8,020 MiB** | **5,550 MiB** |
| Its noise floor | 0% | 0.02% |
| Archive | 223,436,145, 223,383,303 and 223,458,245 bytes | 218,169,529 bytes each time, with another SHA-256 each time |

The two columns are not a comparison of the backends. The hosts differ, the
GPUs are of different classes, and the table under
[Configuration](#configuration) lists what the two applications do
differently with the same inputs.

As recorded on December 28, 2026, with unit 26 of [the
plan](gpu-backend-one-application-plan.md#unit-26-sinks-and-audio), which
gives the one application its archives on AMD. The command above was read for
three AMD programs: the launcher as it ships, whose default runner is the
program of the AMD column above; the launcher asked for the shared graph
(`HSTREAM_AMD_PROGRAM_RUNNER=streaming`); and `hstream-cli-one`, which no
package ships, as it is and with Program's box at 7680 by 4320
(`runtime.amd.output.width`, `.height`), where Program was the configurator's
size for this game, 5792 by 3258, as the application fitted it on that day
(since unit 25d of the plan such a box is Program's size itself). The window
is not the reference window:
twenty seconds from second 60 on the RX 9060 XT and ten on the Radeon 780M,
because a minute of video is eleven minutes a run on the RX 9060 XT. Three
runs a program.

| Program | RX 9060 XT: frames a second | Median | Peak memory above the idle device | Radeon 780M: frames a second | Median | Peak memory above the idle device |
| --- | --- | --- | --- | --- | --- | --- |
| The launcher, its default runner | 6.062, 6.059, 6.054 | 6.059 | 5,395 MiB | 5.022, 5.026, 5.009 | 5.022 | 1,900 to 1,903 MiB |
| The launcher, the shared graph | 5.974, 5.963, 6.000 | 5.974 | 5,867 to 5,868 MiB | 4.849, 4.858, 4.874 | 4.858 | 1,901 to 1,902 MiB |
| The one application | 5.836, 5.840, 5.835 | 5.836 | 5,359 to 5,360 MiB | 5.197, 5.187, 5.206 | 5.197 | 1,810 to 1,902 MiB |
| The one application, Program at 5792 by 3258 | 5.865, 5.860, 5.860 | 5.860 | 5,401 to 5,402 MiB | 5.074, 5.103, 5.083 | 5.083 | 1,716 to 1,902 MiB |

These numbers are a first reading of where the one application stands and
no comparison with the table above, whose window is a minute.

## Stereo source memory during a seek

`//src/libs/program:va_stereo_seek_reference` measures the streaming AMD
camera source through the lossless mux, using the first chapter from each
camera above. A headless sink checks both packed 7680×4320 entries, their
physical chapter and timestamps, and the zero-based frame clock after a seek.
Each camera has eight VA reader surfaces, one queued frame and one packed
converter buffer. It checks the old packed pools have drained before the next
generation starts. The sink only inspects metadata.

Build and run on the AMD host. Set `game` to the absolute directory holding
the two local chapters, `va` to the private VA runtime directory, `vram` to
the selected GPU's `mem_info_vram_used` sysfs file and `out` to an empty
results directory with an absolute path. Run on an otherwise idle GPU.

```sh
bazelisk build --config=opt --config=rocm //src/libs/program:va_stereo_seek_reference
bin=$(bazelisk info --config=opt --config=rocm bazel-bin)
app="$bin/src/libs/program/va_stereo_seek_reference"
converter="$bin/src/gst-plugins/gst-dsxvideoconvert/hip/libgstdsxvideoconvert.so"
grep -E '  GX01010[67]\.MP4$' scripts/reference_run_inputs.sha256 > "$out/chapters.sha256"
(cd "$game" && sha256sum -c "$out/chapters.sha256")
"$va/run" "$app" "$converter" "$game" seek
for mode in continuous seek; do
  scripts/reference_run.py measure --runs 3 --source-fps 59.94005994 \
    --sample-seconds 0.01 --vram-file "$vram" --env G_DEBUG=fatal-criticals \
    --output "$out/$mode.json" --log-prefix "$out/$mode-" \
    -- "$va/run" "$app" "$converter" "$game" "$mode"
done
```

Each run delivers 360 pairs. Continuous playback starts 60 seconds in.
The seek run plays 120 pairs each from 60, 90 and 30 seconds. Its measured
interval includes both source replacements. On ripper's 8 GiB RX 9060 XT
the medians were 59.076 source frames/s continuously and 46.795 with seeks.
Both used 3,154 MiB peak above idle. The full Program reference above adds
the stitcher, detector, tracker, cropper, audio and encoder.

The same driver accepts an optional final argument with the portable `hmstitcher`
plugin. It uses both packed cameras, the frozen Laplacian calibration, fused
RGB10A2 input conversion, compact workspaces and one RGBA output buffer.
The progress record then counts stitched panoramas. The sink verifies the
12,348×3,258 device allocation, retained address, saved Hugin generation and
the frame clock and both physical frame identities on every panorama. Both source changes also
check that only the retained stitcher output surface remains.

Use a private copy of the game's `_hockeymon` calibration and the two
chapters in that copy's recording root. Verify their hashes and pass the
extra plugin argument to the same measurement command for both modes.

```sh
bazelisk build --config=opt --config=rocm //src/gst-plugins/gst-videoprep:libgsthstreamvideoprep.so
stitcher="$bin/src/gst-plugins/gst-videoprep/libgsthstreamvideoprep.so"
grep -E '  (_hockeymon/|GX01010[67]\.MP4$)' scripts/reference_run_inputs.sha256 > "$out/stitched-inputs.sha256"
(cd "$game" && sha256sum -c "$out/stitched-inputs.sha256")
for mode in continuous seek; do
  scripts/reference_run.py measure --runs 3 --source-fps 59.94005994 \
    --sample-seconds 0.01 --vram-file "$vram" --env G_DEBUG=fatal-criticals \
    --output "$out/stitched-$mode.json" --log-prefix "$out/stitched-$mode-" \
    -- "$va/run" "$app" "$converter" "$game" "$mode" "$stitcher"
done
```

On the same 8 GiB RX 9060 XT, the three continuous runs delivered a median
30.425 stitched frames/s. The three seek runs delivered 26.945 frames/s.
Both medians used 4,484 MiB above idle. One continuous run peaked at 4,735 MiB
above idle. These runs cover the stitch output through the headless sink;
inference, tracking, cropping, audio and encoding use the full Program gate.

## Limits

- Whoever does not hold the recording and its calibration cannot run this.
  The list of hashes identifies them; it does not supply them.
- GPU memory is the whole device's. The reading before the run is taken off,
  but a process that starts or stops using the GPU during a run moves the
  result.
- The applications read `HOME` for the caches the detector is compiled into,
  and what is installed on the host decides the rest: the SDKs, the driver,
  and the tools on `PATH`.
- Neither application writes the same bytes twice, so an archive's hash does
  not say whether two runs did the same work.
- ripper's RTX 3060 Ti cannot run this. Its driver, 580.196.11, does not load
  the preprocessing kernel of DeepStream 9.2's inference library
  (`cudaErrorUnsupportedPtxVersion`), and the detector does not start. So the
  NVIDIA result is from a 24 GB card, and the low memory profile is not
  measured.
- A host that has just been busy can measure slower, and a set's own noise
  floor does not have to show it. The AMD run that began ten seconds after a
  build on ripper measured 5.111 frames per second, and the two after it
  5.237 and 5.266. The set above was measured after ten idle minutes. Two
  threads of the AMD application are busy for the whole run and ripper's CPU
  read 94 °C under them, so heat is the likely reason; nothing here isolates
  it. Start a set on a host that has settled, and measure a base and a head
  one after the other.
- `-t 60` ends both runs after 3,597 frames. Before a bounded run held its
  count, the NVIDIA run ended after 3,599 to 3,646, and not after the same
  number each time.

## Native configurator comparison

Build `//src/apps/hstream-cli:configurator_guard` in the base and candidate
checkouts using `--config=opt --cpu=k8` on desktop NVIDIA or `--config=jetson`
on Jetson. This qualification executable runs the production CLI through its
normal configuration calls and stops before creating a streaming pipeline.
Keep each built binary together with its Bazel runfiles. To introduce the guard
to an older base, apply the guard-only commit without the extraction being tested.

Use the saved calibration and fourteen camera chapters listed under [Inputs](#inputs).
The state fixture is an independent, clean `_hockeymon` directory containing
the reference calibration, its generation token and no previous generated
tracker configurations. Start with a new report directory.

```sh
scripts/configurator_guard.py \
  --base "$base_bin/src/apps/hstream-cli/configurator_guard" --base-config "$base/configs" \
  --candidate "$head_bin/src/apps/hstream-cli/configurator_guard" --candidate-config "$head/configs" \
  --state "$seed/_hockeymon" --chapters "$recording"/GX????0[67].MP4 --report "$new_report"
```

The runner uses Python 3 and rsync. It makes a private game, links its read-only
chapters and restores all writable state at the same logical paths for each
launch. The standard profile requests `nvvideoconvert` and the low profile
requests `dsxvideoconvert`. A second launch in each profile supplies an invalid
converter name. Each accepted launch must generate tracker and inference files
and resolve the expected profile and converter. Each rejected launch must
reach the configurator and report the expected invalid setting.

Build-tree startup stages the parser under a path containing the process ID.
The fixture sets the native inference configs' `custom-lib-path` to a fixed
private copy of the base binary's real parser in every run. The report records
its SHA-256. TensorRT includes the full parser file in its engine identity,
including build metadata that can differ across checkouts. The comparison retains every byte
of the resulting YAML, generated configs and ordered `HSTREAM_*` records,
plus the exit status and an inventory of the private game and output trees.
One part of a record is left out: the `ms=` value of an `HSTREAM_TIMING`
record (`common/StepTiming`). It is wall time and differs between two launches
of one binary. The record's scope, step and detail stay, in their order: a
launch times the same steps for the same input, no detail holds a time, and
steps that run one after the other print their records in that order. So a
candidate that times a step its base does not, or the other way round, differs
in `protocol`. Steps that run side by side print their records as each ends,
and that order differs from one launch to the next. A start that infers the
roles of two cameras has such steps: `roles-model`, both `roles-decode`, both
`sync-audio` and `source-format-ahead`
([calibration-wall-time.md](calibration-wall-time.md#startup-the-first-start-of-a-new-game)).
The state fixture above keeps its saved roles, so its launches print none of
them. A fixture whose start infers cannot be compared in order: its
`base-repeat` would differ from its `base` in `protocol` with nothing changed.
It runs the base twice before running the candidate. Omit both candidate
arguments for a base-only repeatability check. Full logs, with the times, are
kept for diagnosis. `//scripts:configurator_guard_test` holds what the
comparison keeps of a launch's output and what counts as a difference, on
made-up output.

## The configurator's document on AMD

`//src/apps/hstream-cli:configurator_guard_one` is the one application built for
AMD, `hstream-cli-one`'s sources and its AMD sides, compiled to capture as
`configurator_guard` is NVIDIA's: it runs the application through its normal
configuration calls and stops before a streaming pipeline is created. It is
AMD-only and manual. Of the two AMD programs it alone lets a launch go on to the
configurator whatever the start-up makes of the line, and only a launch that is
given `HSTREAM_CONFIGURATOR_GUARD_OUTPUT`; `hstream-cli-one` lets a launch go on
only where its start-up opens the line, whatever the variable says.

`scripts/configurator_guard.py` captures either program. It asks the program
which backend it is built for (`--benchmark-backend`), requires the base and the
candidate to be of one backend, and writes the answer into the report
(`backend`) with the directory its launches ran in (`work`). For AMD it copies
and pins no detector parser, because AMD's inference files name none that a
launch stages, and it expects no runtime inference file. Two options serve the
comparison of the two backends. `--stitching-only` adds, in each profile, a
launch that plays the stitched panorama alone into a discard sink
(`--enable-sinks=FAKE --stitching-calibration-only`), which runs no model on
either backend. `--accepted-status` gives the status an accepted launch ends
with: `OK`, which is the default, or the refusal of a backend that prepares no
model yet, whose number the launch has to exit with. From unit 25 of the one
application's plan the AMD application prepares its detector, so an AMD
capture's accepted launches end with `OK` and compile a detector on the
device: the capture needs a Radeon, a home whose model store holds the
detector's model, and a directory MIOpen can write. The baseline's model
cache is below the home, so a capture that is given a home of its own keeps
its compiled program to itself.

```sh
scripts/configurator_guard.py \
  --base "$amd_bin/src/apps/hstream-cli/configurator_guard_one" --base-config "$base/configs" \
  --state "$seed/_hockeymon" --chapters "$recording"/GX????0[67].MP4 --report "$amd_report" \
  --stitching-only
```

NVIDIA's report for the comparison is made the same way with
`configurator_guard` and `--stitching-only`, and both from one commit's
`configs`: a baseline key that one commit has and the other lacks shows as a
difference. Then:

```sh
scripts/configurator_documents.py compare "$nvidia_report" "$amd_report" \
  --differences scripts/configurator_backend_differences.yaml
```

The comparison holds the two reports to the table, case by case: the resolved
document as a tree (each scalar with its text, its quoting and its tag, the
order of the keys both documents have, and which nodes a document writes once
and names twice), the status, the exit status, the ordered records, and the
inventories of the game and of the output. Each report's work directory reads
`<work>`. Every difference has to be named by exactly one rule of the table, and
every rule has to name a difference in each case it is written for. The
comparison exits 1 on a difference no rule names, on one that two rules name and
on a rule that names nothing, and 2 on a report or a table it cannot read. So
the table is the list of what differs between the two backends, no shorter and
no longer, and each rule says what the value is, which side writes it and why
the other does not, in one of six classes: the device, a backend's model
preparation, the same over the kept difference, kept on purpose, a backend's
words, a copy of the game. A difference that a later unit of the plan takes
out is of a seventh, not built yet, with that unit. Since unit 25 the table
holds nine rules and none of that class: one of the device, one of a
backend's model preparation and one of the same over the kept difference,
two kept on purpose, two of a backend's words and two of a copy of the game.
Its `same_text` entries name text that is the same in both documents and
that only one backend means.

As recorded on December 27, 2026, with unit 23 of [the one application's
plan](gpu-backend-one-application-plan.md#unit-23-configuration). NVIDIA's
capture program and the `configs` of both reports are of commit `3b4b9b879`, 45
commits before the master the unit was built on, `e3add3d6e`; `configs/`,
`configurator.cpp` and the parsers are the same at both. AMD's capture program
is the unit's own. NVIDIA's report on the RTX 4090 and AMD's on the Radeon 780M,
six launches each (three in each forced memory profile), differ in 28 places of
four launches, which eleven rules name. The two launches that the configurator
rejects for their converter do not differ. AMD's report on the Radeon RX 9060 XT
differs from the 780M's in one line of each of the four documents,
`runtime.detected_gpu_memory_mib`, and holds to NVIDIA's by the same rules. That
section of the plan has the classes and the counts.

As recorded on December 28, 2026, with unit 25 of [the
plan](gpu-backend-one-application-plan.md#unit-25-detector-mask-tracker): AMD's
capture program is that unit's, NVIDIA's report and the `configs` are the ones
above. The two accepted launches now prepare their detector on the Radeon and
end with `OK`. AMD's report on the Radeon RX 9060 XT differs from NVIDIA's in
27 places of four launches, which nine rules name: the two rules of a launch
whose models were not prepared are gone, and so is the detector's workspace,
which AMD's preparation now takes out of the document as NVIDIA's does; the
detector's file is written by each backend's preparation in its own way; and
one rule is new and kept on purpose, Program's size, which AMD's preparation
wrote then as the configurator's size fitted inside AMD's Program box, and
writes as that box since unit 25d of the plan (5792 by
3258 on NVIDIA, 3840 by 2160 on AMD). The stitching launches' documents are
the ones of the record above. AMD's report on the Radeon 780M differs from
NVIDIA's in the same 27 places by the same nine rules.

As recorded on December 28, 2026, with unit 26 of [the
plan](gpu-backend-one-application-plan.md#unit-26-sinks-and-audio): AMD's
capture program is that unit's, whose accepted launch plays Program into the
4K copy, and the two questions the configurator asks of the encoders while it
resolves a document are answered from the device's encoders. For the
reference game the answers change nothing: on each Radeon AMD's report
differs from NVIDIA's in the same 27 places, by the same nine rules.

Neither report is in the repository. `//scripts:configurator_guard_capture_test`
runs the guard whole against a stand-in for either backend's capture program,
and `//scripts:configurator_documents_test` holds the comparer and the shipped
table on made-up reports, among them launches made up to differ as the reference
game's do, with one difference more.

One property of the guard shows only where process numbers are short. The game's
inventory lists the size of the launch's claim, and the claim holds the launch's
process number: two launches whose numbers differ in length differ in that size,
and the guard's repeat then reports `game.json`. On a host the numbers have one
length for days. In a new process namespace they begin at 1, and a capture there
is made once enough processes have run for every launch to have a number of one
length.

The table's two rules for a copy of the game, the calibration's identity file
and the game's inventory, take any SHA-256 on both sides: the comparison does
not see inside those two files.

## Recorded stereo through the shared Program graph

`//src/libs/program:va_program_reference` runs the first two camera chapters through the
VA source, lossless mux, shared stitcher, full-frame FP16 `hminfer`, saved rink mask,
tracker, Program camera, cropper, single-frame demux and VA HEVC encoder. It also
reads the selected camera’s audio at its synchronized source position. The
source/stitch-only driver retains its existing arguments and dependencies.

Use a private copy of the pinned game and calibration described above. Verify the
SHA-256 values for both first chapters and all listed private inputs. Keep the saved
stitching generation file with its calibrated artifacts. Set `game` and `results`
to absolute paths on local storage, `va` to the current private GStreamer VA runtime
and `migraphx` to its matching MIGraphX runtime directory.

```sh
bazelisk build --config=opt --config=rocm //src/libs/program:va_program_reference
bin=$(bazelisk info --config=opt --config=rocm bazel-bin)
repo=$PWD
mkdir -p "$results"
awk '$2 ~ /^_hockeymon\// || $2 ~ /^GX01010[67]\.MP4$/' \
  scripts/reference_run_inputs.sha256 > "$results/inputs.sha256"
(cd "$game" && sha256sum -c "$results/inputs.sha256")
export HSTREAM_USER_CONFIG_SNAPSHOT="$repo/scripts/reference_run_user_config.yaml"
export HM_CONFIG_ROOT="$repo/configs"
"$va/run" "$migraphx/run" "$bin/src/libs/program/va_program_reference" \
  "$bin/src/gst-plugins/gst-dsxvideoconvert/hip/libgstdsxvideoconvert.so" "$game" \
  "$bin/src/gst-plugins/gst-videoprep/libgsthstreamvideoprep.so" \
  "$repo/configs/ds_hockey_app_config.yaml" "$results/run-1" 3597
```

Use a new output directory for each run. The 3,597 synchronized pairs begin at 60 s.
Inference runs on the 12,348×3,258 RGBA panorama. The cropper produces a 3840×2160
RGBA Program picture with its watermark. The demux restores packed color metadata
before conversion to full-range Rec.709 P010. The bridge encodes HEVC Main 10
and muxes the right camera’s 48 kHz stereo AAC. The reference samples surface
descriptors, metadata and the saved SQLite database. It does not download video pixels.

The driver checks the source pair, calibration identity, original detector snapshot,
unique track IDs and Program rectangle against an independent instance of the direct AMD
camera on the actual tracks. After encoder EOS and node shutdown it reopens the
database, checks the committed outcome, frame IDs, PTS, detections, tracks, replay
samples and each persisted Program rectangle. It reopens the candidate archive and
reads the complete 48 kHz stereo AAC-LC track, checking sample continuity and
duration against video within one AAC frame. It publishes `program.mp4` after
these checks pass. `scripts/reference_run.py measure` can repeat the command with
a fresh per-run directory and the selected card's VRAM counter, as in the stereo
source measurement above.

On the RX 9060 XT all three qualification runs, which loaded one compiled
detector from the model cache, had 205,814 detections, 87,582 track
observations and 3,596 camera rectangles in 3,597 frames; another compile of
the same model gives other counts ([unit 25 of the one application's
plan](gpu-backend-one-application-plan.md#unit-25-detector-mask-tracker)). All four coordinates
of every in-memory Program rectangle agreed with the direct AMD policy on the same
inputs. Each 218,169,165-byte archive had 3,597 HEVC packets and 2,814 AAC packets.
The respective video and audio durations were 60.009950 and 60.009958 s. Three
runs measured 21.133, 21.149 and 21.086 source fps. Peak VRAM above idle was
4,951, 4,950 and 4,950 MiB at 10 ms sampling. These measurements include lossless
telemetry and the independent policy evaluation. The shipped CLI workload above
uses its separate Program runner, different detector precision and no telemetry.
The archives, SQLite telemetry, per-run probes, raw memory samples and timing
report are on ripper under
`~/.hstream/qualification/amd-program/dec3-production-graph-bc013a567/`.

The earlier direct AMD camera loaded the same base camera YAML but omitted the
configured fixed-edge angle that the native camera applies to every living box.
Replaying the frozen tracks from before the correction first exceeded half a pixel at
telemetry sample 110 (source frame 109). Of 3,596 rectangles, 3,386 exceeded half a
pixel, with a maximum edge error of 259.77 pixels. With the configuration used by the
native element, the same offline replay stayed within 0.000245 pixels. The live check
reads the production resolved camera configuration and compares each emitted rectangle
before reading the database.
