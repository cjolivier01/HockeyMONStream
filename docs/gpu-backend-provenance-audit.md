# Which listed files an AMD build may compile

`docs/gpu-backend-provenance.md` lists the first-party files that share code
with NVIDIA's DeepStream samples. `docs/gpu-backend-parity-design.md` keeps a
file the report lists out of the AMD build until it has been audited: its
closest sample, what that sample states today, and what it stated when the
code was taken. This is that audit. It records what was read and what follows
from it under the design's conservative rule. For ten files the rule asks for
something that could not be read, and their outcome is provisional. It
decides nothing that is the owner's to decide; those questions are at the
end.

Nothing here changes a file or a notice.

## What was read

The sources of four releases, each compared whole with every file under
`src/`:

| Release | Dated | Where from |
| --- | --- | --- |
| DeepStream 7.1.0 | 2024-10-04 | The `sources` directory of an installed 7.1 |
| DeepStream 8.0.0 | 2025-08-01 | The same directory of the 8.0 package, unpacked |
| DeepStream 9.1.1 | 2026-08-18 | The Jetson's installed SDK |
| DeepStream 9.2.0 | 2026-10-28 | The installed SDK the report is generated against |

The second half of `docs/gpu-backend-provenance.md`, "Through earlier
releases", is generated from them: for each untagged file the report lists,
the closest file in each release and what that file stated then. To see which
lines of one file the measure counts:

```bash
scripts/sdk_provenance_report.py --sdk-sources <9.2 sources> \
  --earlier <7.1 sources> --lines src/libs/common/ApplicationPayload.cpp
```

What the releases state about themselves:

- In 7.1, 507 of 579 source files carry `LicenseRef-NvidiaProprietary`, and
  in 8.0, 553 of 631: `deepstream-app`, the common application sources,
  `gst-dsexample`, the new mux, most headers under `includes`. About sixty
  are MIT, among them the video and audio templates and their customisation
  libraries, `gst-nvdewarper`, `gst-nvdspostprocess` and `gst-nvdsanalytics`.
- In 9.1.1 and 9.2 none carries the tag. All but a few state Apache-2.0: 671
  of 693 in 9.1.1 and 1,013 of 1,041 in 9.2, the rest being files that state
  nothing and six JPEG headers. The change came with 9.1.
- The samples moved between releases, `apps/apps-common` to `apps/common`
  among them, so a file is looked for by what it shares and not by its path.
  The audio template is among the sources of 7.1 and 8.0 and not of the
  later two.

**Which release the code was taken from.** The repository's history does not
say, and only one file says it of itself. What was observed:

- `src/apps/apps-common/deepstream_app_version.h` states 7.1.0. It is byte
  for byte 7.1's file. Each later release has that header with its own
  version.
- Of the 62 tagged files, 58 have a file in 7.1 close enough to make a row,
  and each of the 58 has the same copyright years as that file. The last
  year is 2024 in 31 of the 62 and between 2019 and 2023 in the rest. The
  years do not date a release: 7.1 is of 2024 and has files whose years end
  earlier, and the video template's `customlib_impl.cpp` differs between 7.1
  and 8.0 and says "2020-2022" in both.
- By the report's measure every tagged file shares at least as much with 7.1
  as with any later release. 38 share the same with all four, 9 the same
  with 7.1 and 8.0 and less with the later two, and 15 the most with 7.1
  alone.

That points to 7.1, or to a release whose samples were the same where they
are shared, as the baseline the tagged files came from. It does not
establish it. The measure compares runs of tokens and the years of a notice,
not a file's history, and nothing older than 7.1 was read. How and when each
file was imported is not known.

The videoprep files state no release. The samples they are closest to, the
video template and the dewarper, are MIT in 7.1 and in 8.0, and
`src/gst-plugins/gst-videoprep/customlib_impl/customlib_impl.cpp` still
carries a notice: MIT, "Copyright (c) 2020-2022", word for word what 7.1's
copy of that sample carries.

## What a ROCm build compiles today

Of the 94 files the report lists, a ROCm build of `//...` names two. The list
of what it names is every file the licence checks are given:

```bash
bazelisk aquery --config=rocm 'mnemonic("LicenceCheck", deps(//...))' --output=jsonproto
```

| File | Closest file, and its share of ours | What is shared |
| --- | --- | --- |
| `src/libs/gopro/GoProBle.cpp` | `libs/nvds_rest_server/nvds_rest_server.cpp` in 7.1, 8.0 and 9.1, 5% to 6%; `gst-nvdsvideotemplate/ds-sparse4d/utils/tensor.h` in 9.2, 7% | `std::cerr << "..." << std::endl; return false;` and its like, 68 lines of 212 |
| `src/apps/dual-record/gopro_remote_bridge.cpp` | The same two files: 4% in the earlier three, too little to be listed there, and 6% in 9.2 | The same idiom, in its usage text and its error returns |

The measure empties string contents, so every line that prints a message and
returns reads alike. The closest file is a REST server in three releases and
a tensor header, which 9.1 does not have, in the fourth. Neither file has an
ancestor among the samples. **Kept. No notice follows from this.**

## What the next slices would add

Milestone 3 makes the libraries under the plugins portable, and then the
plugins. These are the listed files that work would have an AMD build
compile. A share is of our file's runs, against 9.2 where a row does not say
otherwise.

| File | Closest file | Share | In 7.1 and 8.0 | Today | Outcome |
| --- | --- | ---: | --- | --- | --- |
| `gst-videoprep/customlib_impl/customlib_impl.cpp` | The video template's `customlib_impl.cpp` | 93% | MIT | Apache-2.0 | Kept provisionally. Carries the MIT notice |
| `gst-videoprep/algorithm-base/hmcustomlib_factory.hpp` | `nvdscustomlib_factory.hpp` | 80% | MIT in the audio template, at the same share as the proprietary copy in the A2V template | Apache-2.0 | Kept provisionally |
| `gst-videoprep/algorithm-base/hmcustomlib_base.hpp` | The video template's `nvdscustomlib_base.hpp` | 57% | MIT | Apache-2.0 | Kept provisionally |
| `gst-videoprep/algorithm-base/CustomAlgorithmBase.cpp` | The video template's `customlib_impl.cpp` | 46% | MIT | Apache-2.0 | Kept provisionally |
| `libs/common/ApplicationPayload.cpp` | The video template's `customlib_impl.cpp` | 36% | MIT | Apache-2.0 | Kept provisionally |
| `gst-videoprep/algorithm-base/hmcustomlib_interface.hpp` | The video template's `nvdscustomlib_interface.hpp` | 34% | MIT | Apache-2.0 | Kept provisionally |
| `gst-videoprep/algorithm-base/CustomAlgorithmBase.h` | The video template's `customlib_impl.cpp` | 27% | MIT | Apache-2.0 | Kept provisionally |
| `gst-videoprep/gstvideoprep.cpp` | `gst-nvdewarper/gstnvdewarper.cpp` | 19% | MIT | Apache-2.0 | Kept provisionally |
| `gst-videoprep/gstvideoprep.h` | `gst-nvdewarper/gstnvdewarper.h` | 18% | MIT | Apache-2.0 | Kept provisionally |
| `gst-videoprep/algorithm-base/preputils.h` | `gst-nvdewarper/nvdewarper.h`; in 9.1 and 9.2 `gst-nvofvisual/gstnvofvisual.cpp` is closer, at 17% | 15% | MIT | Apache-2.0 | Kept provisionally |
| `gst-playtracker/gstplaytracker.cpp` | `gst-dsexample/gstdsexample_optimized.cpp` | 19% | Proprietary | Apache-2.0 | Held out |
| `gst-playtracker/gstplaytracker.h` | `gst-dsexample/gstdsexample_optimized.h` | 28% | Proprietary | Apache-2.0 | Held out |
| `gst-fieldmask/gstdsfieldmask.h` | `gst-dsexample/gstdsexample.h`; from 8.0 on `gst-dsexample-cuda/gstdsexample_cuda.h`, the same share | 28% | Proprietary | Apache-2.0 | Held out |
| `libs/common/pipeline_utils.cpp` | `libs/gstnvdscustomhelper/gst-nvdscustommessage.c`; in 9.2 also `libs/gstnvdshelper/gst-nvmessage.c` | 2% | Proprietary | Apache-2.0 | One macro and three functions replaced |
| `libs/draw_display/cudaDrawText.cu` | A different kernel file in each release | 3% in 7.1, 15% in 9.2 | | | Kept. Not a descendant |

**Kept provisionally** is the outcome of the ten that descend from the video
template and the dewarper. The design's rule keeps a file where the licence
its sample carried in the release the code was taken from allows it. That
release is not established for these files. What was read is that the code
they share is in samples that were MIT in 7.1 and in 8.0, the two releases
from before the relicensing, and are Apache-2.0 now; of
`hmcustomlib_factory.hpp` a proprietary sample had the same code as well, as
its row says. Whether that may stand for the release the rule asks for is
the owner's to say, and so is the notice. Until both are answered an AMD
build compiles none of the ten.

- They share real code with those samples. `ApplicationPayload.cpp` is the
  template's user-metadata copy, release and attach functions, 23 of its 64
  lines, with the sample's comments still in them. `gstvideoprep.cpp` is an
  element shell built on the dewarper's: against 7.1, 734 of its 2,189 lines
  are touched by a shared run.
- Only `customlib_impl.cpp` still carries the notice its ancestor came with.
  The other nine carry none.

**Kept**, without that condition, is the outcome of a listed file that has no
ancestor among the samples: the two GoPro files above and `cudaDrawText.cu`
in the table. With no ancestor there is no sample whose licence the rule
would ask for.

**Held out** means the file stays NVIDIA-only.

- `gstplaytracker.cpp` and its header register the `playtracker` element,
  which descends from `gst-dsexample`: its opening comment is the sample's.
  The graph does not use it. `NVDS_ELEM_DSPLAYTRACKER_ELEMENT` is
  `vpplaytracker`, the videoprep variant, and only the element's own plugin
  test makes a `playtracker`. An AMD build loses nothing without it.
  `PlayTrackerCtx`, which `vpplaytracker` uses, is in the same directory and
  is not listed.
- `gstdsfieldmask.h` is the header of the field mask's element shell. The
  shell itself, `gstdsfieldmask.cpp`, is tagged. The design already gives AMD
  a first-party shell over the untagged library under it.

**Replaced.** `pipeline_utils.cpp` has one macro, `CHECK_MESSAGE_TYPE` at
lines 19 to 26, and three functions for the message that forces end of
stream, at lines 413 to 441, written in the pattern of the SDK helper
library's custom messages. The measure counts 21 of the file's 589 lines
against that library's `gst-nvdscustommessage.c` in 7.1 and 8.0, where it was
proprietary, and 18 against `gst-nvmessage.c` in 9.2. The macro and the three
functions are rewritten in the change that makes `//src/libs/common:utils`
portable.

**Not a descendant.** `cudaDrawText.cu` shares two lines with a kernel file
in 7.1 and seven with another in 9.2, which the earlier releases do not have.
It is listed only against 9.2.

## What stays on NVIDIA's side whatever this says

The rest of the untagged files the report lists are not on the path to an AMD
build under the design's route 2, which gives AMD an application of its own:

- the application: `deepstream_app.cpp` (54% of it in the sample, which was
  proprietary in 7.1 and 8.0), `deepstream_app_config_parser_yaml.cpp`, the
  three `deepstream-yaml` parsers, `deepstream_sources.h`,
  `deepstream_dsfieldmask.cpp`, `PipelineApp.cpp`;
- what serves NVIDIA's closed elements: `nvdsinfer_custom_impl_Yolo` and
  `nvdstracker_bytetrack`;
- the sample-like programs `simple-pipeline` and `dual-record`.

Route 1 would bring some of them in. That is the design's first open question.

## What is asked of the owner

1. **The notice for the nine provisionally kept files without one.** Each
   shares between 15% and 82% of its runs with a file that was MIT in 7.1,
   and the MIT notice says it "shall be included in all copies or
   substantial portions of the Software". Whether what a file shares is such
   a portion, and so what it should carry, is the owner's to say. If the
   notice is to go with them, there are two ways: restore it in each file,
   or keep one copy of it under `third_party/`, as the material from
   DeepStream-Yolo has, and name the files in `LICENSING.md`. The second
   changes no source line. The first shifts every line of nine files, and
   with them the line numbers compiled into NVIDIA's objects.
2. **Whether 7.1 and 8.0 may stand for the release the code was taken
   from.** The design's rule asks for the licence the sample carried in that
   release. The ten kept provisionally state no release, and what they share
   was MIT in 7.1 and in 8.0. For the tagged files, what was observed points
   to 7.1 as their baseline and does not establish it. If that is not enough,
   an older release has to be found and read first.
3. **The files held out.** If Apache-2.0 from 9.1 on may be relied on for
   code that was proprietary when it was taken, `gstplaytracker.cpp` and the
   application layer are no longer held out, and that is the design's first
   open question again. Nothing in the plan needs that answer before
   milestone 7.

Until the first two are answered, none of the ten kept provisionally is
compiled for AMD.
