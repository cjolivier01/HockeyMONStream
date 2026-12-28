# Which listed files an AMD build may compile

`docs/gpu-backend-provenance.md` lists the first-party files that share code
with NVIDIA's DeepStream samples. `docs/gpu-backend-parity-design.md` keeps a
file the report lists out of the AMD build until it has been audited: its
closest sample, what that sample states today, and what it stated when the
code was taken. The owner accepted the MIT-licensed DeepStream 7.1 and 8.0 samples as provenance
for ten files. Their paths and bundled notice are in [LICENSING.md](../LICENSING.md#deepstream-mit-sample-material).

## What was read

The sources of four releases, each compared whole with every file under
`src/`:

| Release | Dated | Where from |
| --- | --- | --- |
| DeepStream 7.1.0 | 2024-10-04 | The `sources` directory of an installed 7.1 |
| DeepStream 8.0.0 | 2025-08-01 | The same directory of the 8.0 package, unpacked |
| DeepStream 9.1.1 | 2026-08-18 | The Jetson's installed SDK when this was read; the Jetson has had 9.2.0 since December 2, 2026 |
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

**Which release the code was taken from.** DeepStream 7.1.0. One file said it
of itself, and the repository's history, which this audit did not read at
first, shows it for the rest: see the end of this section. Since December
25, 2026 fourteen of the files this audit calls tagged are the pinned 9.2
commit's own files and carry that commit's Apache-2.0 notice, the version
header among them
([unit 2 of the plan](gpu-backend-one-application-plan.md#unit-2-replace-the-thirteen-and-the-version-header)).
Sixteen more, all headers, no longer carry the tag since
[unit 3](gpu-backend-one-application-plan.md#unit-3-rebuild-the-models-headers):
each is built on a file of that commit and opens with that file's notice.
Fifteen more, all configuration parsers, no longer carry it since
[unit 4](gpu-backend-one-application-plan.md#unit-4-rebuild-the-parsers),
in the same way.
Fourteen more, all sources, no longer carry it since
[unit 5](gpu-backend-one-application-plan.md#unit-5-rebuild-the-helpers-and-small-bins):
thirteen are built on their files of that commit, and `WebRtcSignaling.cpp`
carries no notice, because it was found to share with NVIDIA's sample only
lines any C file can have.
The counts below are of the 62 that were tagged before. What the files
showed by themselves:

- `src/apps/apps-common/deepstream_app_version.h` stated 7.1.0. It was byte
  for byte 7.1's file. Each later release has that header with its own
  version, and the file here is now 9.2's.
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
are shared, as the baseline the tagged files came from. By itself it does
not establish it: the measure compares runs of tokens and the years of a
notice, not a file's history.

The history establishes it. On master the application enters as one commit,
`8c1fdf27d` of February 9, 2026, with the files already changed. That commit
is the squash of
[https://github.com/cjolivier01/HockeyMONStream/pull/2](https://github.com/cjolivier01/HockeyMONStream/pull/2),
and the 1,609 commits behind it are kept as `refs/pull/2/head`, which a
clone does not fetch, and since December 24, 2026 under the tag
`history/pre-squash-pull-2`:

- `e209234f2`, December 14, 2024, adds `gst-dsexample`. Its
  `gstdsexample.cpp` is 7.1.0's file byte for byte and not 8.0's. A week
  later `2959733a8` makes `gstdsfieldmask.cpp` as a copy of that file as it
  then stood, already changed.
- `eb711b13f`, December 20, 2024, adds the deepstream-app sample.
  `deepstream_app.h` and `deepstream_app_config_parser.c` are 7.1.0's files
  byte for byte and not 8.0's.
- `c84a55097`, February 28, 2025, adds 64 files of the common application
  sources. 42 are 7.1.0's byte for byte, 33 of them 8.0's as well, and none
  is 9.1.1's or 9.2's.

Of the 70 application files
[the plan](gpu-backend-one-application-plan.md#the-files) measures, 45 were
7.1.0's files when first committed. Nothing older than 7.1 was read.

The videoprep files state no release. The samples they are closest to, the
video template and the dewarper, are MIT in 7.1 and in 8.0, and
`src/gst-plugins/gst-videoprep/customlib_impl/customlib_impl.cpp` still
carries a notice: MIT, "Copyright (c) 2020-2022", word for word what 7.1's
copy of that sample carries.

## What the ROCm build compiled at the time of the audit

Of the 94 files the report listed, a ROCm build of `//...` named two at the
time of the audit. To list the files given to the licence checks in a checkout:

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
| `gst-videoprep/customlib_impl/customlib_impl.cpp` | The video template's `customlib_impl.cpp` | 93% | MIT | Apache-2.0 | Admitted under MIT. Retains its original notice |
| `gst-videoprep/algorithm-base/hmcustomlib_factory.hpp` | `nvdscustomlib_factory.hpp` | 80% | MIT in the audio template, at the same share as the proprietary copy in the A2V template | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/algorithm-base/hmcustomlib_base.hpp` | The video template's `nvdscustomlib_base.hpp` | 58% | MIT | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/algorithm-base/CustomAlgorithmBase.cpp` | The video template's `customlib_impl.cpp` | 45% | MIT | Apache-2.0 | Admitted under MIT |
| `libs/common/ApplicationPayload.cpp` | The video template's `customlib_impl.cpp` | 36% | MIT | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/algorithm-base/hmcustomlib_interface.hpp` | The video template's `nvdscustomlib_interface.hpp` | 35% | MIT | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/algorithm-base/CustomAlgorithmBase.h` | The video template's `customlib_impl.cpp` | 27% | MIT | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/gstvideoprep.cpp` | `gst-nvdewarper/gstnvdewarper.cpp` | 17% | MIT | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/gstvideoprep.h` | `gst-nvdewarper/gstnvdewarper.h` | 15% | MIT | Apache-2.0 | Admitted under MIT |
| `gst-videoprep/algorithm-base/preputils.h` | `gst-nvdewarper/nvdewarper.h` in 7.1 and 8.0; in 9.1 and 9.2 `gst-nvofvisual/gstnvofvisual.cpp` is closer, at 13% | 12% in 7.1 | MIT | Apache-2.0 | Admitted under MIT |
| `gst-playtracker/gstplaytracker.cpp` | `gst-dsexample/gstdsexample_optimized.cpp` | 18% | Proprietary | Apache-2.0 | Held out |
| `gst-playtracker/gstplaytracker.h` | `gst-dsexample/gstdsexample_optimized.h` | 28% | Proprietary | Apache-2.0 | Held out |
| `gst-fieldmask/gstdsfieldmask.h` | `gst-dsexample/gstdsexample.h`; from 8.0 on `gst-dsexample-cuda/gstdsexample_cuda.h`, the same share | 28% | Proprietary | Apache-2.0 | Held out |
| `libs/common/pipeline_utils.cpp` | `libs/gstnvdscustomhelper/gst-nvdscustommessage.c`; in 9.2 also `libs/gstnvdshelper/gst-nvmessage.c` | 2% | Proprietary | Apache-2.0 | One macro and three functions replaced |
| `libs/draw_display/cudaDrawText.cu` | A different kernel file in each release | 3% in 7.1, 16% in 9.2 | | | Kept. Not a descendant |

**Admitted under MIT** covers the ten rows above. The owner accepted the video
and audio template and dewarper samples from DeepStream 7.1 and 8.0 as the
provenance of their shared material. The history behind master's squash
commit shows the release, which the audit called unknown. Commit `3fa94c079`
of January 15, 2025 adds the video template's `customlib_impl.cpp` and its
three `nvdscustomlib_*.hpp` headers as DeepStream 7.1.0's files byte for
byte. Commit `e5928066e` of January 3, 2025 adds `gstvideoprep.cpp` and its
header, already changed from the dewarper's element. The factory header has
an equally close proprietary A2V match by the measure, and the accepted
source is the MIT audio template; its first version here is the video
template's own copy, which is MIT in 7.1 and differs in bytes from the other
two. The project distributes
the upstream copyright and permission notice alongside these files. Source
headers retain their existing notices. These files may now be made portable;
their dependencies still undergo the normal ROCm licence checks.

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

**Replaced.** The audited version of `pipeline_utils.cpp` shared 21 of
589 lines with the proprietary 7.1 and 8.0 custom message helpers and 18
with the 9.2 helper. Its message macro and three SDK-pattern functions
have been removed. `common/ForcePipelineEos.cpp` implements the existing
HStream bus message contract using GStreamer directly. Both backends
can link that library independently of the remaining NVIDIA utilities.
A ROCm build compiles `pipeline_utils.cpp` itself since unit 10 of
[the plan](gpu-backend-one-application-plan.md#unit-10-three-fenced-libraries),
in `common:utils`. The report regenerated on December 25, 2026 does not
list the file.

**Not a descendant.** `cudaDrawText.cu` shares two lines with a kernel file
in 7.1 and seven with another in 9.2, which the earlier releases do not have.
It is listed only against 9.2.

## What stays on NVIDIA's side whatever this says

The heading was written under the design's route 2, which gave AMD an
application of its own. The rest of the untagged files the report lists were
not on the path to an AMD build then, and no AMD build compiles them today,
but for the application's eight: since
[unit 9 of the plan](gpu-backend-one-application-plan.md#unit-9-split-deepstream_apps_common)
a ROCm build has the three `deepstream-yaml` parsers and
`deepstream_sources.h` in the parsers and the model of the application's
library, and since
[unit 22](gpu-backend-one-application-plan.md#unit-22-the-application-links-for-amd)
the manual `hstream-cli-one` compiles three of the other four and links
the fourth, `deepstream_dsfieldmask.cpp`, from an AMD-only library:

- the application: `deepstream_app.cpp` (53% of it in the sample, which was
  proprietary in 7.1 and 8.0), `deepstream_app_config_parser_yaml.cpp`, the
  three `deepstream-yaml` parsers, `deepstream_sources.h`,
  `deepstream_dsfieldmask.cpp`, `PipelineApp.cpp`;
- what serves NVIDIA's closed elements: `nvdsinfer_custom_impl_Yolo` and
  `nvdstracker_bytetrack`;
- the sample-like programs `simple-pipeline` and `dual-record`.

Route 1 brings the application's files in, and on December 24, 2026 the
owner chose it. The eight are `deepstream_app.cpp`,
`deepstream_app_config_parser_yaml.cpp`, the three `deepstream-yaml`
parsers, `deepstream_sources.h`, `deepstream_dsfieldmask.cpp` and
`PipelineApp.cpp`.
[The plan](gpu-backend-one-application-plan.md#untagged-files-that-need-the-same-treatment)
gives each its closest 9.2 file and its residue, and rebuilds each on that
file before an AMD build compiles it. What serves NVIDIA's closed elements,
and the sample-like programs, stay on NVIDIA's side.

[Unit 6](gpu-backend-one-application-plan.md#unit-6-the-three-application-sources)
rebuilt three of the eight on December 25, 2026: `deepstream_app.cpp`,
`PipelineApp.cpp` and `deepstream_dsfieldmask.cpp`. None carried a notice.
Each opens now with the Apache-2.0 notice of the file of the pinned 9.2
commit it is built on and then says that it was changed here and from which
file, and [LICENSING.md](../LICENSING.md#files-built-on-nvidias) lists them.
Their text is what it was, and the report's shares for them do not move.
The first two are built on the file this audit's measure finds closest,
which is the file each began as: the sample application's `deepstream_app.c`
and `deepstream_app_main.c`, 7.1.0's but for one line and for four when
first committed here. The third is not. The measure finds
`deepstream_dewarper_bin.c` closest, with 4% of the file's runs. Read
beside the samples, the file's first version holds the bin builder of
`deepstream_dsexample.c` with other names three times, and the dewarper's
builder once: four of its fifteen functions, 351 of its 936 lines. A
changed name ends every run of ten tokens, so the measure sees little of
either. It is built on `deepstream_dsexample.c`,
the file it began as. That is the plan's own choice: it is not one of the
ten and rests on no word of the owner's, and it is his to overrule. What
the history cannot show being written in the three is listed, line by line,
in that unit's description, with the lines the measure cannot see because
it empties strings and reads no comment.

## Decision and remaining scope

The owner chose a single bundled MIT notice for the ten named files.
[LICENSING.md](../LICENSING.md#deepstream-mit-sample-material) identifies
each file and its sample. The Debian package and its Windows WSL installer
include the same [notice](../third_party/DeepStream-samples-MIT.txt).

The three files marked **Held out**, the tagged files, and the other
NVIDIA-only sources above retain their separate status until a unit of
[the plan](gpu-backend-one-application-plan.md#the-order) changes one.
Unit 2 changed the first fourteen on December 25, 2026. Each is now the file
of the pinned 9.2 commit byte for byte, with that file's Apache-2.0 notice,
and [LICENSING.md](../LICENSING.md#deepstream-application-files) lists them.
The report follows thirteen of them through the releases since, as it does
every untagged file it lists: each has all of its runs in its counterpart in
all four releases, which was proprietary in 7.1 and 8.0 and is Apache-2.0 in
9.1.1 and 9.2. The text here is 9.2's, not a descendant of the earlier one.
The fourteenth, the version header, is too short to make a row.
Unit 3 changed seventeen headers the same day. Each is built on a file of
the pinned 9.2 commit: it opens with that file's Apache-2.0 notice,
unchanged, and then says that it was changed here and from which file, and
[LICENSING.md](../LICENSING.md#files-built-on-nvidias) lists them. Sixteen
of the seventeen were tagged and one, `deepstream_sources.h`, carried no
notice. Their text is what it was: the report's shares for them do not
move, and it follows the ones that were tagged through the releases now.
The report gives Apache-2.0 as such a file's own notice, which is the notice
it opens with. The file as a whole is `Apache-2.0 AND GPL-3.0-or-later`, and
`LICENSING.md` is where that is stated.
Sixteen of the seventeen are built on the file this audit's measure finds
closest. The seventeenth, `deepstream_dsfieldmask.h`, is not. The closest
file of the pinned commit shares 2% of its runs, so the measure, and the
plan after it, took it to have no upstream file. Unit 3's review read it
beside DeepStream 7.1's `deepstream_dsexample.h`: its first version opens
with that header's notice, has its five comment lines word for word, and
declares its structures and its function under other names. A changed name
ends every run of ten tokens, so the measure could not see it. It is built
on that file. That is the plan's own choice: it is not one of the ten and
rests on no word of the owner's, and it is his to overrule. What the
history cannot show being written in those seventeen is listed, line by
line, in that unit's description.
Unit 4 changed nineteen configuration parsers the same day: the sixteen
YAML parsers of `src/apps/apps-common/deepstream-yaml`, the key-file parser
beside them and the application's two. Each is built on its file of the
pinned 9.2 commit in the same way, and
[LICENSING.md](../LICENSING.md#files-built-on-nvidias) lists them. Fifteen
were tagged and four carried no notice. Two lines of them took the pinned
commit's text, and the report's shares move for those two files alone;
nothing else below a notice changed. That unit's description lists what
the history cannot show being written in the nineteen, and beside it the
first-version lines that the report's measure cannot tell from a release's.
There are five. One differs from a release's line only inside a string and
two by one token. Two are a test and an assignment that no release has as
a line; with string contents emptied, each of their tokens stands in a run
of ten that some file of the pinned commit has.
Unit 5 changed fourteen sources the same day. Thirteen are built on their
files of the pinned 9.2 commit, `src/apps/common/src/NAME.c`, in the way the
headers are, and [LICENSING.md](../LICENSING.md#files-built-on-nvidias)
lists them. All thirteen were tagged. Each came into this repository as
7.1.0's file of that name, eight of them byte for byte and five with the
owner's first changes, so each is built on the file it came from, which is
also the file this audit's measure finds closest. The commit that brought
them, `c84a55097` of February 28, 2025, is a move out of the owner's earlier
repository, which is private. Its history shows each of the thirteen
arriving with its import of the 7.1 SDK on November 28, 2024, byte for byte
the release's file, and nine commits of his changing the five before the
move. The fourteenth,
`WebRtcSignaling.cpp`, was split out of the sink bin on master and took the
sink bin's notice with it. After what unit 3's review found in
`deepstream_dsfieldmask.h`, it was read beside the sample's sink bin in all
four releases, by whole lines with strings and comments kept and with every
name replaced by one placeholder. Besides the notice it had been given, it
shares with that file only lines any C file can have: `}`, `} else {`,
`else`, `#endif`, `#else`, `return TRUE;`, `return FALSE;`, `NULL);` and
`break;`, with one `(void)user_data;` in its first version and one
`#include <unistd.h>` now. Two passages follow a sample's shape without its
lines, the end of `Start` and a JSON-GLib parse; the plan's unit 5 says how.
The earlier repository has no file of that name in any commit, and its tree
mentions WebRTC nowhere, at the move or at its tip. The file lost the tag
and carries no notice of its own, as the plan's own choice and the owner's
to overrule. What
the history cannot show being written in those fourteen is listed, line by
line, in that unit's description, with the lines the measure cannot see
because it empties strings and reads no comment.
Relying on the 9.1+ relicensing for material that was proprietary in 7.1 and
8.0 requires a separate decision. The design's question 1 asks it for the
application layer. On December 24, 2026 the owner was shown that question
and answered "one application", and then "i want one application"
([the record](gpu-backend-parity-design.md#open-questions-for-the-owner)).
What that answer covers of text that is in no release at all is not read
into it. It was the first of ten things the plan left to him. Shown the ten
the same day, with a recommendation beside some of them, he answered "do
what you think should be done", and then "do what you think should be done
wrt 1-10". So the choices are the plan's own, made on that word, and each
is his to overrule. The plan's units proceed on the reading that the text
is his, and each lists its own such lines in its description, where he can
read them
([the ten choices](gpu-backend-one-application-plan.md#the-ten-choices-and-how-they-were-made)).
Since December 25, 2026 a unit's pull request is merged once its review
rounds are complete, and the reading stays his to overrule at any unit
([his direction of that day](gpu-backend-one-application-plan.md#december-25-all-the-units-their-merging-and-performance)).
No unit of the plan needs the three held-out files.
