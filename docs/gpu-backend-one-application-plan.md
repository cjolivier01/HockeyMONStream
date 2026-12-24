# One application for NVIDIA and AMD: the plan

On December 24, 2026 the owner answered the first open question of
[the parity design](gpu-backend-parity-design.md#open-questions-for-the-owner):
"one application", and then "i want one application". That is route 1 of
[Decision 4](gpu-backend-parity-design.md#4-the-application-layer-one-application-or-two):
the NVIDIA application also builds for AMD, and the AMD launcher is retired
when it does everything that launcher does.

This document is the plan for that. It replaces the half page the design had
under "Route 1, if chosen". It is ahead of implementation: nothing here is
built. Everything merged up to December 24 was built as two applications, and
[what the ROCm build does](amd-gpu.md) is unchanged by this document.

It was written from the code at `master` `a565d5625`, not from the outline.
Every count comes from a script over that tree and the sources of DeepStream
7.1.0, 8.0.0, 9.1.1 and 9.2.0. The scripts are on the development hosts'
shared home, under `~/.hstream-parity/amdcal/w15/tools/`; unit 1 puts the one
later units need into the repository.

## Where the outline was wrong

- **The thirteen files.** The outline said the measure does not prove they
  are the same file. A comparison of tokens with string contents kept does:
  eleven equal their 9.2 file token for token, and two differ in the order
  of two `#include` lines. Each compares the same way with its file in 7.1,
  8.0 and 9.1.1. Nothing in them is a behaviour this repository added.
- **"Each other tagged file is rebuilt."** Of the other 54 tagged files, 45
  are rebuilt and one more is replaced. Eight need neither. The two largest
  tagged files, `deepstream_source_bin.cpp` and `deepstream_sink_bin.cpp`,
  8,140 of the 19,248 tagged source lines, are NVIDIA's side of a seam and no
  AMD build compiles them.
- **Untagged files.** The outline spoke of tagged files only. Eight untagged
  files of the application share code with the same samples and are compiled
  by the one application: 18,070 lines, `PipelineApp.cpp` and
  `deepstream_app.cpp` among them. None carries a notice. They need the same
  treatment, and they hold most of the residue.
- **"The application files call more of the SDK."** They do, and less than
  the outline feared. The application's own 196 files make 60 calls to 37
  SDK functions. 29 calls are to functions the pin already compiles, 8 to
  the four surface functions written on HIP, and 2 to the Jetson's EGL
  mappers. The other 21 are to functions NVIDIA publishes in the 9.2 sources
  and the pin does not hold: eight custom messages, smart record, version
  printing and the message broker. None is closed. What has no AMD answer is
  not a function. It is elements: `nvinfer`'s BF16 and INT8 engines, NvDCF,
  NVENC's capability probe, `hmplayeranalytics` and `hmgpupreviewsink`.
- **Six seams.** There are eleven.
- **The replacement check** is practical for the four sources as written and
  is not needed for the nine headers. It needs the manifest to know
  application files, which it does not today.
- **The session comparison** that the design makes the gate for every move
  of orchestration does not exist. No script in the repository records or
  compares a session. Unit 8 writes it.
- **The two applications are not two builds of one model.** The NVIDIA
  application is a GLib main loop over an asynchronous pipeline:
  `PipelineApp.cpp` names the main loop, its timeouts, its idle sources or
  a main context on 16 lines. The AMD launcher, its graph, its bridge and
  its sink name none. One thread reads a pair, pushes it and waits for the
  outputs. Every AMD owner is written to be driven that way. This is the
  largest cost of the route and the outline did not name it.
- **The installed SDK is not the tag.** The design says the `sources`
  directory of an installed 9.2 SDK is the same text as tag `v9.2.0`. For
  the 72 pinned files it is. For the application it is not: 8 of its 74
  files differ, the installed ones being newer, and six of the eight are
  counterparts of files to rebuild. The pin is the tag.

## The files

67 files carry `LicenseRef-NvidiaProprietary`: 46 under
`src/apps/apps-common`, 13 under its `deepstream-yaml`, 3 under
`src/apps/hstream-cli`, 4 config files and one under
`src/gst-plugins/gst-fieldmask`. 62 are C++ sources and headers, 19,248
lines. `docs/gpu-backend-provenance.md`, regenerated with this document, has
each one's closest file and shares.

| What happens | Files | Lines |
| --- | ---: | ---: |
| Replaced by upstream's text | 14 | 852 |
| Rebuilt on its 9.2 counterpart | 45 | 9,435 |
| Neither | 8 | 9,939 |

In the tables, `A/` is `src/apps/apps-common/`, `Y/` its `deepstream-yaml/`,
`C/` is `src/apps/hstream-cli/` and `F/` is `src/gst-plugins/gst-fieldmask/`.
A counterpart is named from the SDK's `sources` directory, which is `src/` in
`github.com/NVIDIA/DeepStream` at tag `v9.2.0`: `includes/` is
`apps/common/includes/`, `src/` is `apps/common/src/`, `yaml/` is
`apps/common/src/deepstream-yaml/`, `app/` is
`apps/sample_apps/deepstream-app/` and `gst-dsexample/` is
`gst-plugins/gst-dsexample/`.

The numbers are against the installed 9.2.0 SDK's sources, as the report's
are. Against the tag they move by a few lines: over the 62 tagged sources,
earlier only goes from 58 to 54 and at import from 1,014 to 1,002, and four
files share a point more with their counterpart. The thirteen replaced files
and the version header are the same text in both. Unit 1's script reads the
pinned commit, so that later units measure against what the manifest names.

The last four columns count code lines, which leaves out blank lines and
comments. They say where the tokens of a line are also found, by the report's
measure of runs of ten tokens:

- **9.2 text**: every token is in a run a 9.2 file has.
- **Earlier only**: a token is in a run that 7.1, 8.0 or 9.1.1 has and no 9.2
  file has.
- **At import**: a token is in a run that was in this repository when the
  application enters its history, and in no release read. That is commit
  `8c1fdf27d` of February 9, 2026, which added 680 files with the
  application already changed.
- **Since**: the rest. The line was changed or added in this repository's
  history.

A line with tokens of two kinds counts once, as the first of earlier only,
at import, since, 9.2 text.

### Replaced by upstream's text

| File | Lines | Closest file at `v9.2.0` | Of ours | Of theirs | 9.2 text | Earlier only | At import | Since |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `A/deepstream_c2d_msg.h` | 52 | `includes/deepstream_c2d_msg.h` | 100% | 100% | 34 | 0 | 0 | 0 |
| `A/deepstream_c2d_msg_util.h` | 46 | `includes/deepstream_c2d_msg_util.h` | 100% | 100% | 25 | 0 | 0 | 0 |
| `A/deepstream_dewarper.h` | 51 | `includes/deepstream_dewarper.h` | 100% | 100% | 32 | 0 | 0 | 0 |
| `A/deepstream_dewarper_bin.cpp` | 142 | `src/deepstream_dewarper_bin.c` | 100% | 100% | 103 | 0 | 0 | 0 |
| `A/deepstream_dsanalytics.cpp` | 57 | `src/deepstream_dsanalytics.c` | 100% | 100% | 31 | 0 | 0 | 0 |
| `A/deepstream_dsanalytics.h` | 44 | `includes/deepstream_dsanalytics.h` | 100% | 100% | 21 | 0 | 0 | 0 |
| `A/deepstream_image_save.h` | 38 | `includes/deepstream_image_save.h` | 100% | 100% | 22 | 0 | 0 | 0 |
| `A/deepstream_osd.h` | 72 | `includes/deepstream_osd.h` | 100% | 100% | 42 | 0 | 0 | 0 |
| `A/deepstream_preprocess.cpp` | 57 | `src/deepstream_preprocess.c` | 100% | 100% | 31 | 0 | 0 | 0 |
| `A/deepstream_preprocess.h` | 56 | `includes/deepstream_preprocess.h` | 100% | 100% | 22 | 0 | 0 | 0 |
| `A/deepstream_segvisual.h` | 56 | `includes/deepstream_segvisual.h` | 100% | 100% | 27 | 0 | 0 | 0 |
| `A/deepstream_segvisual_bin.cpp` | 83 | `src/deepstream_segvisual_bin.c` | 100% | 100% | 53 | 0 | 0 | 0 |
| `A/deepstream_tiled_display.h` | 78 | `includes/deepstream_tiled_display.h` | 100% | 100% | 34 | 0 | 0 | 0 |
| **13 files** | **832** | | | | **477** | **0** | **0** | **0** |

`deepstream_dsanalytics.cpp` and `deepstream_preprocess.cpp` include
`deepstream_common.h` after their own header where upstream includes it
first. The other eleven have upstream's tokens in upstream's order. What else
differs in all thirteen is the notice, upstream's being Apache-2.0 and five
lines longer, and the layout: this repository's copies were reformatted. No
difference is a behaviour.

The fourteenth is `A/deepstream_app_version.h`, 20 lines. It is 7.1's file
byte for byte and says 7.1.0. 9.2's says 9.2.0. `PipelineApp.cpp:4465` and
`:4472` print it for `--version` and `--version-all` as `deepstream-app
version 7.1.0`. Replacing it changes that line to 9.2.0 on every NVIDIA
host, the Jetson with its 9.1.1 SDK included. Nothing in the repository reads
the line. It is the one replacement whose object changes.

### Rebuilt on the 9.2 counterpart

| File | Lines | Closest file at `v9.2.0` | Of ours | Of theirs | 9.2 text | Earlier only | At import | Since |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `A/deepstream_c2d_msg.cpp` | 190 | `src/deepstream_c2d_msg.c` | 98% | 99% | 148 | 0 | 0 | 0 |
| `A/deepstream_osd_bin.cpp` | 100 | `src/deepstream_osd_bin.c` | 97% | 98% | 70 | 0 | 1 | 0 |
| `A/deepstream_secondary_preprocess.cpp` | 289 | `src/deepstream_secondary_preprocess.c` | 96% | 99% | 201 | 0 | 0 | 7 |
| `A/deepstream_tiled_display_bin.cpp` | 80 | `src/deepstream_tiled_display_bin.c` | 96% | 95% | 50 | 0 | 0 | 0 |
| `C/deepstream_app_config_parser.cpp` | 710 | `app/deepstream_app_config_parser.c` | 96% | 88% | 588 | 0 | 2 | 6 |
| `A/deepstream_c2d_msg_util.cpp` | 272 | `src/deepstream_c2d_msg_util.c` | 96% | 95% | 204 | 1 | 1 | 0 |
| `A/deepstream_dsexample.cpp` | 107 | `src/deepstream_dsexample.c` | 94% | 97% | 72 | 0 | 1 | 0 |
| `A/deepstream_secondary_gie_bin.cpp` | 441 | `src/deepstream_secondary_gie_bin.c` | 93% | 88% | 324 | 2 | 9 | 7 |
| `Y/deepstream_image_save_yaml.cpp` | 77 | `yaml/deepstream_image_save_yaml.cpp` | 93% | 93% | 59 | 0 | 0 | 0 |
| `A/deepstream_config_file_parser.cpp` | 1,943 | `src/deepstream_config_file_parser.c` | 93% | 78% | 1,697 | 2 | 12 | 44 |
| `Y/deepstream_msgconv_yaml.cpp` | 90 | `yaml/deepstream_msgconv_yaml.cpp` | 93% | 93% | 73 | 0 | 0 | 0 |
| `A/deepstream_secondary_preprocess.h` | 74 | `includes/deepstream_secondary_preprocess.h` | 91% | 94% | 37 | 0 | 0 | 1 |
| `Y/deepstream_osd_yaml.cpp` | 130 | `yaml/deepstream_osd_yaml.cpp` | 91% | 88% | 108 | 0 | 2 | 0 |
| `Y/deepstream_streammux_yaml.cpp` | 97 | `yaml/deepstream_streammux_yaml.cpp` | 91% | 89% | 79 | 0 | 1 | 0 |
| `A/deepstream_secondary_gie.h` | 74 | `includes/deepstream_secondary_gie.h` | 91% | 93% | 36 | 0 | 0 | 1 |
| `A/deepstream_audio_classifier_bin.cpp` | 165 | `src/deepstream_audio_classifier_bin.c` | 90% | 95% | 113 | 2 | 9 | 0 |
| `A/deepstream_streammux.cpp` | 84 | `src/deepstream_streammux.c` | 90% | 67% | 47 | 0 | 0 | 1 |
| `A/deepstream_common.h` | 161 | `includes/deepstream_common.h` | 89% | 71% | 86 | 0 | 1 | 0 |
| `Y/deepstream_segvisual_yaml.cpp` | 62 | `yaml/deepstream_segvisual_yaml.cpp` | 89% | 89% | 41 | 0 | 0 | 0 |
| `A/deepstream_tracker.h` | 70 | `includes/deepstream_tracker.h` | 88% | 90% | 36 | 0 | 0 | 2 |
| `A/deepstream_streammux.h` | 57 | `includes/deepstream_streammux.h` | 86% | 70% | 37 | 0 | 0 | 0 |
| `Y/deepstream_msgconsumer_yaml.cpp` | 90 | `yaml/deepstream_msgconsumer_yaml.cpp` | 86% | 86% | 71 | 1 | 0 | 0 |
| `A/deepstream_primary_gie.h` | 48 | `includes/deepstream_primary_gie.h` | 82% | 88% | 17 | 0 | 1 | 0 |
| `A/deepstream_config_file_parser.h` | 300 | `includes/deepstream_config_file_parser.h` | 79% | 63% | 95 | 2 | 9 | 0 |
| `A/deepstream_common.cpp` | 235 | `src/deepstream_common.c` | 78% | 97% | 156 | 0 | 22 | 1 |
| `Y/deepstream_dewarper_yaml.cpp` | 63 | `yaml/deepstream_dewarper_yaml.cpp` | 77% | 75% | 43 | 0 | 4 | 0 |
| `A/deepstream_gie.h` | 96 | `includes/deepstream_gie.h` | 75% | 67% | 56 | 0 | 2 | 3 |
| `Y/deepstream_tiled_display_yaml.cpp` | 58 | `yaml/deepstream_tiled_display_yaml.cpp` | 75% | 74% | 39 | 0 | 4 | 0 |
| `Y/deepstream_preprocess_yaml.cpp` | 51 | `yaml/deepstream_preprocess_yaml.cpp` | 71% | 70% | 31 | 0 | 4 | 0 |
| `A/deepstream_perf.h` | 96 | `includes/deepstream_perf.h` | 71% | 74% | 63 | 0 | 3 | 4 |
| `Y/deepstream_gie_yaml.cpp` | 233 | `yaml/deepstream_gie_yaml.cpp` | 70% | 70% | 168 | 0 | 23 | 6 |
| `A/deepstream_config.h` | 113 | `includes/deepstream_config.h` | 70% | 88% | 64 | 0 | 2 | 14 |
| `A/deepstream_dsexample.h` | 48 | `includes/deepstream_dsexample.h` | 66% | 66% | 23 | 0 | 2 | 0 |
| `Y/deepstream_sink_yaml.cpp` | 201 | `yaml/deepstream_sink_yaml.cpp` | 65% | 85% | 144 | 0 | 9 | 27 |
| `Y/deepstream_tracker_yaml.cpp` | 130 | `yaml/deepstream_tracker_yaml.cpp` | 63% | 74% | 91 | 1 | 8 | 10 |
| `A/deepstream_audio_classifier.h` | 46 | `includes/deepstream_audio_classifier.h` | 60% | 60% | 14 | 0 | 2 | 0 |
| `A/deepstream_perf.cpp` | 295 | `src/deepstream_perf.c` | 58% | 71% | 163 | 2 | 7 | 64 |
| `Y/deepstream_dsexample_yaml.cpp` | 61 | `yaml/deepstream_dsexample_yaml.cpp` | 58% | 71% | 37 | 0 | 8 | 0 |
| `A/deepstream_primary_gie_bin.cpp` | 269 | `src/deepstream_primary_gie_bin.c` | 52% | 79% | 166 | 4 | 33 | 5 |
| `A/deepstream_tracker_bin.cpp` | 115 | `src/deepstream_tracker_bin.c` | 42% | 79% | 48 | 0 | 2 | 30 |
| `A/deepstream_sinks.h` | 259 | `includes/deepstream_sinks.h` | 40% | 68% | 108 | 5 | 9 | 58 |
| `A/deepstream_config_yaml.h` | 85 | `includes/deepstream_config_yaml.h` | 30% | 33% | 29 | 0 | 19 | 0 |
| `C/deepstream_app.h` | 451 | `app/deepstream_app.h` | 18% | 42% | 122 | 5 | 125 | 72 |
| **43 files** | **8,616** | | | | **5,854** | **27** | **337** | **363** |

Two config files are rebuilt with them. `configs/ds_hockey_app_config.yaml`
has 283 lines that are not comments, 179 of them distinct, and shares 55 of
those with `apps/sample_apps/deepstream-test5/configs/test5_dec_infer-resnet_tracker_sgie_tiled_display.yml`.
`configs/ds_hockey_configure_stitching.yaml` shares 17 of its 68 with the
same file. Both are structural configuration the application parses, and the
first is the licence check's last exception.

A rebuilt file keeps its content. What changes is its notice and its record:
the file says which 9.2 file it is built on, and the manifest holds that
file's hash. For 43 sources that is 5,854 lines of 9.2 text, 363 lines
written here since February, and 364 lines of residue.

### Neither

| File | Lines | Closest file at `v9.2.0` | Of ours | Of theirs | 9.2 text | Earlier only | At import | Since |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `A/deepstream_source_bin.cpp` | 5,694 | `src/deepstream_source_bin.c` | 23% | 90% | 1,631 | 22 | 257 | 2,991 |
| `A/deepstream_sink_bin.cpp` | 2,446 | `src/deepstream_sink_bin.c` | 27% | 80% | 1,131 | 3 | 139 | 841 |
| `F/gstdsfieldmask.cpp` | 499 | `gst-dsexample/gstdsexample.cpp` | 30% | 13% | 188 | 0 | 131 | 31 |
| `A/WebRtcSignaling.cpp` | 781 | none that makes a row of the report | 0% | 1% | 33 | 0 | 5 | 581 |
| `A/deepstream_dsfieldmask.h` | 360 | none that makes a row of the report | 2% | 1% | 17 | 0 | 145 | 50 |
| **5 files** | **9,780** | | | | **3,000** | **25** | **677** | **4,494** |

- `deepstream_source_bin.cpp` and `deepstream_sink_bin.cpp` are NVIDIA's
  decode and encode. The AMD build has `VaStereoVideo` and `VaProgramSink`
  instead. Both stay tagged and NVIDIA-only. Rebuilding them is possible and
  not needed: it would end the tag in the tree, at 421 lines of residue
  between them.
- `gstdsfieldmask.cpp` is the `dsfieldmask` element's shell. AMD has
  `hmfieldmask`. It stays tagged.
- `WebRtcSignaling.cpp` first appears in commit `4cab29871`, after the
  import. 581 of its 619 code lines were written in this repository's
  history. It carries the tag because it was split out of the sink bin.
  `deepstream_dsfieldmask.h` declares the stitcher, play-tracker, cropper
  and audio bins, which no release has. Both are the owner's by what the
  measure sees, and each loses the tag when the owner says so.
- `src/apps/hstream-cli/Makefile`, 79 lines, is the sample's. Bazel builds
  the application and nothing names the file. It is removed.
- `configs/deepstream/config_dewarper_action1.txt` and
  `config_dewarper_null.txt`, 44 and 36 lines, are sample configs no code
  reads. They stay out of every AMD package, as the design already says.

### Untagged files that need the same treatment

| File | Lines | Closest file at `v9.2.0` | Of ours | Of theirs | 9.2 text | Earlier only | At import | Since |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `C/deepstream_app.cpp` | 3,055 | `app/deepstream_app.c` | 53% | 67% | 1,582 | 18 | 154 | 615 |
| `C/deepstream_app_config_parser_yaml.cpp` | 994 | `app/deepstream_app_config_parser_yaml.cpp` | 29% | 68% | 335 | 0 | 268 | 235 |
| `Y/deepstream_source_yaml.cpp` | 352 | `yaml/deepstream_source_yaml.cpp` | 40% | 87% | 160 | 5 | 92 | 24 |
| `Y/deepstream_config_yaml.cpp` | 184 | `yaml/deepstream_config_yaml.cpp` | 47% | 90% | 52 | 0 | 46 | 1 |
| `Y/deepstream_dsanalytics_yaml.cpp` | 42 | `yaml/deepstream_dsanalytics_yaml.cpp` | 90% | 91% | 37 | 0 | 0 | 0 |
| `A/deepstream_sources.h` | 460 | `includes/deepstream_sources.h` | 27% | 57% | 116 | 7 | 37 | 121 |
| `A/deepstream_dsfieldmask.cpp` | 1,774 | `src/deepstream_dewarper_bin.c` | 4% | 59% | 456 | 3 | 455 | 561 |
| `C/PipelineApp.cpp` | 11,209 | `app/deepstream_app_main.c` | 2% | 26% | 1,210 | 78 | 1,435 | 7,610 |
| **8 files** | **18,070** | | | | **3,948** | **111** | **2,487** | **9,167** |

`docs/gpu-backend-provenance-audit.md` lists these as staying on NVIDIA's
side under two applications. Under one, an AMD build compiles all eight.
Each is rebuilt: it gets its counterpart's notice and a record, as a tagged
file does. `PipelineApp.cpp` shares 2% of its runs with the sample's
`deepstream_app_main.c`, which is 26% of that file's; `deepstream_dsfieldmask.cpp`
shares 4% with `deepstream_dewarper_bin.c`, the pattern every bin builder
follows.

### Residue

Residue is code that is in neither the 9.2 file nor identifiably written
here: the columns **Earlier only** and **At import**.

| Files | Earlier only | At import |
| --- | ---: | ---: |
| 43 rebuilt tagged sources | 27 | 337 |
| 8 untagged application files | 111 | 2,487 |

- **Earlier only** is where NVIDIA's text of 7.1 or 8.0 would show. In the
  tagged files almost all of it is in those two releases and not in 9.1.1.
  `PipelineApp.cpp` is the exception: most of its 78 lines match 9.1.1, which
  is Apache-2.0 already, and against the tag, whose sources hold more samples
  than the installed SDK's, 54 of them are 9.2 text. Most lines are not
  NVIDIA's earlier text at all. Ten tokens such as `#include <optional>` or a `g_print` with its
  string emptied occur in some sample by chance: 14 of the 22 lines in the
  source bin are this repository's own `HSTREAM_` records and the test
  switches around them. A unit reads each line and says which it is. A line
  that is NVIDIA's earlier text is rewritten in that unit, which then
  changes NVIDIA's object and takes the application gate for that file.
- **At import** is what the history cannot attribute. It was in the tree on
  February 9 and no release read has it. By every sign it was written here
  before the history begins: 1,435 of the 2,487 lines are in
  `PipelineApp.cpp`. Only the owner can say so. His answer covers this class.
  Each unit still puts its own lines in front of him, as ranges with counts,
  before it merges.

The measure has the limits the report states. It compares runs of ten
tokens, so a short edit hides its neighbours, and it has read four releases
and nothing older. Text taken later from a source that is in none of the
four would count as written here.

`scripts/application_residue.py`, which unit 1 adds, prints the table rows
and the line ranges for any file. It needs the four releases' sources, which
are on the development hosts and cannot be in the repository: 7.1 and 8.0
are proprietary.

### How a file is stored and held to upstream

One manifest. `third_party/deepstream/MANIFEST` already names the
repository, the tag, the commit and the licence, and
`scripts/sync_deepstream_sources.py --check` with
`//scripts:deepstream_pin_test` already holds the tree to it. A second
manifest could name another commit. Two new kinds of line:

- `replaces HASH LOCAL UPSTREAM`: the file at `LOCAL` is the pinned commit's
  file `UPSTREAM`, byte for byte. It stays where it is, under the name it
  has, so no build file, include or object path moves. No second copy goes
  under `third_party/`. The check hashes the local file.
- `rebuilt HASH LOCAL UPSTREAM`: the file at `LOCAL` is built on `UPSTREAM`,
  whose hash at the pinned commit is recorded. The base is not copied into
  the tree: nothing compiles it, and the residue needs the earlier releases
  in any case. The check holds the local file's notice.

`--upstream` and `--compare` read both kinds from a checkout at the pinned
commit, as they read the pin's files. `--installed` compares the `replaces`
files with an installed SDK of the pinned version and leaves the bases out:
six of them differ between the installed 9.2.0 SDK and the tag. The Jetson's
9.1.1 SDK is reported and not compared, as now.

Notices:

- A replaced file carries upstream's notice, because it is upstream's file.
- A rebuilt file opens with its base's notice unchanged, then one comment:
  that HockeyMONStream changed the file, from which upstream file, and that
  the manifest has the hash. Apache-2.0 asks for both. This repository's
  changes stay under its default licence, so the file is `Apache-2.0 AND
  GPL-3.0-or-later`, unless the owner licenses his changes to these files
  otherwise.
- A file that is the owner's loses the tag and takes the default.

`LICENSING.md` gains a section with two lists, the replaced files with their
upstream paths and the rebuilt files with their bases, and its sentence
about proprietary source in the CLI names what is still tagged. It changes
in the unit that changes the first file, not here.

The licence check does not change. `scripts/check_licence_tags.py` and the
aspect in `bazel/licence.bzl` read each file a ROCm target names. A file
that loses the tag passes. `TAGGED_ALLOWED` fails a build when its file is
no longer tagged, so unit 7 takes its one entry out in the same change. After
unit 7 five files carry the tag, and no ROCm target names any of them.

Nothing reformats a replaced file: the repository has `.clang-format` and no
script that applies it. `--check` would fail on the hash if someone did.

### Whether the replacement check is practical

The design's check: the file keeps its name and language, its content equals
the pinned file by hash, and its NVIDIA object is equal by `cmp` with
`__LINE__` fixed for that file.

- **Name and language.** Yes. Upstream's sources are C and are compiled here
  as C++ today, token for token.
- **Hash.** Yes, once unit 1 has taught the manifest the `replaces` line.
- **The object, for the four sources.** Yes. `NVGSTDS_ERR_MSG_V` prints
  `__func__` and `__LINE__`, so a reformatted source compiles to an object
  with other numbers in it. With `-D__LINE__=0` on base and head the two are
  the same file: tried here with GCC 15.2, which accepts the definition with
  a warning. `--config=opt` has no `-g`, so there is no line table. Bazel
  gives one file the option with `--per_file_copt`. Only
  `gst-dsxvideoconvert` builds with `-Werror`.
- **The object, for the nine headers.** Not needed. They declare structs and
  functions and hold no code. A header's own line numbers reach no object.
  The check is the stronger one: every NVIDIA deliverable hash-equal.
- **What the check does not show.** The shipped objects of the four sources
  do change: the line numbers their error messages print. Nothing reads
  those.
- **On the Jetson.** The same. Base and head are both compiled against the
  installed 9.1.1 headers, and the thirteen compare the same way with
  9.1.1's files, so the text asks nothing of 9.2's headers. The comparison is made where a
  sysroot is, on `meshy`, or on `stubby`.

A rebuilt source has the same problem and the same answer: its new notice is
longer than the old one, every line below it moves, and its object is
compared with `__LINE__` fixed.

## The seams

A seam is a place where the application names something only NVIDIA's build
has. 1,138 such names are in 83 of the application's 196 files, 67,074
lines: 156 elements by factory name, 78 memory names, 160 CUDA names, 76
X11 and GLX calls, 75 smart-record names, 142 broker names, 22 version
names, 9 TensorRT names, and 420 SDK types and functions. Most are inside
files that stay NVIDIA's.

What matters is what the files both builds compile name. In
`PipelineApp.cpp`, `configurator.cpp` and `deepstream_app.cpp`:

- 123 calls to 80 functions of headers that are bound to NVIDIA's side;
- 83 direct names: 51 in `PipelineApp.cpp`, 3 in `configurator.cpp`, 29 in
  `deepstream_app.cpp`;
- 17 more in `deepstream_dsfieldmask.cpp`, which builds the stitcher, play
  tracker and cropper bins for both.

That is 223 call sites in four files. The configurator is the surprise:
9,937 lines, three direct names and five calls.

The application also holds its pipeline and its configuration by value, in
`AppCtx`, `NvDsPipeline` and `NvDsConfig`. `PipelineApp.cpp` names members of
`AppCtx` 599 times and `deepstream_app.cpp` 345 times. That is not a seam.
Once the headers of unit 3 are rebuilt the structs compile for AMD, and the
AMD sides fill them.

The interface of most seams exists already: the application calls a bin
builder and a set of functions over the bin it filled. The AMD side of a
seam is another definition of the same functions.

| Seam | NVIDIA's side | Call sites in the shared files | On AMD today | Missing on AMD |
| --- | --- | --- | --- | --- |
| 1. Sources: playlists, the pair barrier, pause accounting, seek, bounded runs | `deepstream_source_bin.cpp`, 5,694 lines | 54 calls to 24 of the 35 functions `deepstream_sources.h` declares; `multi_src_bin` named 98 times, 45 of them to read a field | `VaStereoGraphSource`, `VaStereoSourceBin`, `VaStereoSourcePump`, `VaStereoVideo`, `VaVideoPlaylist`, `VaVideoReader`: 1,926 lines | A thread that drives the pump. Answers to the 24 functions: the three pause reasons, the frame limit's state, initial offsets, source replacement at a seek |
| 2. Audio branches | `create_hmaudio_bin` and the branch builders, lines 154 to 660 and 1549 to 1774 of `deepstream_dsfieldmask.cpp`; the audio pads of the source bin | 1 call; `hmaudio_bin` and `hmaudio_config` named 33 times | `media/AudioPlaylist`, `Mp4AudioReader`, `AudioCoverage.h`, `ProgramAudioConfig`: 769 lines. Each bridge reads its own track | An independent file or ALSA input, routing, network audio |
| 3. Sinks and encoders | `deepstream_sink_bin.cpp`, 2,446 lines; `EncoderDimensions`, `ArchiveWatermark`, `WebRtcSignaling` | 15 calls to 11 functions; the encoder probe at `configurator.cpp:7419`; `sink_bin.sub_bins[].sink` read 6 times | `ProgramHandoffSink`, `VaProgramBridge`, `VaProgramSink`, `VaSinkConversion`, `VaStitchedArchiveBranch`, `ProgramFileOutput`, `ProgramArchiveConfig`: 4,817 lines | `create_sink_bin` over them. The end of a stream, a pause and an error carried between the application's pipeline and each output's own. A codec answer for `configure_archive_codecs`. Network sinks |
| 4. Model preparation | `TensorRtModelCache.cpp`, `PlayerModelCache.cpp`, `DetectorPreprocessingCheck.cpp`, the BF16 builder | 5 calls from `PipelineApp.cpp` | `gpu/migraphx/MigraphxCache`, `MigraphxSession`, `ProgramDetectorSettings`, `HipDetector`: 1,392 lines | BF16 and INT8. Player models |
| 5. Preview and process initialisation | `HmGpuPreview.cpp`, 2,637 lines; `configure_source_preview_sinks`, 630 lines of `PipelineApp.cpp`; `XWindow.cpp` | 25 calls to 18 functions; 22 X11 calls; 9 converter and memory names | `VaProgramSink`'s preview, the bridge's Stitched and camera previews, `PreviewFrameCapture`, `VaOffscreenDisplay`, `gpu/AmdRuntime`. `PreviewRouteOwner`, `PreviewRouteGraph` and `SelectedPreviewStream` are portable already | The browser's target and its overlay painter |
| 6. Detector, mask and tracker | `deepstream_primary_gie_bin.cpp`, `deepstream_tracker_bin.cpp`, `TiledInference.cpp`, `AsyncInferenceSeekRecovery.cpp`, `gstdsfieldmask.cpp` | 4 calls; the tracker's two pad events at `PipelineApp.cpp:10847`; the detector's and the tracker's element handles read 5 times | `hminfer`, `hmtracker`, `hmfieldmask` with its played-mask reader, `NativeTracker`: 1,286 lines | The three bin builders over them. Appearance reassociation |
| 7. Batching | `set_streammux_properties`; the mux choice at `PipelineApp.cpp:1101`; the demux at `deepstream_app.cpp:2304` and `:2417` | 2 calls, 3 names | `hstreamlosslessmux` and `hstreambatchdemux` from the pin | The deadline mode, for live inputs |
| 8. The converter and memory names | `NVDS_ELEM_VIDEO_CONV`, `nvbuf-memory-type`, `memory:NVMM` | 28 uses of the macro, 11 of them in the shared files | `dsxvideoconvert` on HIP takes the same names | A table that says which factory each name is on each backend |
| 9. Sample features outside the product: OSD, tiler, dewarper, analytics, secondary inference, broker, cloud messages, smart record | Twelve sources, `deepstream_c2d_msg.cpp` among them | 12 calls, 16 broker names and 8 custom-message calls in `deepstream_app.cpp` | Nothing | Nothing. Refused by name. The calls to SDK functions the pin does not hold are compiled out |
| 10. Version and device identity | `nvds_version_print`, CUDA device queries, TensorRT's GPU name | 18 names in `PipelineApp.cpp` | `common/GpuMemoryProfile` on HIP | A `--version` answer |
| 11. Calibration staging and the player scan | `Int8FrameSampler.cpp`, `DeepStreamPlayerFrameScan.cpp`; the rest is the application's own stage flow | `PlayerFrameScanGraph`, which is a seam already | A second staging: `AmdCalibrationGraph`, `AmdStitchedPlayback`, `AmdPlayerScanGraph`, `Calibrate` in the launcher | INT8 sampling |

The design named the first six. Seven to eleven are what the count found.

The interface of each:

1. `create_multi_source_bin` and the functions of `deepstream_sources.h`,
   with `NvDsSrcParentBin` as a handle. Unit 15 adds a function for each
   field the application reads today: whether there is a playlist, whether
   pairs are exact, whether offsets are configured, whether a source is live.
2. `create_hmaudio_bin`. On AMD it builds nothing in the graph and tells the
   sinks which camera's track to read.
3. `create_sink_bin`, `create_demux_sink_bin`, `destroy_sink_bin`, the render
   and normal-speed setters, and a codec query for the configurator.
4. One call that prepares the launch's models and returns what the
   detector's bin needs.
5. A builder that takes the route owner and returns `PreviewRouteGraph` taps,
   the per-sink operations `HmGpuPreview.h` declares, and one call before
   GStreamer starts.
6. `create_primary_gie_bin`, `create_dsfieldmask_bin`, `create_tracking_bin`,
   and two operations at a seek: the detector's flush recovery and the
   tracker's stream reset.
7. `set_streammux_properties` and the factory table.
8. The factory table of unit 13. The names keep NVIDIA's spelling on AMD, as
   Decision 1 of the design has it.
9. Hooks that an NVIDIA-only source registers. AMD registers none.
10. Three answers: the version text, the device's name and its memory.
11. `PlayerFrameScanGraph` as it is, and a sampler for INT8.

### What becomes of the AMD launcher

**Becomes a seam's AMD side.** The owners under the launcher: the stereo
source and its readers, the audio playlist, the handoff sink, the bridge and
the sink, the model cache and the detector, the three elements, the runtime
selection and the frame capture. About 11,200 lines. They keep what they do.
The sources and the sinks gain a thread and a place on the application's bus.

**Duplicates the NVIDIA application and goes away.**

| Part | Lines | What the application has for it |
| --- | ---: | --- |
| `AmdPipelineApp.cpp`, `AmdPipelineOptions.*` | 3,378 | `main`, the 58 options and the run of `PipelineApp.cpp` |
| `StreamingProgram.*`: graph assembly and `Render`, a loop of 1,824 lines | 2,780 | `create_pipeline`, `create_common_elements` and the bin builders; the main loop, the commands, pause and seek |
| The `Program*Config` resolvers, the admission table, the runner choice | 2,729 | `configurator.cpp` and the YAML parsers |
| Runtime control: `ProgramRuntimeControl`, `RuntimeProperties`, `PipelineInspector`, `OutputEpochs`, `LiveRotationEpoch`, `LiveRotationDesk`, `ScoreboardSelectionWatch`, `RecordedSeekCamera`, the progress screen's feed | 2,328 | The runtime commands of `PipelineApp.cpp`, lines 5543 to 7663, 2,121 lines; its seek, whose two largest functions are 506 lines; `handle_element_message` |
| Calibration: `AmdCalibrationGraph`, `AmdStitchedPlayback`, `AmdPlayerScanGraph`, `AmdPlayerFrameScan`, the generation and rotation rules | 2,630 | The application's stages, restart and scan |
| The default runner: `gst-amd-program`, `AmdProgramProcessor`, `AmdVideoStages` | 2,214 | The graph |

That is 16,059 lines. Rules in them that NVIDIA's code does not have move
into the shared code or into an AMD side, not into a third place. The rules
of a rotation during Play in `OutputEpochs` and `LiveRotationEpoch` are the
clearest case: unit 25 says which the application's own transaction already
makes.

**Has no NVIDIA counterpart.** `runtime.amd.*` settings and the three VA
import modes. `HSTREAM_AMD_PROGRAM_RUNNER`, `hstream-cli-streaming` and the
`HSTREAM_AMD_RUNNER` record, which go with the launcher. The standalone
`--clean` that selects no runtime. `HSTREAM_AMD_PREVIEW_OFFSCREEN`. The rule
that a paced picture is given the audio that covers it. The refusal of a
rotation NVIDIA cannot name. `HSTREAM_SEEK_TRACKER`. Each is kept as an AMD
side's behaviour or dropped, in the unit that reaches it.

## The order

29 units to the retirement of the AMD launcher. Each is one pull request and
leaves both backends shipping what they ship.

| Unit | What it changes | Measure that NVIDIA is unchanged | AMD gate | Unblocks |
| --- | --- | --- | --- | --- |
| 1. Manifest and tools | The two manifest lines, the check, `scripts/application_residue.py` | Deliverables hash-equal | The pin's three tests and the ROCm set on `rocky` | 2 to 7 |
| 2. Replace the thirteen, and the version header | 14 files | Headers: deliverables hash-equal. Sources: each object equal by `cmp` with `__LINE__` fixed. The version header: `--version` says 9.2.0 | The ROCm set | 3 |
| 3. Rebuild the model's headers | 15 tagged headers, `deepstream_sources.h`, `deepstream_dsfieldmask.h` | Deliverables hash-equal | The ROCm set; a ROCm target compiles `deepstream_app.h` | 4 to 6, 9 |
| 4. Rebuild the parsers | 13 tagged and 3 untagged YAML parsers, the two key-file parsers, the application's YAML parser: 19 files | Each object equal with `__LINE__` fixed | The ROCm set | 9 |
| 5. Rebuild the helpers and small bins | `deepstream_common.cpp`, `deepstream_perf.cpp`, `deepstream_streammux.cpp`, eight sample bins, the detector's and tracker's bins; `WebRtcSignaling.cpp` loses the tag: 14 files | The same | The ROCm set | 9 |
| 6. The three application sources | `deepstream_app.cpp`, `PipelineApp.cpp`, `deepstream_dsfieldmask.cpp`: notices and records | The same | The ROCm set | 17 |
| 7. The structural files | Two YAML files rebuilt; `TAGGED_ALLOWED` loses its entry; the Makefile goes | The configurator comparison of `docs/reference-run.md` equal; the packaged tree equal but for the two files' comments | The 12 targets that name the file build; the licence check has no exception | 28 |
| 8. The session comparison | A tool that records a scripted NVIDIA session and compares two in a normal form | Deliverables hash-equal. Base against base compares equal | None | 10 to 16 |
| 9. Split `deepstream_apps_common` | One NVIDIA-only target of 40 sources becomes the model, the parsers, the shared bins and NVIDIA's sides | Deliverables hash-equal, or equal by symbol with the plugin gate if link order moved | The ROCm set builds the first three | 17 |
| 10. Version and device identity | 18 names leave `PipelineApp.cpp` | The application gate | None | 17 |
| 11. Windows and preview sinks | 22 X11 calls and `configure_source_preview_sinks` move behind a builder that returns route taps | The application gate, with a preview route switch in the session | None | 24 |
| 12. Model preparation | Five calls become one | The application gate | None | 20 |
| 13. The factory table | The converter, the mask element, the mux, the demux and the encoder probe resolve per backend | The application gate | None | 19, 20 |
| 14. Sample features | Broker, cloud messages, smart record and the REST messages leave `deepstream_app.cpp` for an NVIDIA-only source | The application gate | None | 17 |
| 15. Sources through functions | The 45 field reads of `multi_src_bin` become calls | The application gate, with a seek in the session | None | 19 |
| 16. Sinks and audio through functions | The sink handles and the audio branch builders move to NVIDIA's side | The application gate | None | 21 |
| 17. The application links for AMD | `hstream-cli-one`, AMD-only and manual: the application's sources with AMD sides that refuse by name | Deliverables hash-equal, as for every unit from here | Builds on `rocky` with no NVIDIA SDK. `--version`, `--help`; each of the 58 options accepted or refused by name | 18 |
| 18. Configuration | The configurator runs on AMD to its resolved document; the cleans | The same | The configurator comparison against NVIDIA's document for the reference game, every difference named | 19 |
| 19. Sources | The self-driving stereo source behind the source functions | The same | Stitched playback of a saved game into `FAKE` on both Radeons; bounded runs hold `ceil(length × rate)` pairs | 20 |
| 20. Detector, mask, tracker | The three bin builders and model preparation on AMD | The same | Program into `FAKE`; the 3,596 camera rectangles of the reference recording equal the launcher's | 21 |
| 21. Sinks and audio | `create_sink_bin` over the bridge; the four archives; publication | The same | The archive comparison; `clip_length_test`; a managed run publishes; a first reading of the frame-rate floor | 22 |
| 22. Pause and commands | Pause accounting on AMD; the application's command handlers | The same | The lifecycle list's pause, property, tone and progress cases | 23 |
| 23. Seek | Source replacement, the tracker's reset, the recorded camera | The same | The seek cases; the contracts' seek sequence | 24 |
| 24. Preview | `RENDER`, the desktop's channels, the layers, the capture, normal speed with sound | The same | The preview cases; the desktop's seek check on both Radeons | 25 |
| 25. Calibration | The application's stages on AMD; rotation during Play; the scoreboard's selection | The same | The calibration lifecycle; the saved-view edits; the rotation and selection cases | 26 |
| 26. The rest of what the launcher has | Telemetry, the rink map, rink framing, the player scan | The same | Both lifecycle lists against the one application | 27 |
| 27. Cutover | In a ROCm build `hstream-cli` is the one application | The same | Every row the launcher has. The desktop's cases. No slower than 5.284 fps on the reference run, within the card's memory | 28, 29 |
| 28. The AMD package | The package, its layout, `run.sh` | The NVIDIA package's tree equal | Installed: `--version`, a short run, a managed run that publishes; the scan for tagged files | |
| 29. Retire the AMD launcher | The 16,059 lines above, their tests and documents | The same | The ROCm set | Milestones 10 and 11 |

The application gate is the design's plugin and application gate: the CUDA
suite, both NVIDIA memory profiles, the reference run's budget, the session
comparison, the Jetson cross-build, and a Jetson hardware run where a Jetson
path is touched. For those units the linked deliverables are also compared by
symbol, so that only the objects the unit names differ.

Units 11, 12, 13, 15 and 16 need not come before 17. Unit 17 needs 1 to 10
and 14: the files, the gate's tool, the split, and the two cuts that take
unpinned SDK functions out of what AMD links. The other five can each wait until the AMD
unit that needs it, which puts the first AMD run five units earlier.

**When the one application first runs on AMD.** At unit 17, and the first
thing is its option table and `--version`. The first graph is unit 19:
Stitched playback of a saved game into `FAKE`. The first Program picture is
unit 20 and the first archive unit 21.

**When the ROCm build's `hstream-cli` becomes it.** At unit 27, after the
gate. Until then `hstream-cli-one` is a separate ROCm target, as
`hstream-cli-streaming` is today.

### Unit 1: the manifest and the tools

Files: `third_party/deepstream/MANIFEST`, `third_party/deepstream/README.md`,
`scripts/sync_deepstream_sources.py` and its test,
`scripts/application_residue.py` and a test, `scripts/BUILD.bazel`. No
source, no notice.

1. The manifest's header says what `replaces` and `rebuilt` mean. No such
   line is added yet.
2. `--check` reads them. For `replaces` it hashes the local file. For
   `rebuilt` it requires that the local file opens with a comment that names
   `Apache-2.0` and no tag, followed by a comment that names the upstream
   path. It refuses a local path under `third_party/`, a path named twice,
   and an upstream path the tag does not have when `--compare` is given.
3. `--upstream` rewrites a `replaces` file from the checkout and the hash of
   a `rebuilt` base. `--installed` compares the `replaces` files with an SDK
   of the pinned version and no base.
4. `scripts/application_residue.py --upstream CHECKOUT --earlier DIR...
   FILE...` prints, for each file, its closest file at the pinned commit, the
   two shares, the four line counts of this document and the line ranges of
   the two residue columns. It imports the
   report's tokenizer, so the two cannot disagree. Its test runs it on a
   small tree with four made-up releases.
5. The test of the sync script gains a case for each refusal.

Checks: `//scripts:deepstream_pin_test`,
`//scripts:sync_deepstream_sources_test`, the residue script's test, on a
CUDA host, on `rocky` and in the Jetson configuration. The residue script,
run on a development host, reproduces the tables of this document.

Gate: the pin and tooling rows of the design. NVIDIA deliverables hash-equal
to base under `--config=opt` and `--config=opt --config=jetson`: the mux's
patch step reads the manifest, and its copies must not change. The ROCm set
on `rocky`.

### Unit 2: replace the thirteen, and the version header

Files: the thirteen of the first table, `A/deepstream_app_version.h`, the
manifest, `LICENSING.md`, `docs/gpu-backend-provenance.md`.

Three commits, so that each has its own measure.

1. **The nine headers.** Each becomes the file `git show
   v9.2.0:src/apps/common/includes/NAME` prints, and gets its `replaces`
   line. Measure: every NVIDIA deliverable hash-equal to base, both
   configurations.
2. **The four sources.** Each becomes upstream's `.c` file under its `.cpp`
   name. Measure, for each of the four objects: build base and head with
   `--per_file_copt=src/apps/apps-common/NAME\.cpp@-D__LINE__=0,-Wno-builtin-macro-redefined`
   and compare with `cmp`. Then a normal build, in which the deliverables
   that link those four objects differ and no other does, and the CUDA suite.
3. **The version header.** It becomes 9.2's. Measure: `PipelineApp.o` is the
   one object that differs; `hstream-cli --version` prints `deepstream-app
   version 9.2.0`. The pull request says so in its first lines.

Before the first commit: `tokdiff`, the token comparison this document used,
on all thirteen against the pinned commit, expecting eleven equal and two
with the include order.

Checks: `--check` passes with fourteen `replaces` lines. 53 files carry the
tag. The provenance report, regenerated, lists the
fourteen with Apache-2.0 as their own notice.

Gate: as measured above, on x86-64 and in the Jetson configuration. The ROCm
set, which compiles none of these yet. Residue to show: none.

### Unit 3: rebuild the model's headers

Files: the fifteen tagged headers among the rebuilt files
(`deepstream_audio_classifier.h`, `deepstream_common.h`,
`deepstream_config.h`, `deepstream_config_file_parser.h`,
`deepstream_config_yaml.h`, `deepstream_dsexample.h`, `deepstream_gie.h`,
`deepstream_perf.h`, `deepstream_primary_gie.h`,
`deepstream_secondary_gie.h`, `deepstream_secondary_preprocess.h`,
`deepstream_sinks.h`, `deepstream_streammux.h`, `deepstream_tracker.h`,
`C/deepstream_app.h`), the untagged `deepstream_sources.h`, and
`deepstream_dsfieldmask.h`; the manifest, `LICENSING.md`, the report.

1. Run the residue script on the seventeen and put its ranges in the pull
   request: 12 lines earlier only and 175 at import in the fifteen, 7 and 37
   in `deepstream_sources.h`, 145 at import in `deepstream_dsfieldmask.h`.
   The earlier-only lines are named one by one: `deepstream_sinks.h:146-147`
   and `deepstream_app.h:182` are struct members,
   `deepstream_config_file_parser.h:298` is a prototype, and the others are
   `#include` lines and an `#endif`. The owner answers before the merge.
2. Each of the sixteen with a counterpart gets its base's notice, the change
   comment and its `rebuilt` line. No code line changes.
3. `deepstream_dsfieldmask.h` loses the tag on the owner's word and takes
   the default notice.
4. A member that is NVIDIA's earlier text and not in 9.2 is rewritten here
   only if the owner's answer does not cover it. That would change a struct
   and take the application gate.

Checks: `--check` with sixteen `rebuilt` lines. A scratch ROCm target that
includes `deepstream_app.h` and nothing else compiles on `rocky`: the model
is free of the tag and of headers the pin lacks. 37 files carry the tag.

Gate: every NVIDIA deliverable hash-equal to base, both configurations: a
header's notice and its line numbers reach no object. If one differs, the
header holds code that prints a line, and that source is compared with
`__LINE__` fixed. The ROCm set.

## What ships on AMD meanwhile

The ROCm build's `hstream-cli` is the AMD launcher, with its default runner
and the shared graph, until unit 27. `make perf-rocm` and the desktop do not
change.

Work on it that stops:

- The cutover of its default runner to the shared graph, and what was owed
  for it: the streaming list in `amd_program_lifecycle_test`, the managed
  telemetry test on the shared graph, the desktop's cases as that cutover's
  gate.
- First-party structural files for AMD. `configs/amd_streaming_archive.yaml`
  stays as it is until unit 29.
- The configurator's split and a first-party reader of its document. No
  logic moves out of `PipelineApp.cpp` into a library so that a second
  application can call it.
- New options and new features in `AmdPipelineApp.cpp`,
  `AmdPipelineOptions.cpp` and `StreamingProgram.cpp`: the options the
  launcher lacks, 17 of the application's 58, the typed tone transaction,
  the five refused rows, the stitched archive in calibration playback.
- New tests that hold an answer only the launcher gives.

Work that continues:

- The elements and owners that become AMD sides: `hminfer`, `hmtracker`,
  `hmfieldmask`, the HIP converter, the VA readers, the bridge, the sink, the
  model cache, the runtime selection. A feature or a fix there serves both
  routes.
- Defects in what ships. The launcher is what AMD users run for 27 units.
- Qualification: the detector's gate, the colour policy, the conformance
  cases, sound devices.
- Desktop work that does not depend on which runner plays.

At unit 29 the launcher's tests go with it, with one exception. The Python
lifecycle harness, 4,071 lines, drives a CLI by its records, so it stays and
its cases run against the one application from unit 26. A case that holds a
launcher-only answer is deleted. `docs/amd-gpu.md` loses its sections on the
two runners and keeps their hardware results. `AGENTS.md` loses its two
paragraphs on the AMD CLI.

## What it changes for the open list

The 25 entries of "What is still open" in the description of
[https://github.com/cjolivier01/HockeyMONStream/pull/701](https://github.com/cjolivier01/HockeyMONStream/pull/701).
One application removes 4, changes 10 and leaves 11.

| # | Entry | Effect |
| ---: | --- | --- |
| 1 | The shared graph as the standard ROCm CLI's runner | Removed. The cutover is not made. The default runner keeps its limits until unit 27 |
| 2 | Which structural file the ROCm desktop names | Changed. The application's own file, rebuilt at unit 7, for both backends |
| 3 | Memory on the 8 GiB card | Left. Measured again at units 21 and 27 |
| 4 | Laplacian blending with other than eleven levels | Left. Unit 19 reads where the refusal is |
| 5 | Five refused rows | Changed. Single-panorama playback and a run with a stage off are the application's and come with units 19 to 21. The other three are AMD sides' work |
| 6 | Tests that hold the default runner's answers | Removed |
| 7 | Desktop cases on the shared graph | Changed. They are part of unit 27's gate, against the one application |
| 8 | The AMD package and the installed comparison | Changed. Unit 28, from the one application |
| 9 | Ten NVIDIA options and the typed tone transaction | Removed. The options exist from unit 17, each refused by name until delivered; the transaction is the application's handler at unit 22 |
| 10 | Shared-graph recordings refused by original-camera replay | Changed. The one application writes the application's launch envelope. Unit 26 says whether the reason for the refusal is gone |
| 11 | `review_sigint` and `review_sigterm` at the cutover gate | Changed. At unit 27's gate |
| 12 | Detector BF16 and INT8 | Left |
| 13 | The experiment task's GPU stages on a ROCm profile | Left |
| 14 | AMD patterns for `CalibrationFailure` | Left |
| 15 | The stitched archive in Stitched calibration playback | Changed. The application's calibration-only graph has its sinks; unit 25 |
| 16 | The cases not run | Left. Run against the one application |
| 17 | A Stop during the playback restart reports a failure | Removed at unit 27: the line is the launcher's. A defect in what ships until then |
| 18 | The two backends begin on neighbouring source frames | Left, and now a decision: which rule the AMD source keeps |
| 19 | Detector qualification | Left |
| 20 | A colour policy | Left |
| 21 | Conformance cases; other configurations through the shared elements | Changed. Other configurations are what the application brings |
| 22 | Milestone 10 | Left |
| 23 | Milestone 11 | Changed. `--encode-job` and with it `hstream-job` come at the cutover. The browser's target and the web adapter's NVIDIA-only libraries stay |
| 24 | Milestone 12 | Changed. The whole launcher is retired, both runners, at unit 29 |
| 25 | Audio on AMD | Left |

## Risks, and what would make this wrong

**Size.** Eleven seams. 223 call sites in four shared files. 59 tagged
files replaced or rebuilt and 8 untagged ones rebuilt. 29 units, 7 of them
under the application gate. 16,059 lines of AMD launcher retired at the end,
and about 11,200 kept as AMD sides.

- **The process model.** The AMD owners are driven by their caller's
  thread. Under the application they are driven by a pipeline: a source that
  runs its own thread, sinks that follow a state change, an end of stream
  that waits for a file's commit. The behaviours that cost most on AMD are
  exactly these: the pause protocol, the paced picture and its sound, the
  capture behind a seek. Units 19, 21, 22 and 24 earn each again.
- **Seven cuts in shared NVIDIA code, with a gate that is half built.** The
  budget and the configurator comparison exist. The session comparison does
  not. The largest moves are `configure_source_preview_sinks`, 630 lines,
  and the seek, whose two largest functions are 506.
- **Three AMD code paths for 27 units.** The default runner, the shared
  graph and the one application. The launcher's lifecycle lists and the
  desktop's cases pass against the first two and must pass against the third.
  Twelve AMD test targets under `src/apps/hstream-cli` drive the launcher.
- **The owner's word on `PipelineApp.cpp`.** 1,435 of its lines were in the
  tree at the import and are in no release. If that text is not his, the file
  cannot be compiled for AMD and there is no one application.
- **Where the two applications differ on purpose.** For a start between two
  frames AMD takes the pair at or after it and NVIDIA the frame that holds
  it. AMD runs a command when its line ends, NVIDIA at the byte. AMD takes a
  fraction of a second as a time limit, NVIDIA whole seconds. AMD keeps FP32
  where NVIDIA's low-memory profile picks FP16. AMD's cleans start no
  runtime. Each is kept behind a seam or made the same, and making one the
  same changes what ships on one backend.
- **The model is NVIDIA's shape.** `NvDsSinkEncoderConfig` holds NVENC's
  bitrate units and keyframe properties, `NvDsGieConfig` an `nvinfer` file,
  `NvDsTrackerConfig` a low-level library. The AMD sides translate. NVENC and
  VA disagree, and the design already lists where.
- **Plugins.** The NVIDIA CLI stages its plugins from
  `//src/gst-plugins:hstream_runtime_plugins`. The AMD launcher links its
  elements in, and the desktop stages none for it
  (`HStreamWindow.cpp:5034`). The one application does one or the other on
  AMD, and the package follows.
- **The desktop, the job exporter and the web.** The desktop starts its
  build's CLI and reads its records; it has 10 branches by backend and its
  test 17. `hstream-job` exports `--encode-job`, which only the application
  takes. HockeyMONWeb's supervisor reads the same records. A record the
  launcher prints and the application does not, or the reverse, shows there.
- **The Jetson.** Its SDK is 9.1.1 and the pin is 9.2. The replaced text is
  the same in both. A rebuilt file's base is 9.2's, and its content is what
  the Jetson compiles today.

What would make the route wrong: an AMD source or sink that cannot hold the
frame-rate floor or the 8 GiB card once it follows a pipeline; a cut whose
NVIDIA cost the budget does not cover; or residue the owner's answer does
not cover in a file the application cannot do without.

## What the owner still has to decide

1. For each unit, its residue. First of all: that the text which was in the
   tree on February 9 and is in no release is his, 2,824 lines in the files
   to rebuild.
2. The licence of his changes inside a rebuilt file. The default makes the
   file `Apache-2.0 AND GPL-3.0-or-later`.
3. `--version`: 9.2.0, or the line gone.
4. Whether the source bin and the sink bin are ever rebuilt. Nothing needs
   it.
5. The five differences above: kept or made the same.
6. Whether an AMD package ships from the launcher before unit 28.
7. That `WebRtcSignaling.cpp` and `deepstream_dsfieldmask.h` are his, so that
   they lose the tag at units 5 and 3.
