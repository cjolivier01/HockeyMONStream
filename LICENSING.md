# HockeyMONStream licensing

The default license for original HockeyMONStream code and documentation is the
GNU General Public License as published by the Free Software Foundation,
either version 3 or (at your option) any later version
(`GPL-3.0-or-later`). [Full GPLv3 text](LICENSE.md).

Chris Olivier also grants this license for the contributions he owns in
earlier HockeyMONStream revisions, back to their first appearance, wherever
the project default applied. Recipients of earlier copies may continue to
use those copies under the terms they received.

## Component licenses

- Material imported under DeepStream-Yolo's MIT license retains its
  [original notice](third_party/DeepStream-Yolo-LICENSE.txt), including the
  copyright notices for Marcos Luciano Piropo Santos and NVIDIA.
- Files and components with their own terms keep those terms. Examples include
  the Apache-2.0 `dsxvideoconvert` plugin, the MIT-licensed `kmeans` library
  and the CC0 camera lens catalog.
- `third_party/deepstream/` contains unmodified copies of the Apache-2.0
  sources NVIDIA publishes for DeepStream. The ROCm build uses these files.
  Each imported file retains its upstream notice.
  `third_party/deepstream/LICENSE` contains their license, and
  `third_party/deepstream/MANIFEST` records the upstream repository, commit
  and SHA-256 of each imported file. NVIDIA builds use the separately
  installed DeepStream SDK.
- NVIDIA-derived files marked `LicenseRef-NvidiaProprietary` carry NVIDIA's
  proprietary-use notice. Use and redistribution of that material require the
  applicable NVIDIA permissions. NVIDIA DeepStream and other SDKs have their
  own license terms. 5 files carry the tag: 3 C++ sources
  under `src/apps/apps-common` and
  `src/gst-plugins/gst-fieldmask`, and two sample configuration files under
  `configs/deepstream/`. The NVIDIA build compiles
  the tagged sources into the CLI and into what links the same libraries.
  Redistributing a combined binary requires permission for the
  combination under all applicable licenses. A ROCm build compiles no
  tagged file and names none: `bazel/licence.bzl` fails a ROCm build in
  which a target names one, and lists no exception.
- Fourteen files of the NVIDIA application are NVIDIA's published
  Apache-2.0 files and no longer carry the tag. They are listed under
  [DeepStream application files](#deepstream-application-files).
- Seventeen headers of the NVIDIA application are built on NVIDIA's
  published Apache-2.0 files. Each opens with its upstream file's notice and
  then says that HockeyMONStream changed it. Sixteen of them carried the tag.
  They are listed under [Files built on NVIDIA's](#files-built-on-nvidias).
- Nineteen configuration parsers of the NVIDIA application are built on
  NVIDIA's published Apache-2.0 sources in the same way: the sixteen YAML
  parsers and the key-file parser of `src/apps/apps-common`, and the
  application's own two. Fifteen of them carried the tag and four carried
  no notice. They are listed with the headers under
  [Files built on NVIDIA's](#files-built-on-nvidias).
- Thirteen more sources of the NVIDIA application are built on NVIDIA's
  published Apache-2.0 files in the same way: three helpers, eight of the
  sample's bins, and the detector's and the tracker's bins. All thirteen
  carried the tag. They are listed in the same table.
- Three more sources of the NVIDIA application are built on NVIDIA's
  published Apache-2.0 files in that way:
  `src/apps/hstream-cli/deepstream_app.cpp`,
  `src/apps/hstream-cli/PipelineApp.cpp` and
  `src/apps/apps-common/deepstream_dsfieldmask.cpp`. None of the three
  carried a notice. Each descends from a sample of NVIDIA's and is built on
  the sample file it came from. They are listed in the same table.
- `src/apps/hstream-cli/DeepStreamBackendIdentity.cpp` holds
  statements that were in `PipelineApp.cpp`, and three passages of them are
  the sample's: the version the application prints, the words it introduces
  its options with, and a question to CUDA about the device. So it is built on the sample file `PipelineApp.cpp` is
  built on, opens with the same notice and is listed in the same table.
- `src/apps/hstream-cli/DeepStreamSampleFeatures.cpp` holds the sample
  application's optional features, which were split out of
  `deepstream_app.cpp`. It is built on the file that source is built on,
  the sample's `deepstream_app.c`, opens with the same notice, and is
  listed in the same table.
- `src/apps/apps-common/DeepStreamSourceErrors.cpp` holds what the sample
  application does about an error one of its sources posted and what its
  teardown forgets of the sources, which were split out of
  `deepstream_app.cpp` as well. It is built on the same file, opens with
  the same notice, and is listed in the same table.
- `src/apps/apps-common/deepstream_hmaudio_bin.cpp` holds the builders of
  the audio branches, which were split out of
  `deepstream_dsfieldmask.cpp`. Its builder keeps the frame of the
  sample's bin builder, so it is built on the file that source is built
  on, the sample's `deepstream_dsexample.c`, opens with the same notice,
  and is listed in the same table.
- `src/apps/apps-common/deepstream_dsfieldmask_bin.cpp` holds the builder of
  the mask bin, which was split out of `deepstream_dsfieldmask.cpp`. It is
  the sample's bin builder with other names, so it is built on the file
  that source is built on, the sample's `deepstream_dsexample.c`, opens
  with the same notice, and is listed in the same table.
- `src/apps/apps-common/DeepStreamApplicationSinks.cpp` holds what the
  NVIDIA application asks of an instance's sinks: five reads of the sink
  bin's record and the search for the pad of the latency probe, which was
  taken out of `deepstream_app.cpp`; and the render sink a launch with a
  window takes, which was in `PipelineApp.cpp` and is HockeyMONStream's own
  text. So it is built on the file that
  source is built on, the sample's `deepstream_app.c`, opens with the same
  notice, and is listed in the same table.
- `src/apps/hstream-cli/DeepStreamApplicationPreview.cpp` holds statements
  that were in `PipelineApp.cpp` too, and among them the sample's own
  windows: the X11 window the application makes for a render sink and the
  thread that takes its events. `src/apps/apps-common/deepstream_hmstitcher_preview.cpp`
  holds statements that were in `deepstream_dsfieldmask.cpp`, a bin
  builder's lines in the sample's manner. Each is built on the sample file
  the file it left is built on, opens with that file's notice and is listed
  in the same table.
- `src/apps/apps-common/WebRtcSignaling.cpp` carried the tag and no longer
  does. It was split out of the sink bin, which descends from a sample of
  NVIDIA's. Read beside that sample in four releases, it shares with it only
  lines that any C file can have. Two passages follow a sample's shape and
  hold none of its lines: the end of `Start`, which unlocks, announces the
  server in the frame of the sample's banner and returns as the sample's
  `start_rtsp_streaming` does, and a parse that makes JSON-GLib's calls in
  the order and with the variable names of the sample's
  `nvds_c2d_parse_cloud_message`, which is also that library's documented
  idiom. As far as these comparisons can tell the file holds no text of
  NVIDIA's, so it is taken to be HockeyMONStream's own: it carries no notice
  and the default license applies.
- `src/apps/apps-common/deepstream_type_names.cpp` holds the names of the
  sink and source types, which left the sink bin and the source bin, the two
  sources of the application that still carry the tag. The functions were
  written in this repository after those files' first versions: read beside
  four releases, no file of the SDK's has them, the names they print or a
  line of them but their includes and the ends of two `switch` statements.
  As far as these comparisons can tell the file holds no text of NVIDIA's,
  so it is taken to be HockeyMONStream's own: it carries no notice and the
  default license applies.
- The two structural configuration files the application parses,
  `configs/ds_hockey_app_config.yaml` and
  `configs/ds_hockey_configure_stitching.yaml`, are built on a sample
  configuration NVIDIA publishes under Apache-2.0. Each opens with that
  file's notice, says that HockeyMONStream changed it, and then says where
  its text began, which is not that file. Both carried the tag. They are
  listed under [Files built on NVIDIA's](#files-built-on-nvidias) too, with
  that account.
- Third-party tools and model assets carry their own terms. In the source
  tree, model notices are under `third_party/native_model_licenses/` and
  `configs/player-models/licenses/`. Current Debian and Jetson packages
  depend on the distribution's Hugin tools. Consult the notices accompanying
  older releases that bundled Hugin.
- The shift number reader's model is the PARSeq scene text recogniser's
  published weights, converted to ONNX and fetched on first use. Code and
  weights are under the Apache License 2.0. Its notice is in
  `third_party/native_model_licenses/NOTICE.txt`, and
  `docs/shift-number-reader.json` records where the file comes from and the
  terms of the data it was trained on, as far as they could be read.
- In a Debian or Jetson package this file is
  `/usr/share/doc/hstream/copyright`. `LICENSE.md` is beside it, and so are
  three texts it names, at the same paths under that directory:
  `third_party/deepstream/LICENSE` and the two MIT notices.

## DeepStream application files

The NVIDIA application began from `deepstream-app` and the common
application sources of DeepStream 7.1, which carried NVIDIA's proprietary
notice in that release, as `gst-dsexample` did. Other samples of 7.1 were
MIT, the video template and the dewarper plugin among them; what this
repository took from those is listed under
[DeepStream MIT sample material](#deepstream-mit-sample-material). NVIDIA has
published the samples under Apache-2.0 since DeepStream 9.1.

A file listed here is the file of `github.com/NVIDIA/DeepStream` at commit
`bbcd9ad3eca558a394318f8a6274e180a1f7bd60` byte for byte, under the name this
repository gives it. The pin was made under tag `v9.2.0`, which named that
commit in the checkout it was made from. Upstream's tag of that name now
names a later commit, `2a77198174`, where these fourteen files are the same
bytes. The pin is the commit. A file listed here carries upstream's
Apache-2.0 notice, because it is upstream's file, and
`third_party/deepstream/LICENSE` is its licence.
`third_party/deepstream/MANIFEST` records each with a `replaces` line and its
SHA-256, and `scripts/sync_deepstream_sources.py --check` holds the file to
that hash. The upstream paths are from the root of NVIDIA's repository.

| HockeyMONStream file | File at the pinned commit |
| --- | --- |
| `src/apps/apps-common/deepstream_app_version.h` | `src/apps/common/includes/deepstream_app_version.h` |
| `src/apps/apps-common/deepstream_c2d_msg.h` | `src/apps/common/includes/deepstream_c2d_msg.h` |
| `src/apps/apps-common/deepstream_c2d_msg_util.h` | `src/apps/common/includes/deepstream_c2d_msg_util.h` |
| `src/apps/apps-common/deepstream_dewarper.h` | `src/apps/common/includes/deepstream_dewarper.h` |
| `src/apps/apps-common/deepstream_dewarper_bin.cpp` | `src/apps/common/src/deepstream_dewarper_bin.c` |
| `src/apps/apps-common/deepstream_dsanalytics.cpp` | `src/apps/common/src/deepstream_dsanalytics.c` |
| `src/apps/apps-common/deepstream_dsanalytics.h` | `src/apps/common/includes/deepstream_dsanalytics.h` |
| `src/apps/apps-common/deepstream_image_save.h` | `src/apps/common/includes/deepstream_image_save.h` |
| `src/apps/apps-common/deepstream_osd.h` | `src/apps/common/includes/deepstream_osd.h` |
| `src/apps/apps-common/deepstream_preprocess.cpp` | `src/apps/common/src/deepstream_preprocess.c` |
| `src/apps/apps-common/deepstream_preprocess.h` | `src/apps/common/includes/deepstream_preprocess.h` |
| `src/apps/apps-common/deepstream_segvisual.h` | `src/apps/common/includes/deepstream_segvisual.h` |
| `src/apps/apps-common/deepstream_segvisual_bin.cpp` | `src/apps/common/src/deepstream_segvisual_bin.c` |
| `src/apps/apps-common/deepstream_tiled_display.h` | `src/apps/common/includes/deepstream_tiled_display.h` |

The sources among them are C upstream and are compiled here as C++.
`deepstream_app_version.h` gives the version `hstream-cli --version` prints
as "deepstream-app version": 9.2.0.

### Files built on NVIDIA's

A file listed here is HockeyMONStream's file. It is built on the file of
`github.com/NVIDIA/DeepStream` named beside it, as the pinned commit has
that file. It opens with that file's Apache-2.0 notice, unchanged, and then
with a comment that says HockeyMONStream changed the file and names the file
it is built on. NVIDIA's text in it is under Apache-2.0, and
`third_party/deepstream/LICENSE` is that licence. HockeyMONStream's changes
are under this repository's default licence, so the file as a whole is
`Apache-2.0 AND GPL-3.0-or-later`. `third_party/deepstream/MANIFEST` records
each with a `rebuilt` line and the SHA-256 of its upstream file. The upstream
paths are from the root of NVIDIA's repository.

Three of the files listed are sources that carried no notice before, and
each is built on the sample file it came from. `deepstream_app.cpp` and
`PipelineApp.cpp` began as the sample application's `deepstream_app.c` and
`deepstream_app_main.c`: their first versions in this repository's history
are DeepStream 7.1.0's files but for one line and for four.
`deepstream_dsfieldmask.cpp` has no file of its name upstream. It began as
the sample's bin builder `deepstream_dsexample.c` with its names changed,
and it is built on that file, although `deepstream_dewarper_bin.c` is the
file of the pinned commit that shares the most code with it by the measure
of `scripts/application_residue.py`: one of its functions follows that
file's builder. The two open with the same notice at the pinned commit,
byte for byte, and a line of the manifest names one file. Which of the two
it names is the plan's own choice: it is not one of the ten choices and rests
on no word of the owner's, and it is his to overrule. The three upstream
files are C, the three built on them are compiled as C++, and the upstream
files are the same bytes at `2a77198174`, the commit upstream's tag `v9.2.0`
names now.

Seven more sources are built on those three files, beside the two the
list above ends with.
`deepstream_dsexample.cpp`, one of the thirteen sources that are built on
the file of their name, is built on `deepstream_dsexample.c`. The other six
were each split out of the source that is built on the same file.
`DeepStreamBackendIdentity.cpp` holds statements that were in
`PipelineApp.cpp`, three passages of them the sample's, and its base is
`deepstream_app_main.c`.
`DeepStreamSampleFeatures.cpp` was split out of `deepstream_app.cpp` and
holds the sample application's optional features that source had: the
handling of the SDK's stream messages, the message converter and the
broker's sink, the cloud-to-device messages, and what the application sets
on `nvmultiurisrcbin` and tears down of smart record. Its base is
`deepstream_app.c`.
`DeepStreamSourceErrors.cpp` was split out of `deepstream_app.cpp` too. It
holds that source's lines about an error one of the sources posted (which
source it was, the restart of a network camera) and the teardown's loop
over the sources. Its base is `deepstream_app.c` as well.
`deepstream_hmaudio_bin.cpp` was split out of `deepstream_dsfieldmask.cpp`
and holds the builder of an instance's audio bin, the helpers that make a
branch for each kind of sink, and what the application asks of that bin.
Its base is `deepstream_dsexample.c`.
`deepstream_dsfieldmask_bin.cpp` was split out of
`deepstream_dsfieldmask.cpp` too and holds the builder of the mask's bin.
Its base is `deepstream_dsexample.c` as well.
`DeepStreamApplicationSinks.cpp` holds the seven functions the application
asks an instance's sinks through; one of them is the search for the latency
probe's pad that `deepstream_app.cpp` made, five read the sink bin's
record, and one takes the render sink that a launch with a window needs,
which `PipelineApp.cpp` did. Its base is `deepstream_app.c`. So, with the
two sources the list above ends with, four lines of the manifest name
`deepstream_app.c`, three name `deepstream_app_main.c` and five name
`deepstream_dsexample.c`, with one hash for a file.

A script holds less of such a file than the file says, and that is so of
every file listed here, header and source alike.
`scripts/sync_deepstream_sources.py --check`, which a test runs in every
build configuration, holds that the file's first comment is a notice as the
upstream file carries one: its SPDX line for Apache-2.0, a copyright line
and the licence's paragraph. It holds that the comment after it says, in
four lines the script has word for word, that HockeyMONStream changed the
file and under which licence the changes are, with the upstream path on a
line of its own. And it holds that the proprietary tag is nowhere in the
file. `--compare`, which needs a checkout of NVIDIA's repository and which
no test runs on these files, holds that the first comment is the upstream
file's first comment byte for byte and that the recorded hash is that
file's. Nothing holds that the file named is the right one: a file whose
comment and whose line of the manifest both name another file of the pinned
commit, with that file's hash, passes both. Sixteen of the seventeen headers
are built on the file of the pinned commit that shares the most code with
them, by the measure of `scripts/application_residue.py`, which measures
each against the file its line names and names the closest file where that
is another.
`deepstream_dsfieldmask.h` shares almost none with any file by that measure.
It is built on the sample header it was written from, which was found by
reading the two side by side. Each of the nineteen parsers and of the
thirteen other sources is built on the file of the pinned commit that has
its name. By the same measure that is the file that shares the most code
with it, and it is the file the source came from: the source's first version
in this repository's history is DeepStream 7.1.0's file of that name, byte
for byte for fifteen of the nineteen and for eight of the thirteen, and with
the owner's first changes for the other four and five, which was found by
comparing the files.

| HockeyMONStream file | Built on, at the pinned commit |
| --- | --- |
| `configs/ds_hockey_app_config.yaml` | `src/apps/sample_apps/deepstream-test5/configs/test5_dec_infer-resnet_tracker_sgie_tiled_display.yml` |
| `configs/ds_hockey_configure_stitching.yaml` | `src/apps/sample_apps/deepstream-test5/configs/test5_dec_infer-resnet_tracker_sgie_tiled_display.yml` |
| `src/apps/apps-common/DeepStreamApplicationSinks.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app.c` |
| `src/apps/apps-common/DeepStreamSourceErrors.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app.c` |
| `src/apps/apps-common/deepstream-yaml/deepstream_config_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_config_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_dewarper_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_dewarper_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_dsanalytics_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_dsanalytics_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_dsexample_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_dsexample_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_gie_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_gie_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_image_save_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_image_save_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_msgconsumer_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_msgconsumer_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_msgconv_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_msgconv_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_osd_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_osd_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_preprocess_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_preprocess_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_segvisual_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_segvisual_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_sink_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_sink_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_source_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_source_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_streammux_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_streammux_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_tiled_display_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_tiled_display_yaml.cpp` |
| `src/apps/apps-common/deepstream-yaml/deepstream_tracker_yaml.cpp` | `src/apps/common/src/deepstream-yaml/deepstream_tracker_yaml.cpp` |
| `src/apps/apps-common/deepstream_audio_classifier.h` | `src/apps/common/includes/deepstream_audio_classifier.h` |
| `src/apps/apps-common/deepstream_audio_classifier_bin.cpp` | `src/apps/common/src/deepstream_audio_classifier_bin.c` |
| `src/apps/apps-common/deepstream_c2d_msg.cpp` | `src/apps/common/src/deepstream_c2d_msg.c` |
| `src/apps/apps-common/deepstream_c2d_msg_util.cpp` | `src/apps/common/src/deepstream_c2d_msg_util.c` |
| `src/apps/apps-common/deepstream_common.cpp` | `src/apps/common/src/deepstream_common.c` |
| `src/apps/apps-common/deepstream_common.h` | `src/apps/common/includes/deepstream_common.h` |
| `src/apps/apps-common/deepstream_config.h` | `src/apps/common/includes/deepstream_config.h` |
| `src/apps/apps-common/deepstream_config_file_parser.cpp` | `src/apps/common/src/deepstream_config_file_parser.c` |
| `src/apps/apps-common/deepstream_config_file_parser.h` | `src/apps/common/includes/deepstream_config_file_parser.h` |
| `src/apps/apps-common/deepstream_config_yaml.h` | `src/apps/common/includes/deepstream_config_yaml.h` |
| `src/apps/apps-common/deepstream_dsexample.cpp` | `src/apps/common/src/deepstream_dsexample.c` |
| `src/apps/apps-common/deepstream_dsexample.h` | `src/apps/common/includes/deepstream_dsexample.h` |
| `src/apps/apps-common/deepstream_dsfieldmask.cpp` | `src/apps/common/src/deepstream_dsexample.c` |
| `src/apps/apps-common/deepstream_dsfieldmask.h` | `src/apps/common/includes/deepstream_dsexample.h` |
| `src/apps/apps-common/deepstream_dsfieldmask_bin.cpp` | `src/apps/common/src/deepstream_dsexample.c` |
| `src/apps/apps-common/deepstream_gie.h` | `src/apps/common/includes/deepstream_gie.h` |
| `src/apps/apps-common/deepstream_hmaudio_bin.cpp` | `src/apps/common/src/deepstream_dsexample.c` |
| `src/apps/apps-common/deepstream_hmstitcher_preview.cpp` | `src/apps/common/src/deepstream_dsexample.c` |
| `src/apps/apps-common/deepstream_osd_bin.cpp` | `src/apps/common/src/deepstream_osd_bin.c` |
| `src/apps/apps-common/deepstream_perf.cpp` | `src/apps/common/src/deepstream_perf.c` |
| `src/apps/apps-common/deepstream_perf.h` | `src/apps/common/includes/deepstream_perf.h` |
| `src/apps/apps-common/deepstream_primary_gie.h` | `src/apps/common/includes/deepstream_primary_gie.h` |
| `src/apps/apps-common/deepstream_primary_gie_bin.cpp` | `src/apps/common/src/deepstream_primary_gie_bin.c` |
| `src/apps/apps-common/deepstream_secondary_gie.h` | `src/apps/common/includes/deepstream_secondary_gie.h` |
| `src/apps/apps-common/deepstream_secondary_gie_bin.cpp` | `src/apps/common/src/deepstream_secondary_gie_bin.c` |
| `src/apps/apps-common/deepstream_secondary_preprocess.cpp` | `src/apps/common/src/deepstream_secondary_preprocess.c` |
| `src/apps/apps-common/deepstream_secondary_preprocess.h` | `src/apps/common/includes/deepstream_secondary_preprocess.h` |
| `src/apps/apps-common/deepstream_sinks.h` | `src/apps/common/includes/deepstream_sinks.h` |
| `src/apps/apps-common/deepstream_sources.h` | `src/apps/common/includes/deepstream_sources.h` |
| `src/apps/apps-common/deepstream_streammux.cpp` | `src/apps/common/src/deepstream_streammux.c` |
| `src/apps/apps-common/deepstream_streammux.h` | `src/apps/common/includes/deepstream_streammux.h` |
| `src/apps/apps-common/deepstream_tiled_display_bin.cpp` | `src/apps/common/src/deepstream_tiled_display_bin.c` |
| `src/apps/apps-common/deepstream_tracker.h` | `src/apps/common/includes/deepstream_tracker.h` |
| `src/apps/apps-common/deepstream_tracker_bin.cpp` | `src/apps/common/src/deepstream_tracker_bin.c` |
| `src/apps/hstream-cli/DeepStreamApplicationPreview.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app_main.c` |
| `src/apps/hstream-cli/DeepStreamBackendIdentity.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app_main.c` |
| `src/apps/hstream-cli/DeepStreamSampleFeatures.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app.c` |
| `src/apps/hstream-cli/PipelineApp.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app_main.c` |
| `src/apps/hstream-cli/deepstream_app.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app.c` |
| `src/apps/hstream-cli/deepstream_app.h` | `src/apps/sample_apps/deepstream-app/deepstream_app.h` |
| `src/apps/hstream-cli/deepstream_app_config_parser.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app_config_parser.c` |
| `src/apps/hstream-cli/deepstream_app_config_parser_yaml.cpp` | `src/apps/sample_apps/deepstream-app/deepstream_app_config_parser_yaml.cpp` |

Two of the seventeen headers are built on one upstream file,
`deepstream_dsexample.h`: the header of that name, and
`deepstream_dsfieldmask.h`, whose first version was that sample header with
its names changed and this project's own bins added. One part of
`deepstream_dsfieldmask.h` follows `deepstream_dewarper.h` in the same way.
That file opens with the same notice at the pinned commit, byte for byte, and
a line of the manifest names one file.

Fifteen of the headers' sixteen upstream files are the same bytes at
`2a77198174`, the commit upstream's tag `v9.2.0` names now.
`deepstream_streammux.h` has one more struct member there. The manifest
records the pinned commit's file.

Sixteen of the nineteen parsers' upstream files are the same bytes at both
commits too. `deepstream_config_file_parser.c` has 6 lines more at
`2a77198174`, and `deepstream_app_config_parser.c` and
`deepstream_app_config_parser_yaml.cpp` 13 each. The manifest records the
pinned commit's files. The two key-file parsers are C upstream and are
compiled here as C++.

The thirteen other sources are built on files that are C upstream and are
compiled here as C++. Eleven of those upstream files are the same bytes at
`2a77198174`. `deepstream_streammux.c` sets one more property of the mux
there, and `deepstream_secondary_gie_bin.c` has a case for one more kind of
detector. The manifest records the pinned commit's files.

The two configuration files are recorded with one base, which is the same
bytes at both commits. Neither began as that file, and each says so in a
third comment. `configs/ds_hockey_app_config.yaml` began as a copy of the
sample configuration DeepStream 7.1.0 installs as
`samples/configs/deepstream-app/source4_1080p_dec_infer-resnet_tracker_sgie_tiled_display_int8.yml`,
which carried NVIDIA's proprietary notice in that release: the notice both
files carried until they were rebuilt.
`configs/ds_hockey_configure_stitching.yaml` began as a copy of the first
file. The repository NVIDIA publishes holds no sample directory, at the
pinned commit or at any other, so the manifest cannot record that sample.
DeepStream 9.2.0 installs its successor as
`samples/configs/deepstream-app/source4_1080p_dec_infer-resnet_tracker_sgie_tiled_display.yml`,
whose `SPDX-License-Identifier` line says Apache-2.0. Below their notices
the two samples differ in three engine file names and one comment line.

Recording the test5 file as the two files' base is a choice of
[the plan](docs/gpu-backend-one-application-plan.md#unit-7-the-structural-files).
It is not one of the plan's ten choices and rests on no word of the
owner's, and it is his to overrule. The reason for it: a `rebuilt` line can
record only a file of the pinned commit, and the test5 file is the closest
one that commit has, the same configuration as the test5 sample keeps it.
The notice the two files open with is therefore that file's. Its first
line reads `Copyright (c) 2018-2026`, where the installed 9.2.0 sample's
reads `2022-2026`; the other thirteen lines of the two notices are the
same.

Two lines of `configs/ds_hockey_app_config.yaml` are DeepStream 7.1.0's
text and no later release's: the `model-engine-file` lines of
`secondary-gie0` and `secondary-gie1`, two detectors that are off. They
name `int8` engine files where the 9.2.0 sample names `fp16` ones. Taking
9.2.0's text would change the configuration the application resolves, so
they stay as they are until a change that may do that, and the plan lists
them.

## DeepStream MIT sample material

The following files incorporate material from NVIDIA's MIT-licensed
DeepStream 7.1 and 8.0 samples. The sample paths are relative to the SDK's
`sources/gst-plugins/` directory. The [upstream MIT notice](third_party/DeepStream-samples-MIT.txt)
applies to the incorporated sample material.

| HockeyMONStream file | DeepStream sample |
| --- | --- |
| `src/gst-plugins/gst-videoprep/customlib_impl/customlib_impl.cpp` | `gst-nvdsvideotemplate/customlib_impl/customlib_impl.cpp` |
| `src/gst-plugins/gst-videoprep/algorithm-base/hmcustomlib_factory.hpp` | `gst-nvdsaudiotemplate/common/nvdscustomlib_factory.hpp` |
| `src/gst-plugins/gst-videoprep/algorithm-base/hmcustomlib_base.hpp` | `gst-nvdsvideotemplate/includes/nvdscustomlib_base.hpp` |
| `src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.cpp` | `gst-nvdsvideotemplate/customlib_impl/customlib_impl.cpp` |
| `src/gst-plugins/gst-videoprep/algorithm-base/hmcustomlib_interface.hpp` | `gst-nvdsvideotemplate/includes/nvdscustomlib_interface.hpp` |
| `src/gst-plugins/gst-videoprep/algorithm-base/CustomAlgorithmBase.h` | `gst-nvdsvideotemplate/customlib_impl/customlib_impl.cpp` |
| `src/gst-plugins/gst-videoprep/gstvideoprep.cpp` | `gst-nvdewarper/gstnvdewarper.cpp` |
| `src/gst-plugins/gst-videoprep/gstvideoprep.h` | `gst-nvdewarper/gstnvdewarper.h` |
| `src/gst-plugins/gst-videoprep/algorithm-base/preputils.h` | `gst-nvdewarper/nvdewarper.h` |
| `src/libs/common/ApplicationPayload.cpp` | `gst-nvdsvideotemplate/customlib_impl/customlib_impl.cpp` |
