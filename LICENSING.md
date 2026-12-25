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
  own license terms. 53 files carry the tag: 48 C++ sources and headers
  under `src/apps/apps-common`, `src/apps/hstream-cli` and
  `src/gst-plugins/gst-fieldmask`, four configuration files under
  `configs/`, and `src/apps/hstream-cli/Makefile`. The NVIDIA build compiles
  the tagged sources into the CLI and into what links the same libraries.
  Redistributing a combined binary requires permission for the
  combination under all applicable licenses. A ROCm build compiles no
  tagged file. It carries one: `configs/ds_hockey_app_config.yaml`, the
  structural configuration file the AMD application and the desktop still
  read, is among the data of its `hstream-cli` and `hstream-job` and of ten
  of its tests. `bazel/licence.bzl` lists those twelve targets and fails a
  ROCm build that names any other tagged file, or that file from another
  target.
- Fourteen files of the NVIDIA application are NVIDIA's published
  Apache-2.0 files and no longer carry the tag. They are listed under
  [DeepStream application files](#deepstream-application-files).
- Third-party tools and model assets carry their own terms. In the source
  tree, model notices are under `third_party/native_model_licenses/` and
  `configs/player-models/licenses/`. Current Debian and Jetson packages
  depend on the distribution's Hugin tools. Consult the notices accompanying
  older releases that bundled Hugin.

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

The manifest can also record a file as rebuilt on an upstream file. No file
is recorded that way yet.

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
