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
  own license terms. The NVIDIA build also compiles proprietary source into
  the CLI. Redistributing a combined binary requires permission for the
  combination under all applicable licenses.
- Third-party tools and model assets carry their own terms. In the source
  tree, model notices are under `third_party/native_model_licenses/` and
  `configs/player-models/licenses/`. Current Debian and Jetson packages
  depend on the distribution's Hugin tools. Consult the notices accompanying
  older releases that bundled Hugin.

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
