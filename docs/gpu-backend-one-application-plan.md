# One application for NVIDIA and AMD: the plan

On December 24, 2026 the owner was shown the first open question of
[the parity design](gpu-backend-parity-design.md#open-questions-for-the-owner)
with its two routes and what each needs from him, and answered "one
application", and then "i want one application". That is route 1 of
[Decision 4](gpu-backend-parity-design.md#4-the-application-layer-one-application-or-two):
the NVIDIA application also builds for AMD, and the AMD launcher is retired
when it does everything that launcher does.

The same day he was shown the ten things this plan had left to him, and
answered "do what you think should be done", and then "do what you think
should be done wrt 1-10". [The ten choices](#the-ten-choices-and-how-they-were-made)
at the end are the plan's own, made on that word.

This document is the plan for that. It replaces the half page the design had
under "Route 1, if chosen". It is ahead of implementation.
[What is built](#what-is-built) has one entry for each of its units and says
which are built. None of the
four shared files builds for AMD yet. Everything merged up to December 24
was built as two applications, and [what the ROCm build does](amd-gpu.md) is
unchanged by this document.

It was written from the code at `master` `a565d5625`, not from the outline.
Every count comes from a script over that tree, the sources of DeepStream
7.1.0, 8.0.0 and 9.1.1, the tag `v9.2.0` of `github.com/NVIDIA/DeepStream`,
and this repository's own history. In the checkout the pin was made from,
and the measures taken against, that tag is the commit `bbcd9ad3e`. Upstream
has moved it since, to `2a77198174`, a commit of November 5, 2026, 15
commits later. Wherever this document says the tag, or `v9.2.0`, of the text
it measured or of a file's base, it means the commit `bbcd9ad3e`, which is
the pin
([December 25](#december-25-all-the-units-their-merging-and-performance)).
Master has moved since, to `1f95d3794` of December 26, 2026 when this
paragraph was last brought up to date. A unit after that says in its own
section what it changes in the files measured here, and this paragraph is
not changed for it: a cut, units 11 to 21, takes lines out of one or more
of the four shared files, and its section, once the cut is built, has a
table of where a line stands since.
After `a565d5625` and up to that commit two changes reach the four shared
files, and three more, which are no units and have no section, come after
it.
[Unit 6](#unit-6-the-three-application-sources) puts twenty-four lines of
comment at the head of three of them, `PipelineApp.cpp`,
`deepstream_app.cpp` and `deepstream_dsfieldmask.cpp`, and changes nothing
below.
[https://github.com/cjolivier01/HockeyMONStream/pull/719](https://github.com/cjolivier01/HockeyMONStream/pull/719)
adds two lines to `PipelineApp.cpp` after its line 812, a comment and a
constant, and gives one call a third argument. The third is
[https://github.com/cjolivier01/HockeyMONStream/pull/739](https://github.com/cjolivier01/HockeyMONStream/pull/739),
which adds seventeen lines to `configurator.cpp` after its line 7399. The
fourth is the scoreboard
timeline (`rink.scoreboard.readings.record`, a row of
[what ships on AMD meanwhile](#what-ships-on-amd-meanwhile)): it leaves
`PipelineApp.cpp` 71 lines longer, changed in seven places from its line 43
on, `configurator.cpp` 15 lines longer, in two places from its line 6284
on, and `deepstream_app.cpp` four lines longer, in three places from its
line 335 on. The fifth is the look-ahead camera
(`rink.camera.look_ahead.enabled`, another row there): it leaves
`PipelineApp.cpp` 34 lines longer again, in two places from its line 49
on. This document's counts and
line numbers for the four are of the files as they were at `a565d5625`. No
count moves with the first change, and none was made again for the other
four.
Outside unit 6's own section, a line number given for one of the three
stands twenty-four lower in the file now, and one given for
`PipelineApp.cpp` past its line 812 twenty-six lower. One given for
`configurator.cpp` past its line 7399 stands seventeen lower. Below a place
the timeline or the look-ahead camera changes, a line number stands lower
again by as many lines as the two made the file longer above it. So does
one that a cut's section gives of the file as that cut left it, and the
file is that much longer than the section says.
Of the 70 files measured sixty-seven have changed, counted
with `git diff --name-only a565d5625` over the sources that
`scripts/application_files.txt` lists. `50b2ab7c6`
of December 24, 2026 changed `A/WebRtcSignaling.cpp`: this document's
numbers for that file are of the file as it was at `a565d5625`, and
[unit 1](#unit-1-the-manifest-and-the-tools) has what the script gives for
it now.
[Unit 2](#unit-2-replace-the-thirteen-and-the-version-header) replaced
fourteen with the pinned commit's own files, and this document's numbers
for those are of the files as they were at `a565d5625` too.
[Unit 3](#unit-3-rebuild-the-models-headers) gave seventeen headers the two
opening comments of a rebuilt file and changed nothing below them: this
document's counts for those hold, and each of their lines stands twelve
lines lower than it did, twenty-four in `deepstream_sources.h`.
[Unit 4](#unit-4-rebuild-the-parsers) gave nineteen parsers the same two
comments and changed one line below them in each of two: this document's
counts for the nineteen hold but for those two lines, which the tables
count as earlier-only and which are the base's text now, and each of
their lines stands twelve lines lower than it did, twenty-four in the four
that carried no notice, and thirteen between the two places of the
declaration that moved in the consumer's parser.
[Unit 5](#unit-5-rebuild-the-helpers-and-small-bins) gave thirteen more
sources the two comments and took the notice off `A/WebRtcSignaling.cpp`;
its section says what that changed in them.
[Unit 6](#unit-6-the-three-application-sources) gave three sources that
carried no notice the same two comments and changed nothing below them: no
count of this document's for those moves with that, and each of their
lines stands twenty-four lines lower for it.
The other 3 are as they were.
The tables stay as they were
measured then, each with its commit and its rule above it; the script that
unit 1 adds counts a little differently, and unit 1 says by how much. The
scripts are on the development hosts' shared home, under
`~/.hstream-parity/amdcal/w15/tools/`; unit 1 puts the one later units need
into the repository.

## What is built

One entry for each of the 34 units, under its number in
[the order](#the-order). This list says which units are built, and nothing
else is kept up to date with them: `AGENTS.md`,
[the parity design](gpu-backend-parity-design.md) and
[what the ROCm build does](amd-gpu.md) point here, and what the last two
tell of the units ends with the eight built by December 25, 2026.

A unit's pull request changes its own entry, between the blank lines around
it, and its own section under [the order](#the-order), in place of the
paragraph that says "Not built". Two units' entries and sections merge
without a conflict, in either order. The entry of a cut, units 11 to 21,
names the header its seam is once the cut is built.

So that two units do not meet anywhere else in this document, five parts
of it are kept as the plan stood on December 25, 2026, with units 1 to 7
and 10 built. Each says so where it stands; the paragraph about the
measured files says it by the commit it names, `1f95d3794`, which holds the
plan of that day. A unit built after that day,
which is units 8, 9 and 11 to 34, leaves them as they are and says what it
has to say of them in its own section, where the plan was wrong included:

- the opening's paragraph about the measured files;
- the table under [the order](#the-order), its own row included;
- the table of the seams and the list of their interfaces;
- the paragraph "What unit 22 needs";
- the table of the six differences, under choice 7 of
  [the ten choices](#the-ten-choices-and-how-they-were-made).

A sentence in one of those five may be untrue of the code once a unit is
built, and stays: it is the plan, and this list and the units' sections are
the account of what was built. Everywhere else a unit changes a sentence
only where its change makes that sentence false, by the smallest edit, and
the unit's description names each such sentence; that holds for another
unit's section too. `docs/gpu-backend-provenance.md` is a report a script
writes: a unit that takes master makes it again and does not merge it by
hand.

- **Unit 1** ([the manifest and the tools](#unit-1-the-manifest-and-the-tools)) is built.
  It is the manifest's two kinds of line and the tools, and it changes no
  file of the application.

- **Unit 2** ([replace the thirteen, and the version header](#unit-2-replace-the-thirteen-and-the-version-header)) is built.
  It made fourteen files of `src/apps/apps-common` the pinned DeepStream
  commit's own files, under Apache-2.0, and `hstream-cli --version` prints
  "deepstream-app version 9.2.0".

- **Unit 3** ([rebuild the model's headers](#unit-3-rebuild-the-models-headers)) is built.
  It rebuilt seventeen headers of the application on the pinned commit's
  files,
  and no output of an NVIDIA build that a compiler or a linker makes changed
  with it. One of the seventeen, `deepstream_dsfieldmask.h`, shares almost
  no run of code with any release; it is built on the sample header
  `deepstream_dsexample.h`, which its first version was with other names and
  this project's bins added. That base is the plan's own choice: it is not
  one of the ten and rests on no word of the owner's, and it is his to
  overrule.

- **Unit 4** ([rebuild the parsers](#unit-4-rebuild-the-parsers)) is built.
  It rebuilt the application's nineteen configuration parsers on the pinned
  commit's files, as unit 3 rebuilt the headers. Six of the parsers print line numbers in
  their messages, and those are larger now, so in an NVIDIA build their
  objects changed, and with them the archives, shared objects and programs
  that hold one, `hstream-cli` among them, and nothing else that a compiler
  or a linker makes.

- **Unit 5** ([rebuild the helpers and small bins](#unit-5-rebuild-the-helpers-and-small-bins)) is built.
  It rebuilt thirteen more sources of `src/apps/apps-common` on the pinned
  commit's files, each on the sample's source of its name (three helpers, eight of the
  sample's bins, the detector's and the tracker's bins), and took the tag
  off `WebRtcSignaling.cpp`, which was split out of the sink bin and shares
  with the sample's sink bin only lines any C file can have. That it has no
  base is the plan's own choice, not one of the ten, and the owner's to
  overrule. The line numbers that
  eleven of the thirteen print in their messages are twelve more, and
  nothing else in an NVIDIA build's objects changed. With units 4 and 5 both
  built, 8 files carried the tag.

- **Unit 6** ([the three application sources](#unit-6-the-three-application-sources)) is built.
  It recorded three sources of the application that carried no notice,
  `deepstream_app.cpp`, `PipelineApp.cpp` and `deepstream_dsfieldmask.cpp`,
  against the sample files they came from: each opens with its base's notice
  and says that it was changed here, nothing below the notice changed, and
  the line numbers the three print in their messages are twenty-four more,
  which is all that changed in an NVIDIA build's objects.
  `deepstream_dsfieldmask.cpp` is built on `deepstream_dsexample.c`, the bin
  builder it began as, though one of its functions follows the dewarper's
  builder and the residue script finds `deepstream_dewarper_bin.c` closest;
  that base is the plan's own choice as well, not one of the ten, and the
  owner's to overrule.

- **Unit 7** ([the structural files](#unit-7-the-structural-files)) is built.
  It rebuilt the two structural configuration files,
  `configs/ds_hockey_app_config.yaml` and
  `configs/ds_hockey_configure_stitching.yaml`, on the pinned commit's sample
  configuration, took the last exception out of the licence check of a ROCm
  build and removed the sample's Makefile. Five files carried the tag after
  it (`deepstream_sink_bin.cpp`, `deepstream_source_bin.cpp`,
  `gstdsfieldmask.cpp` and the dewarper's two sample configs) and no ROCm
  target named a tagged file; no key or value of either file changed, and
  no object, library or program an NVIDIA build ships changed.

- **Unit 8** ([the session comparison](#unit-8-the-session-comparison)) is built.
  It is the session comparison, `scripts/session_comparison.py`: a tool that
  records sessions of the NVIDIA application and compares two, and it
  changes no file of the application. A ROCm build runs that tool's test,
  which starts no application, and compiles and ships nothing of it.

- **Unit 9** ([split `deepstream_apps_common`](#unit-9-split-deepstream_apps_common)) is built.
  It split the application's common library into its model, its parsers and
  its shared bins, which build for both backends, and NVIDIA's sides. No
  source changed. In an NVIDIA build the library's dependents are compiled
  by the commands they were, every object is the bytes it was, and
  `hstream-cli` holds the library's objects in another order.

- **Unit 10** ([three fenced libraries](#unit-10-three-fenced-libraries)) is built.
  It makes `common:utils`, `scoreboard:source_segment_clock` and
  `//src/libs/camera`, the three libraries the application's four shared
  files call, build for both backends.

- **Unit 11** ([the start-up](#unit-11-the-start-up)) is built.
  It is the first cut of the four shared files: what `PipelineApp.cpp` did
  to prepare the process before it read an option is NVIDIA's side of
  `ApplicationStartup.h`, a seam of five functions. No AMD side of it
  exists and no AMD build compiles any of it.

- **Unit 12** ([version and device identity](#unit-12-version-and-device-identity)) is built.
  It is the second cut: where `PipelineApp.cpp` named CUDA and the SDK's
  version it asks through `BackendIdentity.h`, a seam of five functions,
  and NVIDIA's answers are the code that was there but for one initialiser.
  The configurator asks a device's memory of `common/GpuMemoryProfile`,
  which both backends build. No AMD side of the seam exists and no AMD
  build compiles any of it.

- **Unit 13** ([sample features](#unit-13-sample-features)) is built.
  What `deepstream_app.cpp` did for the sample's optional features, the 39
  places among it, is NVIDIA's side of `SampleFeatureHooks.h`, a seam of
  eight hooks that `DeepStreamSampleFeatures.cpp` registers before `main`.
  With none registered the shared file does nothing there. No AMD side of
  it exists and no AMD build compiles any of it.

- **Unit 14** ([the browser session](#unit-14-the-browser-session)) is built.
  It is the fourth cut of the four shared files: `PipelineApp.cpp` holds the
  browser's preview session through the abstract class of
  `BrowserSession.h`, a seam of 22 methods, and gets it from that header's
  factory where it asked NVIDIA's class. The seam has 24 since the preview
  sender's pause bracket (`BeginProcessPause`, `FinishProcessPause`).
  NVIDIA's side is the class that was
  there, which derives from the interface. No AMD side of it exists; a ROCm
  build compiles the header in its test and nothing else of the unit.

- **Unit 15** ([the factory table](#unit-15-the-factory-table)) is built.
  It is a cut of the four shared files and of two sources beside them: the
  seven places that named an element factory only NVIDIA's build registers
  ask `src/apps/apps-common/FactoryTable.h`, a seam of six functions.
  NVIDIA's side is `DeepStreamFactoryTable.cpp`. No AMD side exists. Two of
  the places are in libraries a ROCm build compiles, and a program that
  links one of them without a side defines what it asks.

- **Unit 16** ([model preparation and the sampler](#unit-16-model-preparation-and-the-sampler)) is built.
  It is a cut of `PipelineApp.cpp` and `configurator.cpp`: a launch's models
  are prepared by one call, the INT8 frame sampler is held as an abstract
  class made by a factory, and the low-memory profile asks which detector
  file it takes, all through `ModelPreparation.h`, a seam of five functions
  and one class. NVIDIA's side is the code that was there. No AMD side of
  the seam exists and no AMD build compiles any of it.

- **Unit 17** ([windows and preview sinks](#unit-17-windows-and-preview-sinks)) is not built.

- **Unit 18** ([sources: flags, counts and elements](#unit-18-sources-flags-counts-and-elements)) is built.
  Where twelve functions of `PipelineApp.cpp`, `configurator.cpp` and
  `deepstream_app.cpp` reached into the source bin their pipeline holds, at
  39 places, they ask `src/apps/apps-common/ApplicationSources.h`, a seam of
  thirteen functions that take the bin as a handle. NVIDIA's side is the
  reads that were there, and one store. No AMD side of it exists and no AMD
  build compiles any of it.

- **Unit 19** ([the seek: the replacement of the sources, and admission](#unit-19-the-seek-the-replacement-of-the-sources-and-admission)) is built.
  What the application's seek did to NVIDIA's source bin is nine functions
  of `ApplicationSources.h`, called where those lines stood; five reads of
  the bin ask unit 18's functions, and which sinks a seek may run under is
  `sink_type_admits_seek` of `deepstream_sinks.h`. NVIDIA's side is the
  lines that were there, in `deepstream_seek.cpp`. No AMD side of it exists.

- **Unit 20** ([sources: errors and teardown](#unit-20-sources-errors-and-teardown)) is not built.

- **Unit 21** ([sinks and audio](#unit-21-sinks-and-audio)) is built.
  The application asks an instance's sinks through six functions of
  `deepstream_sinks.h` and its audio bin through four of
  `deepstream_dsfieldmask.h`, beside `create_hmaudio_bin`. NVIDIA's sides
  are two sources of their own, `DeepStreamApplicationSinks.cpp` and
  `deepstream_hmaudio_bin.cpp`, which holds the audio branch builders that
  left `deepstream_dsfieldmask.cpp`. No AMD side of either seam exists.

- **Unit 22** ([the application links for AMD](#unit-22-the-application-links-for-amd)) is not built.

- **Unit 23** ([configuration](#unit-23-configuration)) is not built.

- **Unit 24** ([sources](#unit-24-sources)) is not built.

- **Unit 25** ([detector, mask, tracker](#unit-25-detector-mask-tracker)) is not built.

- **Unit 26** ([sinks and audio](#unit-26-sinks-and-audio)) is not built.

- **Unit 27** ([pause and commands](#unit-27-pause-and-commands)) is not built.

- **Unit 28** ([preview](#unit-28-preview)) is not built.

- **Unit 29** ([seek](#unit-29-seek)) is not built.

- **Unit 30** ([calibration](#unit-30-calibration)) is not built.

- **Unit 31** ([the rest of what the launcher has](#unit-31-the-rest-of-what-the-launcher-has)) is not built.

- **Unit 32** ([cutover](#unit-32-cutover)) is not built.

- **Unit 33** ([the AMD package](#unit-33-the-amd-package)) is not built.

- **Unit 34** ([retire the AMD launcher](#unit-34-retire-the-amd-launcher)) is not built.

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
  treatment.
- **The history does say.** The design and the audit have it that the
  repository's history begins with the files already changed and cannot say
  which release they came from. It begins, on master, with one squash commit.
  The 1,609 commits behind that commit are kept, and they show the samples
  entering on two days, 46 of 70 files as DeepStream 7.1.0's files byte for
  byte, and almost all of the text no release has being written commit by
  commit. The residue is 356 lines, not thousands.
- **"The application files call more of the SDK."** They do, and less than
  the outline feared. The application's own 196 files make 60 calls to 37
  SDK functions. 29 calls are to functions the pin already compiles, 8 to
  the four surface functions written on HIP, and 2 to the Jetson's EGL
  mappers. The other 21 are to functions NVIDIA publishes in the 9.2 sources
  and the pin does not hold: eight custom messages, smart record, version
  printing and the message broker. None is closed. What has no AMD answer is
  not a function. It is elements: `nvinfer`'s BF16 and INT8 engines, NvDCF,
  NVENC's capability probe, `hmplayeranalytics` and `hmgpupreviewsink`.
- **Six seams.** There are twelve, and when the plan was written the four
  files both builds compile reached across them in 322 places that had to
  be cut.
- **The replacement check** is practical for the four sources as written and
  is not needed for the nine headers. It needs the manifest to know
  application files, which it did not when this was written:
  [unit 1](#unit-1-the-manifest-and-the-tools) has taught it.
- **The session comparison** that the design makes the gate for every move
  of orchestration did not exist. No script in the repository recorded or
  compared a session. [Unit 8](#unit-8-the-session-comparison) wrote it.
- **The two applications are not two builds of one model.** The NVIDIA
  application is a GLib main loop over an asynchronous pipeline:
  `PipelineApp.cpp` names the main loop, its timeouts, its idle sources or
  a main context on 16 lines. The AMD launcher and its graph name none. One
  thread reads a pair, pushes it and decides what happens next: a pause, a
  seek, the end of the run. That is true of the stereo source and of the
  order of a run. It is less true of the outputs, each of which has a thread
  of its own already.
- **The installed SDK is not the tag.** The design says the `sources`
  directory of an installed 9.2 SDK is the same text as tag `v9.2.0`. For
  the 72 pinned files it is. For the application it is not: 8 of its 74
  files differ, the installed ones being newer, and six of the eight are
  counterparts of files to rebuild. What the eight are came out later:
  upstream has moved the tag, and that SDK's eight files are the text the
  tag names now. The SDK is monster's and ripper's, whose `version` file is
  of October 28, 2026, eight days before the commit the tag names now was
  made; meshy's, of November 30, and the Jetson's, of October 16, have the
  pinned commit's text. So an installed SDK follows what it was built from,
  and why each was built from the text it has is not known here. The pin is
  the commit the tag names in the checkout the pin was made from.

## The files

67 files carry `LicenseRef-NvidiaProprietary`: 46 under
`src/apps/apps-common`, 13 under its `deepstream-yaml`, 3 under
`src/apps/hstream-cli`, 4 config files and one under
`src/gst-plugins/gst-fieldmask`. 62 are C++ sources and headers, 19,248
lines. `docs/gpu-backend-provenance.md`, regenerated with this document, has
each one's closest file in the installed SDK and its shares.

That is the tree this plan was written from, and the tables below measure
it. [Unit 2](#unit-2-replace-the-thirteen-and-the-version-header) has since
replaced the fourteen files of the table's first row. 53 files carried the
tag then: 32 under `src/apps/apps-common`, 13 under its `deepstream-yaml`, 3
under `src/apps/hstream-cli`, 4 config files and one under
`src/gst-plugins/gst-fieldmask`. 48 were C++ sources and headers, 18,497
lines, and the report was regenerated with that unit.
[Unit 3](#unit-3-rebuild-the-models-headers) has rebuilt the sixteen headers
of the tables below, and `A/deepstream_dsfieldmask.h` with them. 37
files carried the tag after it: 17 under `src/apps/apps-common`, 13 under its
`deepstream-yaml`, 2 under `src/apps/hstream-cli`, the 4 config files and
the one under `src/gst-plugins/gst-fieldmask`. 32 were C++ sources and
headers, 16,159 lines, and the report was regenerated again.
[Unit 4](#unit-4-rebuild-the-parsers) has rebuilt the nineteen parsers of
the tables below, and
[unit 5](#unit-5-rebuild-the-helpers-and-small-bins) has rebuilt thirteen
more sources of them and taken the tag off `A/WebRtcSignaling.cpp`. With
unit 5 alone 23 files carried the tag, 18 of them C++ sources, 12,635
lines. With both, 8 files carried the tag: 2 under `src/apps/apps-common`
and none under its `deepstream-yaml`, `src/apps/hstream-cli/Makefile`, the
4 config files and the one under `src/gst-plugins/gst-fieldmask`. 3 were C++
sources, 8,639 lines, and the report was regenerated from the two together.
[Unit 7](#unit-7-the-structural-files) has rebuilt two of the four config
files and removed the Makefile. 5 files carry the tag now: the 3 sources,
and the dewarper's two sample configs.

| What happens | Files | Lines |
| --- | ---: | ---: |
| Replaced by upstream's text | 14 | 852 |
| Rebuilt on its 9.2 counterpart | 45 | 9,435 |
| Neither | 8 | 9,939 |

In the tables, `A/` is `src/apps/apps-common/`, `Y/` its `deepstream-yaml/`,
`C/` is `src/apps/hstream-cli/` and `F/` is `src/gst-plugins/gst-fieldmask/`.
A base is named from the repository's `src/` at the tag, which is the
installed SDK's `sources`: `includes/` is `apps/common/includes/`, `src/` is
`apps/common/src/`, `yaml/` is `apps/common/src/deepstream-yaml/`, `app/` is
`apps/sample_apps/deepstream-app/` and `gst-dsexample/` is
`gst-plugins/gst-dsexample/`.

**What the tables measure.** The table above counts files and their lines
and measures nothing. The seven that follow in this section measure the
files as `master` `a565d5625` had them, against the tag's `src/`, the tag
being the pinned commit, and each says above it what it is of. Six are of
sources, by runs alone: the report's measure, runs of ten code tokens, with
comments removed and string contents emptied. The table of the two config
files is by the line. Unit 1's script measures two things otherwise. It
reads the whole tag, `includes/` too, and counts a little more as text
elsewhere in 9.2. And a
line that a later commit's edit cut out of its run is counted by its whole
text where it still stands as the file's first version had it, which takes
lines out of the last column. [Unit 1](#unit-1-the-manifest-and-the-tools)
has its numbers beside these. The last five columns count code lines, which
leaves out blank lines and comments, and say where the tokens of a line are
also found:

- **In the base**: every token is in a run the file's base has. The base is
  the one file the manifest will name for it.
- **Elsewhere in 9.2**: a token is in a run of another file of the tag.
- **Earlier only**: a token is in a run that 7.1, 8.0 or 9.1.1 has and no
  file of the tag has.
- **First commit**: a token is in no release, and was in the file's first
  version in this repository's history, or in the first version of another
  of the 70 files measured. This is the residue.
- **Later commits**: the rest. No release has the text, and a commit after
  the file's first one wrote it.

A line with tokens of several kinds counts once, as the first of earlier
only, first commit, later commits, elsewhere, in the base.

**The history.** The application entered master as one commit, `8c1fdf27d`
of February 9, 2026, which changed 680 files. It is the squash of
[https://github.com/cjolivier01/HockeyMONStream/pull/2](https://github.com/cjolivier01/HockeyMONStream/pull/2).
The pull request's own commits are kept by the repository as
`refs/pull/2/head`, `0e383deeb`: 1,609 commits from November 28, 2024 to
February 9, 2026, whose last tree is the squash's. A clone does not fetch
that ref, no branch holds `0e383deeb`, and the branch the pull request came
from has moved on and holds 1,607 of the 1,609. Since December 24, 2026 the
annotated tag `history/pre-squash-pull-2` names `0e383deeb` in the
repository, so that the history every residue figure rests on is kept
there: `git fetch origin tag history/pre-squash-pull-2` brings all of it.
The release scripts read tags named `v*` only, and the commit is not an
ancestor of master, so `git describe` on master does not see the tag.

A file's first version is its blob in the commit that created it there.
Renames are followed as git follows them, and where git does not: on March
1, 2025 commit `38b0229d8` moved seventeen files of apps-common, fifteen
from `src/NAME.c` to `NAME.cpp` and two headers out of `includes/`, and
reformatted them, which git reads as seventeen deletions and additions. A
copy is not followed: a file that a commit makes as a copy of another
begins at that commit. A file created on
master after the squash begins on master, and what its creating commit
carried in from another measured file is that file's text, not its own.

That history says which release the samples were taken from, which the
design and the audit call not established:

- `eb711b13f`, December 20, 2024, adds the deepstream-app sample as nine
  files. `deepstream_app.h` and `deepstream_app_config_parser.c` are
  7.1.0's files byte for byte and not 8.0's. `deepstream_app.c` was already
  changed, and so was `deepstream_app_main.c`, the file that became
  `PipelineApp.cpp`.
- `c84a55097`, February 28, 2025, adds 64 files of apps-common. 42 are
  7.1.0's byte for byte, 33 of them 8.0's as well, none 9.1.1's or 9.2's.
- `e209234f2`, December 14, 2024, adds the gst-dsexample sample, whose
  `gstdsexample.cpp` is 7.1.0's and not 8.0's. A week later `2959733a8`
  makes `gstdsfieldmask.cpp` as a copy of that file as it then stood,
  already changed.
- Of the 70 files measured here, 45 were 7.1.0's files when first
  committed. 22 were already changed, two are this repository's own and one
  was added on master later.

So the samples are DeepStream 7.1.0's. That is the baseline the audit
inferred from the version header and could not establish.

### Replaced by upstream's text

At `a565d5625`, against the tag's `src/`, by runs alone:

| File | Lines | Its base at `v9.2.0` | Of ours | Of theirs | In the base | Elsewhere in 9.2 | Earlier only | First commit | Later commits |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `A/deepstream_c2d_msg.h` | 52 | `includes/deepstream_c2d_msg.h` | 100% | 100% | 34 | 0 | 0 | 0 | 0 |
| `A/deepstream_c2d_msg_util.h` | 46 | `includes/deepstream_c2d_msg_util.h` | 100% | 100% | 25 | 0 | 0 | 0 | 0 |
| `A/deepstream_dewarper.h` | 51 | `includes/deepstream_dewarper.h` | 100% | 100% | 32 | 0 | 0 | 0 | 0 |
| `A/deepstream_dewarper_bin.cpp` | 142 | `src/deepstream_dewarper_bin.c` | 100% | 100% | 103 | 0 | 0 | 0 | 0 |
| `A/deepstream_dsanalytics.cpp` | 57 | `src/deepstream_dsanalytics.c` | 100% | 100% | 31 | 0 | 0 | 0 | 0 |
| `A/deepstream_dsanalytics.h` | 44 | `includes/deepstream_dsanalytics.h` | 100% | 100% | 21 | 0 | 0 | 0 | 0 |
| `A/deepstream_image_save.h` | 38 | `includes/deepstream_image_save.h` | 100% | 100% | 22 | 0 | 0 | 0 | 0 |
| `A/deepstream_osd.h` | 72 | `includes/deepstream_osd.h` | 100% | 100% | 42 | 0 | 0 | 0 | 0 |
| `A/deepstream_preprocess.cpp` | 57 | `src/deepstream_preprocess.c` | 100% | 100% | 31 | 0 | 0 | 0 | 0 |
| `A/deepstream_preprocess.h` | 56 | `includes/deepstream_preprocess.h` | 100% | 100% | 22 | 0 | 0 | 0 | 0 |
| `A/deepstream_segvisual.h` | 56 | `includes/deepstream_segvisual.h` | 100% | 100% | 27 | 0 | 0 | 0 | 0 |
| `A/deepstream_segvisual_bin.cpp` | 83 | `src/deepstream_segvisual_bin.c` | 100% | 100% | 53 | 0 | 0 | 0 | 0 |
| `A/deepstream_tiled_display.h` | 78 | `includes/deepstream_tiled_display.h` | 100% | 100% | 34 | 0 | 0 | 0 | 0 |
| **13 files** | **832** | | | | **477** | **0** | **0** | **0** | **0** |

`deepstream_dsanalytics.cpp` and `deepstream_preprocess.cpp` include
`deepstream_common.h` after their own header where upstream includes it
first. The other eleven have upstream's tokens in upstream's order. What else
differs in all thirteen is the notice, upstream's being Apache-2.0 and five
lines longer, and the layout: this repository's copies were reformatted. No
difference is a behaviour.

The fourteenth is `A/deepstream_app_version.h`, 20 lines. It was 7.1's file
byte for byte and said 7.1.0. 9.2's says 9.2.0. `PipelineApp.cpp:4465` and
`:4472` print it for `--version` and `--version-all`, and printed
`deepstream-app version 7.1.0`. Replacing it changes that line to 9.2.0 on
every NVIDIA host, whatever SDK the host has installed. Nothing in the
repository reads the line. It is the one replacement whose object changes,
and the line is kept, reading 9.2.0 (choice 4).

All fourteen are replaced since unit 2, and the table above is of the files
as they were. As upstream's files they are 968 lines, 525 of them code, and
the residue script puts every code line in its base.

### Rebuilt on the 9.2 counterpart

At `a565d5625`, against the tag's `src/`, by runs alone:

| File | Lines | Its base at `v9.2.0` | Of ours | Of theirs | In the base | Elsewhere in 9.2 | Earlier only | First commit | Later commits |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `A/deepstream_c2d_msg.cpp` | 190 | `src/deepstream_c2d_msg.c` | 98% | 99% | 146 | 2 | 0 | 0 | 0 |
| `A/deepstream_osd_bin.cpp` | 100 | `src/deepstream_osd_bin.c` | 97% | 98% | 68 | 2 | 0 | 1 | 0 |
| `C/deepstream_app_config_parser.cpp` | 710 | `app/deepstream_app_config_parser.c` | 97% | 91% | 586 | 2 | 0 | 0 | 8 |
| `A/deepstream_secondary_preprocess.cpp` | 289 | `src/deepstream_secondary_preprocess.c` | 96% | 99% | 201 | 0 | 0 | 0 | 7 |
| `A/deepstream_tiled_display_bin.cpp` | 80 | `src/deepstream_tiled_display_bin.c` | 96% | 95% | 50 | 0 | 0 | 0 | 0 |
| `A/deepstream_c2d_msg_util.cpp` | 272 | `src/deepstream_c2d_msg_util.c` | 96% | 95% | 203 | 1 | 1 | 1 | 0 |
| `A/deepstream_dsexample.cpp` | 107 | `src/deepstream_dsexample.c` | 94% | 97% | 69 | 3 | 0 | 1 | 0 |
| `A/deepstream_secondary_gie_bin.cpp` | 441 | `src/deepstream_secondary_gie_bin.c` | 94% | 90% | 324 | 0 | 2 | 0 | 16 |
| `Y/deepstream_image_save_yaml.cpp` | 77 | `yaml/deepstream_image_save_yaml.cpp` | 93% | 93% | 55 | 4 | 0 | 0 | 0 |
| `A/deepstream_config_file_parser.cpp` | 1,943 | `src/deepstream_config_file_parser.c` | 93% | 78% | 1,682 | 15 | 2 | 0 | 56 |
| `Y/deepstream_msgconv_yaml.cpp` | 90 | `yaml/deepstream_msgconv_yaml.cpp` | 93% | 93% | 69 | 4 | 0 | 0 | 0 |
| `A/deepstream_secondary_preprocess.h` | 74 | `includes/deepstream_secondary_preprocess.h` | 91% | 94% | 37 | 0 | 0 | 0 | 1 |
| `Y/deepstream_osd_yaml.cpp` | 130 | `yaml/deepstream_osd_yaml.cpp` | 91% | 88% | 105 | 3 | 0 | 0 | 2 |
| `Y/deepstream_streammux_yaml.cpp` | 97 | `yaml/deepstream_streammux_yaml.cpp` | 91% | 89% | 76 | 3 | 0 | 0 | 1 |
| `A/deepstream_secondary_gie.h` | 74 | `includes/deepstream_secondary_gie.h` | 91% | 93% | 36 | 0 | 0 | 0 | 1 |
| `A/deepstream_streammux.cpp` | 84 | `src/deepstream_streammux.c` | 91% | 70% | 45 | 2 | 0 | 0 | 1 |
| `A/deepstream_audio_classifier_bin.cpp` | 165 | `src/deepstream_audio_classifier_bin.c` | 90% | 95% | 112 | 1 | 2 | 0 | 9 |
| `A/deepstream_common.h` | 161 | `includes/deepstream_common.h` | 89% | 71% | 86 | 0 | 0 | 0 | 1 |
| `Y/deepstream_segvisual_yaml.cpp` | 62 | `yaml/deepstream_segvisual_yaml.cpp` | 89% | 89% | 37 | 4 | 0 | 0 | 0 |
| `A/deepstream_tracker.h` | 70 | `includes/deepstream_tracker.h` | 88% | 90% | 36 | 0 | 0 | 0 | 2 |
| `A/deepstream_streammux.h` | 57 | `includes/deepstream_streammux.h` | 86% | 71% | 37 | 0 | 0 | 0 | 0 |
| `Y/deepstream_msgconsumer_yaml.cpp` | 90 | `yaml/deepstream_msgconsumer_yaml.cpp` | 86% | 86% | 66 | 5 | 1 | 0 | 0 |
| `A/deepstream_primary_gie.h` | 48 | `includes/deepstream_primary_gie.h` | 82% | 88% | 17 | 0 | 0 | 1 | 0 |
| `A/deepstream_config_file_parser.h` | 300 | `includes/deepstream_config_file_parser.h` | 79% | 63% | 92 | 3 | 2 | 1 | 8 |
| `A/deepstream_common.cpp` | 235 | `src/deepstream_common.c` | 78% | 97% | 151 | 6 | 0 | 16 | 6 |
| `Y/deepstream_dewarper_yaml.cpp` | 63 | `yaml/deepstream_dewarper_yaml.cpp` | 77% | 75% | 40 | 3 | 0 | 0 | 4 |
| `A/deepstream_gie.h` | 96 | `includes/deepstream_gie.h` | 75% | 67% | 56 | 0 | 0 | 2 | 3 |
| `Y/deepstream_tiled_display_yaml.cpp` | 58 | `yaml/deepstream_tiled_display_yaml.cpp` | 75% | 74% | 33 | 6 | 0 | 0 | 4 |
| `Y/deepstream_preprocess_yaml.cpp` | 51 | `yaml/deepstream_preprocess_yaml.cpp` | 71% | 70% | 28 | 3 | 0 | 0 | 4 |
| `A/deepstream_perf.h` | 96 | `includes/deepstream_perf.h` | 71% | 74% | 63 | 0 | 0 | 0 | 7 |
| `Y/deepstream_gie_yaml.cpp` | 233 | `yaml/deepstream_gie_yaml.cpp` | 70% | 70% | 144 | 24 | 0 | 1 | 28 |
| `A/deepstream_config.h` | 113 | `includes/deepstream_config.h` | 70% | 88% | 61 | 3 | 0 | 2 | 14 |
| `A/deepstream_dsexample.h` | 48 | `includes/deepstream_dsexample.h` | 66% | 66% | 22 | 1 | 0 | 2 | 0 |
| `Y/deepstream_sink_yaml.cpp` | 201 | `yaml/deepstream_sink_yaml.cpp` | 65% | 85% | 135 | 12 | 0 | 0 | 33 |
| `Y/deepstream_tracker_yaml.cpp` | 130 | `yaml/deepstream_tracker_yaml.cpp` | 63% | 74% | 81 | 10 | 1 | 0 | 18 |
| `A/deepstream_audio_classifier.h` | 46 | `includes/deepstream_audio_classifier.h` | 60% | 60% | 10 | 4 | 0 | 0 | 2 |
| `A/deepstream_perf.cpp` | 295 | `src/deepstream_perf.c` | 58% | 71% | 161 | 5 | 0 | 0 | 70 |
| `Y/deepstream_dsexample_yaml.cpp` | 61 | `yaml/deepstream_dsexample_yaml.cpp` | 58% | 71% | 33 | 4 | 0 | 5 | 3 |
| `A/deepstream_primary_gie_bin.cpp` | 269 | `src/deepstream_primary_gie_bin.c` | 52% | 79% | 137 | 30 | 4 | 22 | 15 |
| `A/deepstream_tracker_bin.cpp` | 115 | `src/deepstream_tracker_bin.c` | 42% | 79% | 45 | 3 | 0 | 1 | 31 |
| `A/deepstream_sinks.h` | 259 | `includes/deepstream_sinks.h` | 40% | 68% | 104 | 4 | 5 | 2 | 65 |
| `A/deepstream_config_yaml.h` | 85 | `includes/deepstream_config_yaml.h` | 30% | 33% | 28 | 1 | 0 | 0 | 19 |
| `C/deepstream_app.h` | 451 | `app/deepstream_app.h` | 18% | 42% | 120 | 2 | 5 | 0 | 197 |
| **43 files** | **8,616** | | | | **5,687** | **175** | **25** | **58** | **636** |

Two config files are rebuilt with them. At `a565d5625`, by the line, with
comments and blank lines left out and white space collapsed, against the
`.yml`, `.yaml` and `.txt` files of the tag's `src/`, the second file
followed through its copy into the first:

| File | Lines that are not comments | In a 9.2 config | With its first commit | Later commits |
| --- | ---: | ---: | ---: | ---: |
| `configs/ds_hockey_app_config.yaml` | 283 | 153 | 4 | 126 |
| `configs/ds_hockey_configure_stitching.yaml` | 93 | 37 | 0 | 56 |

Counted as distinct lines the first file has 179: 71, 4 and 104. The
second has 68: 20, none and 48. The first was added by the pull request's
first commit, `f56468fd9` of November 28, 2024, already changed from a
sample. Its four lines were 578, 584, 588 and 594 then, and are 590, 596,
600 and 606 since unit 7's comments: the engine paths and
config names of the sample's two secondary detectors, which are off. The
two engine paths are in 7.1's sample configs. git follows the second file
back into the first. Both are structural configuration the application
parses, and the first was the licence check's last exception until
[unit 7](#unit-7-the-structural-files). Unit 1's
script measures both by the same rule but for one thing: a copy begins a
file, for a configuration file as for a source, so there the second file
has first-commit lines of its own.
[Unit 1](#unit-1-the-manifest-and-the-tools) has the numbers.

A rebuilt file keeps its content. What changes is its notice and its record:
the file says which 9.2 file it is built on, and the manifest holds that
file's hash.

Six of these bases are another text at upstream's `v9.2.0` as it is now than
at the pinned commit:

- `includes/deepstream_streammux.h`, on which unit 3 rebuilds;
- `src/deepstream_config_file_parser.c`, `app/deepstream_app_config_parser.c`
  and `app/deepstream_app_config_parser_yaml.cpp`, the last the base of an
  untagged file: unit 4's;
- `src/deepstream_streammux.c` and `src/deepstream_secondary_gie_bin.c`:
  unit 5's.

Each of those units rebuilds on the pinned commit's file: the notice it
copies and the hash its line records are that commit's. A rebuilt file keeps
this repository's behaviour whichever text its base has, so the base is a
record, and no unit depends on which of the two a checkout's tag names.

### Neither

At `a565d5625`, against the tag's `src/`, by runs alone:

| File | Lines | Its base at `v9.2.0` | Of ours | Of theirs | In the base | Elsewhere in 9.2 | Earlier only | First commit | Later commits |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `A/deepstream_source_bin.cpp` | 5,694 | `src/deepstream_source_bin.c` | 23% | 90% | 1,422 | 211 | 21 | 22 | 3,225 |
| `A/deepstream_sink_bin.cpp` | 2,446 | `src/deepstream_sink_bin.c` | 27% | 80% | 1,028 | 119 | 2 | 20 | 945 |
| `F/gstdsfieldmask.cpp` | 499 | `gst-dsexample/gstdsexample.cpp` | 30% | 13% | 177 | 11 | 0 | 82 | 80 |
| `A/WebRtcSignaling.cpp` | 781 | none that makes a row of the report | 1% | 1% | 7 | 27 | 0 | 108 | 477 |
| `A/deepstream_dsfieldmask.h` | 360 | none that makes a row of the report | 2% | 1% | 6 | 11 | 0 | 111 | 84 |
| **5 files** | **9,780** | | | | **2,640** | **379** | **23** | **343** | **4,811** |

- `deepstream_source_bin.cpp` and `deepstream_sink_bin.cpp` are NVIDIA's
  decode and encode. The AMD build has `VaStereoVideo` and `VaProgramSink`
  instead. Both stay tagged and NVIDIA-only, and are not rebuilt (choice 6).
  Rebuilding them is possible and not needed: it would end the tag in the
  tree, at 42 lines of residue between them.
- `gstdsfieldmask.cpp` is the `dsfieldmask` element's shell. Commit
  `2959733a8` of December 21, 2024 made it as a copy of the repository's
  `gstdsexample.cpp`, which had been 7.1.0's file a week before: 1,251
  lines, 691 of them not the sample's. 82 of its lines at `a565d5625` came
  with that commit and are in no release. AMD has `hmfieldmask`. The file
  stays tagged, so no decision rests on those lines.
- `WebRtcSignaling.cpp` was created on master, by commit `4cab29871` of
  October 25, 2026, which split it out of the sink bin: 706 lines then, and
  it carried the tag because of the split. Of its 619 code lines at
  `a565d5625`, 108 hold text that was new in that commit and is in no
  release. 439 hold text
  the commit took from the sink bin, where later commits of the history had
  written it. 38 were written since, and 34 are 9.2's text. It lost the
  tag at [unit 5](#unit-5-rebuild-the-helpers-and-small-bins), whose
  description lists the 108 (choice 5) and says what the lines counted as
  9.2's text are. After `deepstream_dsfieldmask.h`, below, turned out to
  have a file to be built on, this one was read again beside the sample's
  sink bin, which the file it was split out of descends from. It shares
  with it only lines any C file can have, and stays without a base:
  unit 5 says what was read.
- `deepstream_dsfieldmask.h` declares the stitcher, play-tracker, cropper
  and audio bins, which no release has. By runs alone, 111 of its 212 code
  lines came with its first commit and 84 were written later; with the
  whole line counted too, 119 did
  ([unit 1](#unit-1-the-manifest-and-the-tools)). It loses the tag at unit
  3, whose description lists them (choice 1). This table, and the plan with
  it, took the header to have no upstream file, and that was wrong. Almost
  no file of a release shares a run of ten tokens with it, which is all the
  table measures: of its 864 runs the V4L2 source that shares the most has
  17, `deepstream_dewarper.h` has 14 and `deepstream_dsexample.h` has 3. But
  its first version is the sample header
  `deepstream_dsexample.h` with the names changed and this project's bins
  added, so it is not left without a base:
  [unit 3](#unit-3-rebuild-the-models-headers) rebuilds it on that file and
  says how that was found.
- `src/apps/hstream-cli/Makefile`, 79 lines, is the sample's. Bazel builds
  the application and nothing names the file. It is removed.
- `configs/deepstream/config_dewarper_action1.txt` and
  `config_dewarper_null.txt`, 44 and 36 lines, are sample configs. The
  disabled `dewarper0` group of `configs/ds_hockey_app_config.yaml`, at line
  481, names the first. Nothing reads either while that group is off. They
  stay out of every AMD package, as the design already says.

### Untagged files that need the same treatment

At `a565d5625`, against the tag's `src/`, by runs alone:

| File | Lines | Its base at `v9.2.0` | Of ours | Of theirs | In the base | Elsewhere in 9.2 | Earlier only | First commit | Later commits |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `C/deepstream_app.cpp` | 3,055 | `app/deepstream_app.c` | 53% | 67% | 1,535 | 59 | 9 | 0 | 766 |
| `C/deepstream_app_config_parser_yaml.cpp` | 994 | `app/deepstream_app_config_parser_yaml.cpp` | 30% | 71% | 281 | 53 | 0 | 0 | 504 |
| `Y/deepstream_source_yaml.cpp` | 352 | `yaml/deepstream_source_yaml.cpp` | 40% | 87% | 149 | 17 | 4 | 0 | 111 |
| `Y/deepstream_config_yaml.cpp` | 184 | `yaml/deepstream_config_yaml.cpp` | 47% | 90% | 49 | 4 | 0 | 0 | 46 |
| `Y/deepstream_dsanalytics_yaml.cpp` | 42 | `yaml/deepstream_dsanalytics_yaml.cpp` | 90% | 91% | 35 | 2 | 0 | 0 | 0 |
| `A/deepstream_sources.h` | 460 | `includes/deepstream_sources.h` | 27% | 57% | 114 | 3 | 7 | 2 | 155 |
| `A/deepstream_dsfieldmask.cpp` | 1,774 | `src/deepstream_dewarper_bin.c` | 4% | 59% | 226 | 242 | 3 | 290 | 714 |
| `C/PipelineApp.cpp` | 11,209 | `app/deepstream_app_main.c` | 2% | 26% | 466 | 775 | 24 | 6 | 9,062 |
| **8 files** | **18,070** | | | | **2,855** | **1,155** | **47** | **298** | **11,358** |

`docs/gpu-backend-provenance-audit.md` lists these as staying on NVIDIA's
side under two applications. Under one, an AMD build compiles all eight.
Each is rebuilt: it gets its base's notice and a record, as a tagged file
does. `PipelineApp.cpp` shares 2% of its runs with the sample's
`deepstream_app_main.c`, which is 26% of that file's. Its base's text is 466
of its 10,333 code lines; the 775 lines found elsewhere in 9.2 are ten-token
idioms shared with files it never came from. `deepstream_dsfieldmask.cpp`
shares 4% with `deepstream_dewarper_bin.c`, the pattern every bin builder
follows.

[Unit 6](#unit-6-the-three-application-sources) has rebuilt three of the
eight: `deepstream_app.cpp`, `PipelineApp.cpp` and
`deepstream_dsfieldmask.cpp`. The file the table names beside
`deepstream_dsfieldmask.cpp` is the one that shares the most runs with it,
not the one it came from. It is built on `src/deepstream_dsexample.c`, and
unit 6 says why.

### Residue

Residue is code that is in neither a release nor identifiably written here.
With the history, and by the tables' measure, which is runs of tokens with
strings emptied and comments left out, that is the column **First
commit**: text that was already in a file when it was first committed, and
that 7.1, 8.0, 9.1.1 and 9.2 do not have. The history cannot show such text
being written, except in a file that began as a copy. Everything else no
release has, it can: 11,994 lines of the files to rebuild were written by
later commits. The column is not all of the residue: the paragraph below
that begins "The measure has the limits" says what the measure does not
count.

Over the 51 files to rebuild, 22,294 code lines, at `a565d5625`, against the
tag's `src/`, by runs alone:

| Where the text is | Lines |
| --- | ---: |
| In the file's base at `v9.2.0` | 8,542 |
| Elsewhere in 9.2 | 1,330 |
| In 7.1, 8.0 or 9.1.1 and not in 9.2 | 72 |
| **Came with a first commit and is in no release: the residue** | **356** |
| Written by a later commit | 11,994 |

The residue, file by file, with the five files of the neither table for
comparison, measured the same way:

| File | What happens | Code lines | First commit | Of those, moved in | Upper bound | The file's first version |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| `A/deepstream_dsfieldmask.cpp` | rebuilt, untagged | 1,475 | 290 | 12 | 295 | `c84a55097`, February 28, 2025: 936 lines, no release's file |
| `A/deepstream_dsfieldmask.h` | neither by this measure; rebuilt at unit 3 | 212 | 111 | 0 | 111 | `c84a55097`, February 28, 2025: no release's file, and written from the sample's `deepstream_dsexample.h` |
| `A/WebRtcSignaling.cpp` | neither | 619 | 108 | 0 | 112 | `4cab29871`, October 25, 2026, on master: split out of the sink bin |
| `F/gstdsfieldmask.cpp` | neither | 350 | 82 | 2 | 96 | `2959733a8`, December 21, 2024: a copy of the sample's file, already changed |
| `A/deepstream_primary_gie_bin.cpp` | rebuilt | 208 | 22 | 0 | 24 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_source_bin.cpp` | neither | 4,901 | 22 | 3 | 72 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_sink_bin.cpp` | neither | 2,114 | 20 | 7 | 23 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_common.cpp` | rebuilt | 179 | 16 | 0 | 16 | `c84a55097`, February 28, 2025: already changed |
| `C/PipelineApp.cpp` | rebuilt, untagged | 10,333 | 6 | 6 | 252 | `eb711b13f`, December 20, 2024: already changed |
| `Y/deepstream_dsexample_yaml.cpp` | rebuilt | 45 | 5 | 0 | 5 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_config.h` | rebuilt | 80 | 2 | 0 | 2 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_dsexample.h` | rebuilt | 25 | 2 | 0 | 2 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_gie.h` | rebuilt | 61 | 2 | 0 | 2 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_sinks.h` | rebuilt | 180 | 2 | 0 | 2 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_sources.h` | rebuilt, untagged | 281 | 2 | 0 | 2 | `c84a55097`, February 28, 2025: already changed |
| `Y/deepstream_gie_yaml.cpp` | rebuilt | 197 | 1 | 0 | 3 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_c2d_msg_util.cpp` | rebuilt | 206 | 1 | 0 | 1 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_config_file_parser.h` | rebuilt | 106 | 1 | 0 | 1 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_dsexample.cpp` | rebuilt | 73 | 1 | 0 | 1 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_osd_bin.cpp` | rebuilt | 71 | 1 | 0 | 1 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_primary_gie.h` | rebuilt | 18 | 1 | 0 | 1 | `c84a55097`, February 28, 2025: already changed |
| `A/deepstream_tracker_bin.cpp` | rebuilt | 80 | 1 | 1 | 1 | `c84a55097`, February 28, 2025: 7.1.0's file |
| **The 51 files to rebuild** | | **22,294** | **356** | **19** | **635** | |

- **356 lines in 17 files, 290 of them in one.**
  `deepstream_dsfieldmask.cpp` builds this repository's own bins. No release
  has a file like it, and it was 936 lines long when first committed. The
  other sixteen files hold 66 lines.
  [Unit 6](#unit-6-the-three-application-sources) found what this measure
  could not: the file began as the sample's `deepstream_dsexample.c` with
  other names, and four of the fifteen functions of its first version
  follow a sample's bin builder.
- **`PipelineApp.cpp` has six.** By runs, with strings emptied, nothing
  that no release has is left of its own first version. The six are in the
  first version of another listed file.
- **The upper bound** counts a line when its ten tokens are in the first
  version of any source file the pull request added, at any time and
  whatever the file is. It is 635 lines, 252 of them in `PipelineApp.cpp`.
  The history shows each of those 252 being written into `PipelineApp.cpp`
  by a later commit. Their tokens also occur in the first versions of files
  that came in whole, a video player and a remote-control bridge among
  them. The rule used here counts the file's own first version and the
  first versions of the other 69 files measured, which are the files that
  share code with the samples and among which text did move. The upper
  bound is given beside it because a line can have been copied from a file
  that came in whole.
- **Earlier only, 72 lines.** This is where NVIDIA's text of 7.1 or 8.0
  that 9.2 no longer has would show. 27 of the 72 hold a token of the
  file's own first version, so they are that. The other 45 came with later
  commits; a unit reads each and says whether it matches a release by
  chance. The rule for all 72 is choice 2, and it is applied one line at a
  time, or by bisection, in both configurations: a unit's comparison of
  base against head cannot say which of its lines moved an object, and the
  notice moves in the same commit. A line takes 9.2's text where there is
  one and NVIDIA's object stays equal with it. A line that 9.2 dropped, and
  a line that a later commit wrote and that matches an earlier release by
  chance, have no 9.2 text to take: they stay and are listed with the
  unit's residue. So does a line whose 9.2 text would change the object.
  The 72 are in units 3 to 6: 19, 8, 9 and 36.
- **Against the installed SDK** the same files give 138 lines earlier only,
  360 of residue and 658 by the upper bound: the tag holds more samples
  than the SDK installs.
- **With the whole line counted too**, as unit 1's script counts, the same
  files against the same sources give 357 lines of residue and 642 by the
  upper bound, and `deepstream_dsfieldmask.h` has 119 for its 111.
  [Unit 1](#unit-1-the-manifest-and-the-tools) has the table and the
  lines.

The line ranges of every file are in
`~/.hstream-parity/amdcal/w15/tools/residue-lines-a565d5625.txt` on the
development hosts' shared home: the residue, the earlier-only lines, and
apart from them the lines only the upper bound counts. Those are the lines
of this section's measure. Each of units 2 to 7 puts the lines of its own
files into its description, by file and line, as the script prints them
when the unit is made (choice 1). Unit 2 has none.

The measure has the limits the report states. It compares runs of ten
tokens, so a short edit hides its neighbours, and a line counts with its
first commit when one run of it was there, whatever else the line holds
now. It empties string literals and leaves comments out, so a line of a
first version that differs from a release's line only inside a string, or
that is a comment, is not in the column. It has read four releases and
nothing older. Text taken in a later commit from a source that is in none
of the four counts as written by that commit. So the column is not the
lines the first commits wrote: it holds lines that later commits wrote in
part, and it lacks lines whose own text is in a string or a comment: in a
string, 45 code lines of the 70 sources, 35 of them in the 51 files to
rebuild. The script prints those in a second list, which it makes by
holding the files' lines and their first versions' statements, strings and
comments kept, to the first versions and to the releases across line breaks
([unit 1b](#unit-1b-the-two-scripts-hardened)). Each unit gives both lists.

`scripts/application_residue.py`, which unit 1 adds, prints the table rows
and the line ranges for a source, and for a configuration file by the line.
It refuses a file of any other kind by name. It needs the tag, the three
earlier releases' sources and the pull request's history. 7.1 and 8.0 are
proprietary and cannot be in the repository, so the script runs on the
development hosts.

### How a file is stored and held to upstream

One manifest. `third_party/deepstream/MANIFEST` already names the
repository, the tag, the commit and the licence, and
`scripts/sync_deepstream_sources.py --check` with
`//scripts:deepstream_pin_test` already holds the tree to it. A second
manifest could name another commit. Two new kinds of line:

- `replaces HASH LOCAL UPSTREAM`: the file at `LOCAL` is the pinned commit's
  file `UPSTREAM`, byte for byte. It stays where it is, under the name it
  has, so no include or object path moves. No second copy goes under
  `third_party/`. The check hashes the local file.
- `rebuilt HASH LOCAL UPSTREAM`: the file at `LOCAL` is built on `UPSTREAM`,
  whose hash at the pinned commit is recorded. The base is not copied into
  the tree: nothing compiles it, and the residue needs the earlier releases
  in any case. The check holds the local file's notice.

The pin's test reads its files from its runfiles, which today are the
`pin` file group of `third_party/deepstream`. A file under `src/apps` or
`configs` that the manifest names has to be there too. Unit 1 gives the
pin's `BUILD.bazel` one list of such files, `APPLICATION_FILES`, empty at
first, which the `pin` file group takes, and `--check` holds the list and
the manifest's lines to each other. A unit that adds a manifest line adds
the file's label to the list, and exports the file from its package. No
deliverable's input changes with that. The check reads the list as text,
from its one assignment, so the build file may do nothing else with the
name than add it to another list with `+`. That reading names a file before
a build. It does not see what Bazel makes of the build file: what holds a
line's file to the build is the pin's test, which fails on a file it was
not given ([unit 1](#unit-1-the-manifest-and-the-tools), item 3).

A line's file has to be the one of its name under the root that the
manifest's own path ends in, both followed through every link. So
`--check`, `--compare` and `--installed` refuse a file that is a link and
a file under a directory that is one, and pass a tree that is reached
through links as a whole, as a build's tree is. Since
[unit 1b](#unit-1b-the-two-scripts-hardened) `--upstream`, which writes,
refuses a link below the repository's root on the way to a file it holds,
a build's tree too. An upstream path has to be a regular file of the
commit. Unit 1, items 4 and 5, says what the rule lets through, and what
`--upstream` leaves behind when a rename fails.

An installed 9.2.0 SDK has the pinned commit's text or the text the tag
names now, by what it was built from
([Where the outline was wrong](#where-the-outline-was-wrong)). The six
bases that the next paragraph gives as differing are of the SDK this plan
was measured with, monster's and ripper's. In meshy's and in the Jetson's
9.2.0 SDK all six are the pinned commit's text.

`--upstream` and `--compare` read both kinds from a checkout at the pinned
commit, as they read the pin's files. `--upstream` writes all it has to
write or nothing, as far as a file system allows. `--installed` compares
the `replaces` files with an installed SDK of the pinned version and leaves
the bases out: six of them differ between the installed 9.2.0 SDK and the
tag. An installed SDK of another version is reported and not compared, as
now. The Jetson's was 9.1.1 when this was written and has been 9.2.0, the
pin's version, since December 2, 2026, so the check compares there too.

Notices:

- A replaced file carries upstream's notice, because it is upstream's file.
- A rebuilt file opens with its base's notice unchanged, then one comment:
  that HockeyMONStream changed the file, from which upstream file, and that
  the manifest has the hash. Apache-2.0 asks for both. This repository's
  changes stay under its default licence, which `LICENSING.md` states, so
  the file is `Apache-2.0 AND GPL-3.0-or-later` (choice 3).
- A file that is the owner's loses the tag and takes the default.

`LICENSING.md` gains a section with two lists, the replaced files with their
upstream paths and the rebuilt files with their bases, and its sentence
about proprietary source in the CLI names what is still tagged. It changed
in unit 2, the unit that changed the first files, and has both lists since
unit 3.

The licence check does not change. `scripts/check_licence_tags.py` and the
aspect in `bazel/licence.bzl` read each file a ROCm target names. A file
that loses the tag passes. `TAGGED_ALLOWED` fails a build when its file is
no longer tagged, so unit 7 takes its one entry out in the same change. After
unit 7 five files carry the tag, and no ROCm target names any of them.

Nothing reformats a replaced file: the repository has `.clang-format` and no
script that applies it. `--check` would fail on the hash if someone did.
[Unit 2](#unit-2-replace-the-thirteen-and-the-version-header) looked for
what else could change one, and lists what it found.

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
  the same file: tried here with GCC 15.2. GCC warns that `__LINE__` is
  redefined, and no option silences that warning, so the comparison build
  cannot use `-Werror`. Only the two build files of `gst-dsxvideoconvert`
  do. `--config=opt` has no `-g`, so there is no line table. Bazel gives
  one file the option with `--per_file_copt`.
- **The object, for the nine headers.** Not needed. They declare structs and
  functions and hold no code. A header's own line numbers reach no object.
  The check is the stronger one: every NVIDIA deliverable hash-equal.
- **What the check does not show.** The shipped objects of the four sources
  do change: the line numbers their error messages print. Nothing reads
  those.
- **On the Jetson.** The same. Base and head are both compiled against the
  headers installed there, which were 9.1.1's when this was written and have
  been 9.2.0's since December 2, 2026. The thirteen compare the same way with
  9.1.1's files, so the text asks nothing of 9.2's headers. The comparison
  is made where a sysroot is, on `meshy`, or on `stubby`.

A rebuilt source has the same problem and the same answer: its new notice is
longer than the old one, every line below it moves, and its object is
compared with `__LINE__` fixed.

## The seams

A seam is a place where the application names something only NVIDIA's build
has. 1,138 NVIDIA-only names are in 83 of the application's 196 files,
67,074 lines, and most are inside files that stay NVIDIA's. What matters is
the four files both builds compile: `PipelineApp.cpp`, `configurator.cpp`,
`deepstream_app.cpp`, and `deepstream_dsfieldmask.cpp`, which builds the
stitcher, play tracker and cropper bins and, until
[unit 21](#unit-21-sinks-and-audio), built the audio bins.

**What is counted, and how.** Two different things, in those four files,
with comments and strings left out.

*Calls an AMD side has to answer.* A call to a free function that only
NVIDIA's build defines: its header belongs to a target tagged
`nvidia-only`, or to a source only the NVIDIA application compiles. These
calls are the interface of a seam as it stands. They need no change in
NVIDIA's code. An AMD side is another definition of the same function.
There were 106 such calls to 60 functions when the plan was written, 26
more to ten functions of
`//src/libs/common:utils`, and one each into `//src/libs/camera` and
`scoreboard:source_segment_clock`, three libraries that were fenced and are
not NVIDIA's by nature. They build for both backends since
[unit 10](#unit-10-three-fenced-libraries), which also says what the ten
are: nine functions of the library and one of GStreamer's.

*Places to cut.* A place where a shared file reaches past an interface, so
that no AMD definition can stand behind it:

- a field of NVIDIA's source bin or sink bin: one `.name` or `->name` on
  `multi_src_bin`, `sink_bin`, `demux_sink_bin`, one of their `sub_bins[i]`,
  or a reference or pointer to one of the four types inside the function
  that declares it, a range-for variable and a vector's element included. A
  chain such as `multi_src_bin.sub_bins[i].fakesink` is two;
- a call on a class only NVIDIA's build has, through an object or static:
  the browser session and the INT8 sampler;
- an element made by a factory name only NVIDIA's build registers, NVIDIA's
  own or this repository's `hmgpupreviewsink`, `hmpreviewisolation` and
  `dsfieldmask`;
- a direct name: an X11 call, CUDA, TensorRT, the SDK's version, the
  broker, smart record, an SDK function the pin does not hold.

There were 322 when the plan was written:

| Kind of place | Places |
| --- | ---: |
| A field of the source bin, 77 through aliases, 7 of them writes | 121 |
| A field of the sink bin | 66 |
| A call on the browser session (48) or the INT8 sampler (4) | 52 |
| An X11 call | 22 |
| An element by a factory name only NVIDIA registers | 18 |
| CUDA, TensorRT or the SDK's version | 18 |
| The broker or smart record | 17 |
| An SDK function the pin does not hold | 8 |

**The count is a floor.** The search does not see a field reached through
a third type, a reference handed to a function in another file, or an
answer that differs with no NVIDIA name on it. The design lets a unit of
AMD-only code add no line to the four files, because NVIDIA's deliverables
have to stay hash-equal. So each place the search missed is one more cut
under the application gate, and one met after unit 21 is a twelfth unit.
Two such places are in sight now and are put into the units they fit:

- *The audio bin*, a third type. `hmaudio_bin.bin` is read 13 times in
  three files. The mute command finds `hmaudio_render_sinkN_volume` inside
  it by name (`PipelineApp.cpp:6196-6226`), pacing looks there for the
  audio sink (`:715-717`), the seek takes it to READY (`:10731-10736`),
  the configurator seeks it (`configurator.cpp:9781-9843`) and the
  application links it to a sink (`deepstream_app.cpp:2503`). AMD has no
  audio bin: each output reads its own track. Unit 21 put four of those
  five uses behind functions of the audio seam; the fifth, the link to a
  sink, stood in text that no compiler read.
- *The backend's name.* `main` answers `--benchmark-backend` with "nvidia"
  before it does anything else (`PipelineApp.cpp:11062-11064`), and
  `scripts/benchmark_stitching.py` checks the answer. Unit 11 put it
  behind `BackendName`, a function beside the start-up's call.

Choice 7 keeps the six places where the two applications differ on purpose,
and five of them were decided in the shared code. Each gets a place in
a cut unit, [listed with the choice](#the-ten-choices-and-how-they-were-made):
three in unit 11, which are functions of `ApplicationStartup.h` since that
unit, one in unit 16 and one in unit 19. They add no unit.

What would raise the count: another struct the shared code reads into as it
reads into the audio bin, another answer `main` gives by itself, and a
behaviour that only a run on AMD shows.

Not counted as places:

- 14 memory names and 11 uses of the converter's macro. `memory:NVMM` and
  `nvbuf-memory-type` keep their spelling on AMD, as Decision 1 of the
  design has it, and the macro resolves through `runtime.video_converter`.
- 4 factory names that are words in a message: the mux's at
  `PipelineApp.cpp:1101`, the converter's at `configurator.cpp:559`,
  `:563` and `deepstream_app.cpp:2120`.
- The structs the application holds by value: `AppCtx`, `NvDsPipeline` and
  `NvDsConfig`. `PipelineApp.cpp` names members of `AppCtx` 599 times and
  `deepstream_app.cpp` 345 times. The structs compile for AMD once units 3
  and 9 are in, unit 10 being built, and the AMD sides fill them.
- The small bins inside them. The detector's and the tracker's are a `bin`
  and an element handle, and an AMD builder fills the same struct. The
  source bin and the sink bin are not like that: their members are NVIDIA's
  topology, which is why their fields are counted.
- Member calls on portable classes. `PipelineApp.cpp` calls 7 methods of
  `WebRotationTransaction` 17 times. Its target carries no NVIDIA-only tag
  and depends on portable libraries, so it builds for AMD as it is.

The table is the plan as it stood on December 25, 2026, with units 1 to 7
and 10 built. A later unit does not bring it up to date: "today" in it is
the day the plan was written, from the code at `a565d5625`,
[What is built](#what-is-built) says which units are built since, and a
built cut's section says what its seam became.

| Seam | NVIDIA's side | Calls an AMD side answers | Places to cut, and the unit | On AMD today | Missing on AMD |
| --- | --- | --- | --- | --- | --- |
| 1. Sources: playlists, the pair barrier, pause accounting, seek, bounded runs | `deepstream_source_bin.cpp`, 5,694 lines | 56 calls to 25 of the 35 functions `deepstream_sources.h` declares | 121 fields: 40 in creation, bounds, progress and the configurator (18), 21 in the seek (19), 18 in the bus handlers and teardown (20), 26 in the preview's taps (17), 9 of `nvmultiurisrcbin` (13), 7 in the audio builder (21) | `VaStereoGraphSource`, `VaStereoSourceBin`, `VaStereoSourcePump`, `VaStereoVideo`, `VaVideoPlaylist`, `VaVideoReader`: 1,811 lines | A thread that drives the pump. Answers to the 25 functions: the three pause reasons, the frame limit's state, initial offsets. The six steps of the replacement at a seek |
| 2. Audio branches | `create_hmaudio_bin` and the branch builders, lines 154 to 660 and 1549 to 1774 of `deepstream_dsfieldmask.cpp`; the audio pads of the source bin | None today: `create_hmaudio_bin`, called once, is in a shared file | The builders move to NVIDIA's side, and the audio bin's 13 reads go behind functions (21) | `media/AudioPlaylist`, `Mp4AudioReader`, `AudioCoverage.h`, `ProgramAudioConfig`: 717 lines. Each bridge reads its own track | An independent file or ALSA input, routing, network audio |
| 3. Sinks and encoders | `deepstream_sink_bin.cpp`, 2,446 lines; `EncoderDimensions`, `ArchiveWatermark`, `WebRtcSignaling` | 16 calls to 11 functions | 66 fields: 46 in creation, pacing and teardown (21), 16 in the preview and windows (17), 4 at the broker's sink (13). The encoder probe at `configurator.cpp:7419` (15) | `ProgramHandoffSink`, `VaProgramBridge`, `VaProgramSink`, `VaSinkConversion`, `VaStitchedArchiveBranch`, `ProgramFileOutput`, `ProgramArchiveConfig`, `EncodedColorimetry`: 4,660 lines | `create_sink_bin` over them. The end of a stream and a pause carried from the application's pipeline to each output's own. A codec answer for `configure_archive_codecs`. Network sinks |
| 4. Model preparation | `TensorRtModelCache.cpp`, `DetectorPreprocessingCheck.cpp`, the BF16 builder, `Int8FrameSampler.cpp` | 3 calls to 2 functions of the model cache, 1 to the preprocessing check | 4 calls on the sampler, 2 of them static, and 2 names (16) | `gpu/migraphx/MigraphxCache`, `MigraphxSession`, `ProgramDetectorSettings`, `HipDetector`: 1,102 lines | BF16 and INT8, and INT8 sampling |
| 5. Preview, windows and start-up | `HmGpuPreview.cpp`, 2,637 lines; `configure_source_preview_sinks`, 630 lines of `PipelineApp.cpp`; `XWindow.cpp`; the start-up of `PipelineApp.cpp:866-1163`; `WebPreviewSession.cpp` | 24 calls to 15 functions | 22 X11 calls and 12 elements with the fields above (17). 48 calls on the browser session: 47 to 22 methods and the static `Prepare` (14). Start-up, 298 lines, and the backend's name (11) | `VaProgramSink`'s preview, the bridge's Stitched and camera previews, `PreviewFrameCapture`, `VaOffscreenDisplay`, `gpu/AmdRuntime`. `PreviewRouteOwner`, `PreviewRouteGraph` and `SelectedPreviewStream` are portable already | The browser's session, target and overlay painter |
| 6. Detector, mask and tracker | `deepstream_primary_gie_bin.cpp`, `deepstream_tracker_bin.cpp`, `TiledInference.cpp`, `gstdsfieldmask.cpp` | 1 call to each of the two bin builders | The mask element's name (15). The tracker's two pad events at `PipelineApp.cpp:10847` are pinned and stay | `hminfer`, `hmtracker`, `hmfieldmask` with its played-mask reader, `NativeTracker`: 1,267 lines | The three bin builders over them. Appearance reassociation |
| 7. Batching | The mux choice in the start-up; the demux at `deepstream_app.cpp:2304` and `:2417` | None: `set_streammux_properties` is shared after unit 5 | The demux's name twice (15); the mux's choice is a call in the start-up (11) | `hstreamlosslessmux` and `hstreambatchdemux` from the pin | The deadline mode, for live inputs |
| 8. The converter and memory names | `NVDS_ELEM_VIDEO_CONV`, `nvbuf-memory-type`, `memory:NVMM` | None | None in the four files: 25 names that stay. The converter's default is decided in `deepstream_video_converter.cpp` (15) | `dsxvideoconvert` on HIP takes the same names | Nothing |
| 9. Sample features outside the product: OSD, tiler, dewarper, analytics, secondary inference, broker, cloud messages, smart record, `nvmultiurisrcbin` | Twelve sources, `deepstream_c2d_msg.cpp` among them | 12 calls to bin builders that are shared after unit 5 | 39: broker and smart record 17, the custom messages 8, `nvmultiurisrcbin` 9, the broker's sink 4, the converter of messages 1 (13) | Nothing | Nothing. Refused by name |
| 10. Version and device identity | `nvds_version_print`, CUDA device queries, `common:tensorrt_gpu_identity` | 4 calls to 4 functions, `CudaGpuTotalMemoryBytes` at `configurator.cpp:4834` among them | 16 names in `PipelineApp.cpp`, and its two includes of `cuda_runtime_api.h` (12) | `common/GpuMemoryProfile` on HIP | A `--version` answer |
| 11. Calibration staging and the player scan | `DeepStreamPlayerFrameScan.cpp`; the rest is the application's own stage flow | `PlayerFrameScanGraph`, which is a seam already | None found | A second staging: `AmdCalibrationGraph`, `AmdStitchedPlayback`, `AmdPlayerScanGraph`, `Calibrate` in the launcher | Nothing but the application's stages running |
| 12. Player analytics | `hmplayeranalytics` and its TensorRT runtime; `CreatePlayerAnalytics` makes the element | None: the bin's code is portable | The element's name, in `PlayerAnalyticsBin.cpp:63` (15) | A standalone appearance candidate. Nothing in a graph | Everything: milestone 10 |

The design named the first six. Seven to twelve are what the count found.

**The seek, the bus handlers and teardown.** For every place that is not
behind an interface there are two ways. One is to cut: the shared code asks
through a function, NVIDIA's side is today's code moved, and AMD's is its
own. The other is to leave the shared code and build an AMD source that
imitates NVIDIA's bin: its `bin`, a `tee` and a `fakesink` for each camera,
its audio tee, its flags. For the source bin and the sink bin this plan
cuts.

- *The seek.* `seek_runtime_sources`, `PipelineApp.cpp:10651-10876`,
  replaces the source bin under a graph that stays paused. An imitation
  would have to be a bin the application can remove and add, with NVIDIA's
  pads, around a stereo reader that has one owner and replaces itself in
  `VaStereoGraphSource::Seek`. So the replacement is cut. It is split, not
  moved whole: [the split](#the-seek-split) is below.
- *The bus handlers and teardown.* `bus_callback` finds which source bin
  posted an error and restarts an RTSP source, and `destroy_pipeline` walks
  the sub-bins: 18 fields, two of them written. None of that means anything
  for a stereo reader. It moves behind two functions of the seam, one that
  takes a bus message and one that tears down. The cost is unit 20, and it
  is small.

#### The seek, split

`seek_runtime_sources` is a private member of the application. When the
plan was written it used ten of the application's private data members and
three of its member functions, and its 226 lines were two things that
alternated.

By the plan's count 125 lines were surgery on NVIDIA's bin, in six runs;
[unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission) moved 105 of them and
says what the other 20 were:

| Step | Lines | What it does |
| --- | --- | --- |
| 1. What the sources feed | `:10653-10703`, 51 | Walks the bin's source pads, leaves out the browser's bridges, and records each pad's name, its peer and whether it is a camera's audio. Refuses when there is none, or one it does not know |
| 2. Stop | `:10712-10718`, 7 | Starts a flush at each peer, cancels the pair barrier, takes the sources to NULL |
| 3. Unlink | `:10737-10743`, 7 | Unlinks each pad from its peer |
| 4. Remove | `:10751-10754`, 4 | Takes the bin out of the pipeline and releases the playlists' generation state |
| 5. Create and link | `:10772-10825`, 54 | Makes the bin from the configuration, adds it, sets the mux, fences its callbacks, makes the audio pads again, links each pad to its peer and ends the flush with `hstream-preserve-playtracker` |
| 6. Start | `:10869-10870`, 2 | Brings the new sources to the pipeline's state |

Three test hooks sat inside the fifth run. One exercises the playlist's
callback fence and is the source's own, 8 lines. The other two, 7 lines,
inject a failure and a delay. They go with the run, or the step is cut in
three around them and the surgery is 118 lines;
[unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission)
chose the second.

The other 101 lines are the application's orchestration, around and between
the runs:

- the start stamp, two test hooks and the three `HSTREAM_SEEK_PHASE`
  records;
- pacing cancelled (`:10710`);
- the browser session detached and attached again (`:10719-10725`,
  `:10858-10865`);
- the audio branches taken to READY (`:10731-10736`);
- the preview's source routes forgotten and attached again
  (`:10744-10750`, `:10853`);
- the bus flushed (`:10758-10761`), the playback offset and the timing
  reset (`:10766-10770`);
- positioning through the configurator (`:10829-10830`) and the arming of
  the initial seeks (`:10835`);
- the detector's recovery (`:10840`) and the tracker's reset
  (`:10845-10851`), which are seam 6's operations;
- the play tracker's seed (`:10852`) and the start time (`:10868`).

Moved whole to NVIDIA's side, the function would leave AMD to write those
101 lines a second time, and the two seeks would drift, which is what one
application is meant to end. So:

- **The surgery is the seam's operation.** The six runs become six steps
  of one operation of the sources seam, free functions over the bin in an
  NVIDIA-only source. They share the record step 1 makes. Of the
  application's private state they use only the browser session's test for
  its bridges at `:10670`, which they are given.
- **The orchestration stays shared.** It remains the application's member
  and calls the steps in today's order. The order matters to the lines
  between them: the browser's bridges are retired after the stop and before
  the unlink, the preview forgets its routes before the bin goes, and the
  scoreboard's clock is positioned after the flush has ended and before the
  new sources start. A unit that merges two steps says why the lines between
  them commute.
- `stop_sources_for_seek`, `deepstream_app.cpp:2946-2954`, splits the same
  way. Its pause of the pipeline stays shared, and the bin's NULL goes with
  step 2.
- Of the 21 fields unit 19 has, 16 go with the surgery. 5 become calls:
  four flags in `seek_runtime_impl` and `try_complete_runtime_seek`, and the
  count of sources that the tracker's reset reads at `:10846`.

The cost was
[unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission).
The surgery of the most delicate path NVIDIA has left `PipelineApp.cpp` in
eight pieces and `deepstream_app.cpp` in one, as nine functions, under the
application gate, with a seek in the session comparison and on hardware.

On AMD the shared orchestration then runs as it is, and unit 29 supplies:

- **The six steps over `VaStereoGraphSource`.** The AMD source stays in
  the graph, so steps 1, 3 and 4 have nothing to do. Step 2 flushes the
  source's peer and wakes the pump with `Interrupt`. Step 5 is
  `VaStereoGraphSource::Seek` at the target, and ends the flush with the
  same field. Step 6 lets the pump run. The application calls the steps
  from its seek worker, the thread started at `PipelineApp.cpp:7993`, and
  the reader has one owning thread (`VaStereoGraphSource.h:10-12`): each
  step hands its work to that thread and waits for it.
- **Answers to the calls the orchestration still makes:** the fences of the
  main-context callbacks, `arm_uri_playlist_initial_seeks`, and the
  positioning calls under `prepare_initial_pipeline_position`.
- **Outputs that follow the pipeline to PAUSED and back.** The seek pauses
  the application's pipeline (`deepstream_app.cpp:2949`), and each AMD
  output runs a pipeline of its own.
- **The first pair of the new position, with a PTS that starts at zero.**
  The application completes a seek on that frame.

Two things need nothing new. The tracker's reset is the two events the
launcher already sends `hmtracker` (`StreamingProgram.cpp:1553-1556`). The
play tracker's seed is the application's own, which the launcher's
`RecordedSeekCamera` repeats.

The application has a second seek, the whole pipeline made again, which it
takes for a browser preview with no source seek pending, for legacy source
windows, for `nvmultiurisrcbin` and for audio that is not the sources' own
(`:10886-10896`). It is the application's destroy and create, and unit 29
does not gate it.

The interface of each seam, as the plan stood on December 25, 2026. A cut
that is built says in its own section what its seam's interface became, and
this list is not brought up to date:

1. `create_multi_source_bin` and the functions of `deepstream_sources.h`,
   with `NvDsSrcParentBin` as a handle, and what units 18 to 20 add: a
   function for each flag and count the application reads, the six steps
   of the replacement at a seek, a bus message, teardown.
2. `create_hmaudio_bin`, and what unit 21 adds for the audio bin: mute,
   the audio sink for pacing, the reset at a seek, the position at a start
   and the link to a sink. On AMD the builder puts nothing in the graph and
   tells the sinks which camera's track to read.
3. `create_sink_bin`, `create_demux_sink_bin`, `destroy_sink_bin`, the render
   and normal-speed setters, a codec query for the configurator, and what
   unit 21 adds for the 46 fields: the sink element of a branch, its tee,
   whether a branch exists.
4. One call that prepares the launch's models and returns what the
   detector's bin needs, and a sampler behind an abstract class.
5. A builder that takes the route owner and returns `PreviewRouteGraph` taps,
   the per-sink operations `HmGpuPreview.h` declares, one call before
   GStreamer starts, which also names the backend, and the browser session
   behind an abstract class with its 22 methods, a factory in place of the
   static `Prepare`, and no CUDA type in its header.
6. `create_primary_gie_bin`, `create_dsfieldmask_bin`, `create_tracking_bin`,
   and two operations at a seek: the detector's flush recovery and the
   tracker's stream reset.
7. The factory table.
8. The factory table. The names keep NVIDIA's spelling on AMD.
9. Hooks that an NVIDIA-only source registers. AMD registers none.
10. Four answers: the version text, the device's name, its memory, the path
    of an engine for it.
11. `PlayerFrameScanGraph` as it is.
12. `CreatePlayerAnalytics` as it is, over the factory table.

### What becomes of the AMD launcher

**Becomes a seam's AMD side.** The owners under the launcher: the stereo
source and its readers, the audio playlist, the handoff sink, the bridge and
the sink, the model cache and the detector, the three elements, the runtime
selection and the frame capture. About 10,700 lines. They keep what they do.

**Duplicates the NVIDIA application and goes away.**

| Part | Lines | What the application has for it |
| --- | ---: | --- |
| `AmdPipelineApp.cpp`, less its clean | 2,651 | `main` and the run of `PipelineApp.cpp` |
| `StreamingProgram.*`: graph assembly and `Render`, a loop of 1,824 lines | 2,780 | `create_pipeline`, `create_common_elements` and the bin builders; the main loop, the commands, pause and seek |
| The `Program*Config` resolvers, the admission table, the runner choice | 2,729 | `configurator.cpp` and the YAML parsers |
| Runtime control: `ProgramRuntimeControl`, `RuntimeProperties`, `PipelineInspector`, `OutputEpochs`, `LiveRotationEpoch`, `ScoreboardSelectionWatch`, `RecordedSeekCamera`, the progress screen's feed | 2,141 | The runtime commands of `PipelineApp.cpp`, lines 5543 to 7663, 2,121 lines; its seek, whose two largest functions are 506 lines; `handle_element_message` |
| Calibration: `AmdCalibrationGraph`, `AmdStitchedPlayback`, `AmdPlayerScanGraph`, `AmdPlayerFrameScan`, the generation and rotation rules | 2,630 | The application's stages, restart and scan |
| The default runner: `AmdProgramGraph`, `AmdProgramProcessor`, the stitch and crop stages of `AmdVideoStages` | 1,389 | The graph |

That is 14,320 lines. An earlier count had 16,059. It held a test of 272
lines, and five things that do not go with the launcher, 1,467 lines:

- `gst-amd-program/ProgramElement.*`, 337 lines, is the shell of `hmrinkmap`
  on both backends.
- `AmdDetector` in `AmdVideoStages`, about 216 lines, is what `hminfer`
  runs.
- `LiveRotationDesk.cpp`, 187 lines, is a test's stand-in for the desktop,
  and unit 30's rotation cases need it.
- `AmdPipelineOptions.*`, 606 lines, is linked by two desktop tests that
  build for both backends, and the clean reads its command line through it.
- `CleanStitching`, 121 lines at `AmdPipelineApp.cpp:756-876`, is AMD's
  clean that starts no runtime. It is kept (choice 7) and becomes the AMD
  side of the start-up call.

Rules in the retired code that NVIDIA's code does not have move into the
shared code or into an AMD side, not into a third place. The rules of a
rotation during Play in `OutputEpochs` and `LiveRotationEpoch` are the
clearest case: unit 30 says which the application's own transaction already
makes.

**Has no NVIDIA counterpart.**

- `runtime.amd.*` settings and the three VA import modes.
- `HSTREAM_AMD_PROGRAM_RUNNER`, `hstream-cli-streaming` and the
  `HSTREAM_AMD_RUNNER` record, which go with the launcher.
- The records `HSTREAM_AMD_FRAME` and `HSTREAM_AMD_COMPLETE`. Six AMD test
  scripts under `src/apps/hstream-cli` read them on 103 lines, 42 of those
  in the lifecycle harness that stays, and three desktop test sources on
  11. The readers do not change. The one application prints the records on
  AMD from unit 24, where its first graph runs: its sink side prints the
  first for each pair every output has taken, and the second when it is
  torn down after the end of a stream.
- `--benchmark-stitching` and its loop, `AmdPipelineApp.cpp:563-708`, which
  `scripts/benchmark_stitching.py` starts. NVIDIA's benchmark is a graph the
  application builds; unit 31 gives AMD that one.
- A pause that settles at a pair boundary and answers when the output
  clocks have stopped. The application's `process-pause`,
  `PipelineApp.cpp:7446-7490`, pauses a pipeline only when playback is
  paced or a paused layout frame was asked for, and otherwise only answers.
- The standalone `--clean` that selects no runtime. It is kept, behind the
  start-up call (choice 7).
- The command word `@quit`. The application's is `q`, which the launcher
  takes as well (`ProgramRuntimeControl.cpp:105`). Four AMD test scripts
  send `@quit` on 43 lines, 15 of them in the lifecycle harness. Unit 24
  changes them to `q`. No command is added to the shared application.
- `HSTREAM_AMD_PREVIEW_OFFSCREEN`.
- The rule that a paced picture is given the audio that covers it.
- The refusal of a rotation NVIDIA cannot name.

Each is kept as an AMD side's behaviour or dropped, in the unit that reaches
it. `HSTREAM_SEEK_TRACKER` is not on this list: the application prints the
same three forms at `PipelineApp.cpp:10631-10645`.

**What is written.** The plan sizes above say what is kept and retired.
What is new on AMD:

- At unit 22, stand-ins that refuse by name: 60 functions, the browser
  session's 22 methods and its factory, and the sampler.
- Then the sides themselves: 25 source functions over the stereo source and
  a thread for it; 11 sink functions over the bridge; 15 preview functions;
  the four identity answers; model preparation.
- The translation from NVIDIA's configuration structs, which the parsers
  fill on both backends: `NvDsSourceConfig` has 62 members,
  `NvDsGieConfig` 43, `NvDsSinkEncoderConfig` 34, `NvDsStreammuxConfig` 24,
  `NvDsTrackerConfig` 18.

## The order

34 units to the retirement of the AMD launcher. Each is one pull request and
leaves both backends shipping what they ship. Eleven of them, 11 to 21,
change NVIDIA's code and take the application gate. Eleven is a floor.
The table is the plan as it stood on December 25, 2026, with units 1 to 7
and 10 built, and a later unit does not bring its row up to date:
[What is built](#what-is-built) says which units are built, and a built
unit's own section below says what it did and where its row was wrong.

| Unit | What it changes | Measure that NVIDIA is unchanged | AMD gate | Unblocks |
| --- | --- | --- | --- | --- |
| 1. Manifest and tools | The two manifest lines, the check, `scripts/application_residue.py`, the test's data | Deliverables hash-equal | The pin's three tests and the ROCm set on `rocky` | 2 to 7 |
| 2. Replace the thirteen, and the version header | 14 files, 14 manifest lines, their labels in `APPLICATION_FILES`. No residue to list | Headers: deliverables hash-equal. Sources: each object equal by `cmp` with `__LINE__` fixed. The version header: `--version` says 9.2.0 | The ROCm set | 3 |
| 3. Rebuild the model's headers | 15 tagged headers, `deepstream_sources.h`, `deepstream_dsfieldmask.h`. The description lists the residue: by this document's tables 12 lines in seven headers and 111 in `deepstream_dsfieldmask.h` | Deliverables hash-equal | The ROCm set; the licence check passes a ROCm target that names the 17 | 4 to 6, 9 |
| 4. Rebuild the parsers | 13 tagged and 3 untagged YAML parsers, the two key-file parsers, the application's YAML parser: 19 files. The description lists the residue: by this document's tables 6 lines in two files | Each object equal with `__LINE__` fixed | The ROCm set | 9 |
| 5. Rebuild the helpers and small bins | `deepstream_common.cpp`, `deepstream_perf.cpp`, `deepstream_streammux.cpp`, eight sample bins, the detector's and tracker's bins; `WebRtcSignaling.cpp` loses the tag: 14 files. The description lists the residue: by this document's tables 42 lines in six files and the 108 of `WebRtcSignaling.cpp` | The same | The ROCm set | 9 |
| 6. The three application sources | `deepstream_app.cpp`, `PipelineApp.cpp`, `deepstream_dsfieldmask.cpp`: notices and records. The description lists the residue: by this document's tables 296 lines, 290 of them in `deepstream_dsfieldmask.cpp` | The same | The ROCm set | 22 |
| 7. The structural files | Two YAML files rebuilt; `TAGGED_ALLOWED` loses its entry; the Makefile goes. The description lists the residue: by this document's table the 4 lines of `ds_hockey_app_config.yaml` | The configurator comparison of `docs/reference-run.md` equal; the packaged tree equal but for the two files' comments | The 12 targets that name the file build; the licence check has no exception | 33 |
| 8. The session comparison | A tool that records a scripted NVIDIA session and compares two in a normal form | Deliverables hash-equal. Base against base compares equal | None | 11 to 21 |
| 9. Split `deepstream_apps_common` | One NVIDIA-only target of 40 sources becomes the model, the parsers, the shared bins and NVIDIA's sides. Four more NVIDIA-only targets get a target for their header: `encoder_dimensions`, `detector_preprocessing_check`, `bf16_engine`, `hm_gpu_preview` | Deliverables hash-equal, or equal by symbol with the plugin gate if link order moved | The ROCm set builds the first three and the four headers | 22 |
| 10. Three fenced libraries | `//src/libs/common:utils`, `scoreboard:source_segment_clock` and `//src/libs/camera` build for both: 28 calls from the four files | BUILD only, but for an include `TempFile.h` lacked: every output of an NVIDIA build hash-equal but that header's own link | The ROCm set builds them; with units 3 and 9, a ROCm target that includes `deepstream_app.h` compiles | 22 |
| 11. Start-up | `PipelineApp.cpp:866-1163`, 298 lines with the six-artifact check and the mux choice, move behind one call. So does the backend's name, which `main` gives for `--benchmark-backend` at `:11062-11064`. Three differences are kept here: the call is given the command line and may finish a launch, for AMD's cleans; it says which form a time limit takes, whole seconds or AMD's `SECONDS` or `HH:MM:SS`; and it says whether a command ends at its byte or at its line | The application gate, with a bounded run, `q`, `p` and `r` at the byte, and a clean in the session | None | 22 |
| 12. Version and device identity | 16 names, two CUDA includes and 4 calls, `configurator.cpp:4834` among them. The four functions' header, `TensorRtGpuIdentity.h`, gets a target a ROCm build can name: `TensorRtModelCache.h` includes it until unit 16 | The application gate | None | 22 |
| 13. Sample features | 39 places: the broker, cloud messages, smart record, the custom messages and `nvmultiurisrcbin` leave the shared files for an NVIDIA-only source | The application gate | None | 22 |
| 14. The browser session | 48 calls go through an abstract class and a factory: 47 to 22 methods, and the static `Prepare`. No CUDA type is left in `PipelineApp.h` | The application gate, with a browser preview in the session | None | 22 |
| 15. The factory table | 5 names in the four files: the demux twice, the mask element, the encoder probe and the 3D sink. Outside them, the converter's default in `deepstream_video_converter.cpp` and the analytics element's name in `PlayerAnalyticsBin.cpp` | The application gate | None | 24, 25 |
| 16. Model preparation and the sampler | The preparation calls become one; the sampler goes behind an abstract class and a factory: 6 places. One difference is kept here: the low-memory profile asks model preparation which detector precision it takes, `configurator.cpp:4939-4948` | The application gate, with the low-memory profile | None | 23, 25 |
| 17. Windows and preview sinks | 76 places: 22 X11 calls, 12 elements, 42 fields; `configure_source_preview_sinks` and the stitcher's preview sink move behind a builder that returns route taps | The application gate, with a preview route switch in the session | None | 28 |
| 18. Sources: flags, counts and elements | 40 fields in creation, bounds, progress and the configurator become calls | The application gate | None | 24 |
| 19. The seek: the replacement of the sources, and admission | `seek_runtime_sources` is split. 125 of its 226 lines, the surgery on the bin, become six steps of one operation of the sources seam on NVIDIA's side, with 16 fields. The other 101 stay the application's and call the steps in today's order. 5 fields become calls. One difference is kept here: which sinks a seek may run under, the test at `PipelineApp.cpp:7666-7674`, becomes a call of the sinks seam. Every other answer of the seek stays the application's own, shared | The application gate, with a seek in the session and on hardware | None | 29 |
| 20. Sources: errors and teardown | 18 fields in the bus handlers, teardown, the model pause and recreation become two calls | The application gate, with a source error in the session | None | 24 |
| 21. Sinks and audio | 46 sink fields become calls; the audio branch builders, about 730 lines, move to NVIDIA's side with their 7 source fields; the audio bin's 13 reads go behind five functions of the audio seam | The application gate, with the mute command in the session | None | 24, 26 |
| 22. The application links for AMD | `hstream-cli-one`, AMD-only and manual: the application's sources with AMD sides that refuse by name | Deliverables hash-equal, as for every unit from here | Builds on `rocky` with no NVIDIA SDK. `--version`, `--help`; each of the 58 options accepted or refused by name | 23 |
| 23. Configuration | The configurator runs on AMD to its resolved document. The cleans stay the launcher's `CleanStitching`, behind the start-up call | The same | The configurator comparison against NVIDIA's document for the reference game, every difference named; the launcher's clean cases | 24 |
| 24. Sources | The self-driving stereo source behind the source functions; a sink side for `FAKE`, because every processing instance adds a sink bin; the launcher's two records; the AMD test scripts send `q` where they sent `@quit` | The same | Stitched playback of a saved game into `FAKE` on both Radeons; bounded runs hold `ceil(length × rate)` pairs | 25 |
| 25. Detector, mask, tracker | The three bin builders and model preparation on AMD | The same | Program into `FAKE`; the 3,596 camera rectangles of the reference recording equal the launcher's | 26 |
| 26. Sinks and audio | `create_sink_bin` over the bridge for the other sinks; the four archives; publication; the audio seam's functions | The same | The archive comparison; `clip_length_test`; a managed run publishes; a first reading of the frame-rate floor | 27 |
| 27. Pause and commands | Pause accounting on AMD; the application's command handlers | The same | The lifecycle list's pause, property, tone and progress cases | 28 |
| 28. Preview | `RENDER`, the desktop's channels, the layers, the capture, normal speed with sound | The same | The preview cases | 29 |
| 29. Seek | The six steps of the replacement over `VaStereoGraphSource::Seek`, handed to the reader's thread; answers to the fences, the arming and the positioning the shared seek calls; outputs that follow the pipeline to PAUSED and back; the first pair and its PTS. The AMD side admits a seek in any run that writes nothing, as the launcher does. Every other answer of the seek is the application's from here on: five that `seek_case` holds change, and the description lists each as a change of AMD behaviour | The same | The seek cases into `FAKE`, changed where they hold the launcher's own answers; the contracts' seek sequence; the desktop's seek check on both Radeons | 30 |
| 30. Calibration | The application's stages on AMD; rotation during Play; the scoreboard's selection | The same | The calibration lifecycle; the saved-view edits; the rotation and selection cases | 31 |
| 31. The rest of what the launcher has | Telemetry, the rink map, rink framing, the player scan, the stitching benchmark | The same | Both lifecycle lists whole against the one application | 32 |
| 32. Cutover | In a ROCm build `hstream-cli` is the one application | The same | Every row the launcher has. The desktop's cases. No slower than 5.284 fps on the reference run, within the card's memory | 33, 34 |
| 33. The AMD package | The package, its layout, `run.sh` | The NVIDIA package's tree equal | Installed: `--version`, a short run, a managed run that publishes; the scan for tagged files | |
| 34. Retire the AMD launcher | 14,320 lines, their tests and documents | The same | The ROCm set | Milestones 10 and 11 |

Two more units belong to later milestones and are not in the 34: player
analytics on AMD, which is milestone 10, and the browser session's AMD side,
which is milestone 11. Until the second, `--web-preview-run-id` is refused
by name on AMD.

The application gate is the design's plugin and application gate: the CUDA
suite, both NVIDIA memory profiles, the reference run's budget, the session
comparison, the Jetson cross-build, and a Jetson hardware run where a Jetson
path is touched. For those units the linked deliverables are also compared by
symbol, so that only the objects the unit names differ.

**No unit may make anything slower.** That is the owner's direction of
[December 25](#december-25-all-the-units-their-merging-and-performance),
and every unit's gate has it:

- Where a unit leaves NVIDIA's deliverables hash-equal to its base, or the
  objects it touched equal by `cmp`, that equality is the proof.
- Where a deliverable differs, the reference run (`scripts/reference_run.py`,
  [docs/reference-run.md](reference-run.md)) is measured at base and head
  on the RTX 4090 in both memory profiles, and on the Jetson where a Jetson
  path changed, and its `compare` has to hold.
- Where what an AMD build runs differs, the same on the RX 9060 XT and the
  Radeon 780M.
- A unit that touches start-up or calibration also compares their timelines
  (`scripts/calibration_timeline.py`,
  [docs/calibration-wall-time.md](calibration-wall-time.md)).
- At the cutover the one application is held to the launcher's own numbers
  on both Radeons: no slower, and no more memory. Unit 32's row has a floor
  of 5.284 fps; where the two differ, this rule is the stricter one, and it
  is the one that holds.

**What units 2 to 7 carry from the ten choices.** Each puts into its pull
request's description the residue lines of its own files, by file and line,
as the residue script prints them (choice 1). Choice 1 also had the owner
merge each unit himself. Since
[December 25](#december-25-all-the-units-their-merging-and-performance)
each unit's pull request is merged once its review rounds are complete; its
residue list stays in its description, where he can read it, and the
reading of choice 1 stays his to overrule at any unit. A line that an
earlier release has and 9.2 does not is tried
one at a time: it takes 9.2's text where there is one and the unit's
measure of NVIDIA stays equal, and otherwise stays and joins that list
(choice 2). A rebuilt file opens with its base's notice and is `Apache-2.0
AND GPL-3.0-or-later` (choice 3). By this document's tables, which are of
`a565d5625` against the tag's `src/` and by runs alone, the lists are: none
for unit 2; 12 lines and the 111 of `deepstream_dsfieldmask.h` for unit 3,
with 19 earlier-only lines; 6 for unit 4, with 8; 42 and the 108 of
`WebRtcSignaling.cpp` for unit 5, with 9; 296 for unit 6, with 36; and the
4 YAML lines for unit 7. That is the 356, the 111, the 108, the 4 and the
72. A unit lists what the script prints when the unit is made. As
[unit 1](#unit-1-the-manifest-and-the-tools) leaves the script, run with
`--upstream`, that is: none for unit 2; 12 lines and 119 of
`deepstream_dsfieldmask.h` for unit 3, with 11 earlier-only lines; 6 for
unit 4, with 5; 42 and the 108 of `WebRtcSignaling.cpp` for unit 5, with 9;
294 for unit 6, with 36; and for unit 7 the 4 lines of the first YAML file
and 15 of the second, beside this document's table, which has none for the
second. The script's measure does not see inside a string literal or a
comment, so a unit also gives the script's second list: the lines of its
files, and of statements of their first versions, strings and comments
kept, that no release has as text across line breaks and the first list
lacks ([unit 1b](#unit-1b-the-two-scripts-hardened)).

These units change two things in what NVIDIA runs, and no more. The
`--version` line reads 9.2.0 from unit 2. And the line numbers that sources
print in their error messages move, with a replaced text in unit 2 and with
a longer notice in units 4 to 6. The rule for the 72 lines adds nothing to
that.

**Eleven cuts, and why that is a floor.** An earlier count had seven. It saw
calls and direct names and the fields read straight off `multi_src_bin`. It
did not follow a reference to the source bin into the function that holds
it, which is where 77 of the 121 source fields are, and it did not see the
sink bin's fields, the browser session's methods or the start-up at all.
Eleven is what 322 places come to when each has a unit, with the audio bin
and the backend's name put into units 21 and 11. It is a floor and not a
count of what a build will find. No AMD build of the four files exists
before unit 22, and from then on a unit of AMD-only code may add no line to
them. So a place the search could not see, met then, is a twelfth cut under
the application gate before the AMD unit that met it can go on.

**What unit 22 needs.** This paragraph is the plan as it stood on December
25, 2026, with units 1 to 7 and 10 built: "done" and "not" in it are of that
day, and [What is built](#what-is-built) says which of the units it names
are built since. Units 1 to 14, all of them. The files, so that an
AMD build may name them. The split and the three libraries, so that what
the four files include builds for AMD. The libraries are done: until
[unit 10](#unit-10-three-fenced-libraries), `configurator.h` included
`pipeline_utils.h` from a target a ROCm build left out. The split is not:
without unit 9's four header targets `TensorRtModelCache.h` includes the
BF16 builder's header, and `PipelineApp.cpp` includes `HmGpuPreview.h`, from
targets a ROCm build leaves out. Start-up, because `main` runs it before it
reads an option and
returns 78 in a Bazel tree that lacks six of NVIDIA's artifacts. Identity
and the sample features, which take the CUDA calls and the SDK functions the
pin does not hold out of what AMD links; unit 12 also leaves
`TensorRtGpuIdentity.h` where a ROCm build can name it. The browser session,
whose header brings `cudaStream_t` into `PipelineApp.h`. Unit 8 is the
gate's tool for 11 to 14.

Units 15 to 21 can each wait for the AMD unit that needs it: 16 for 23, 15,
18, 20 and 21 for 24, 17 for 28 and 19 for 29. Unit 23 needs 16 because the
low-memory profile's precision first shows in the configurator's document.
Unit 24 needs 21 because the
first graph already has a sink bin: `create_processing_instance` makes one
and adds it at `deepstream_app.cpp:1579-1584`.

**The launcher's two records come at unit 24.** The gates of units 24 to 30
are cases of the lifecycle harness, and fifteen of its functions read
`HSTREAM_AMD_FRAME` or `HSTREAM_AMD_COMPLETE`: the Stitched case that gates
unit 24 among them, and the pause, runtime-control, preview, seek and
scoreboard-selection cases that gate units 27 to 30. So the AMD sink side
prints both from the first graph, and no gate waits for unit 31.

**Seek, its admission, and preview.** The application admits a seek only
when every enabled sink is a render sink, or the WebRTC sink of the
browser's private session: `runtime_seek_is_local_render_only`,
`PipelineApp.cpp:7664-7735`, and `reason=nonlocal-output-active` at `:7755`.
The launcher seeks in any run that writes nothing, and its three seek cases
run `--enable-sinks=FAKE`. The difference is kept (choice 7). The test of a
sink's type, nine lines at `:7666-7674`, became a call of the sinks seam
in unit 19. NVIDIA's side is those lines and admits what it admits today.
AMD's side also admits the discard sink. Unit 29 still follows unit 28: the
desktop's seek check, which is part of its gate, needs the preview.

Admission is the only answer of the seek that is kept. The launcher's seek
case, `seek_case` at `AmdProgramLifecycleTest.py:2994-3143`, holds five more
answers that the shared `seek_runtime_impl` gives otherwise, and no seam
reaches them. They are not purposes. They are two programs that answered a
question apart, which one application exists to end. So they are not kept:
from unit 29 on the seek on AMD gives the application's answers.

| A seek | The launcher today | The application, and AMD from unit 29 |
| --- | --- | --- |
| To a place past the run | Refused: `status=failed`, `reason=position-out-of-range` (`StreamingProgram.cpp:1484`) | Clamped into the run (`PipelineApp.cpp:7841-7842`, `:7866-7868`) |
| In a run that records telemetry | `failed`, `recording-telemetry` (`:1482`) | `rejected`, `telemetry-capture-active` (`:7790`) |
| To the recording's last pair | Lands on that pair | Stops a second short of the end, or two frames where a frame is longer than half a second (`:7847-7868`) |
| Under a time limit | The limit counts the pairs of every run of pairs between seeks | The run stops by its position (`:9999-10008`) |
| Queued before the first pair | Moves the run | `rejected`, `pipeline-not-playing` (`:7800`) |

Each is a change of AMD behaviour at the cutover. Unit 29's description
lists the five, for the owner to read, and the harness's
seek cases change where they hold the launcher's own answer, which is this
plan's rule for the launcher's tests. Two more of the launcher's words are
held outside `seek_case` and follow the same rule: `failed`,
`local-render-required` for a run that writes an archive (`:3908`, `:3959`
of the harness), where the application says `rejected`,
`nonlocal-output-active`; and `failed`, `scoreboard-selection` while the
selector is open (`:1439`), which unit 30 reads against the application.

The desktop already expects the application's words. `HStreamWindow` takes
any status but `ok` the same way: it ends the pending seek and writes the
status and the reason to its log as they came
(`HStreamWindow.cpp:14678-14696` at master `89bf94992`). The one reason it
names is `pipeline-recreate-timeout`, which is the application's. It offers
no seek in a run that asked for telemetry (`:14824-14828`), so neither pair
of words for a recording run reaches it from its own controls. Its test's
stand-in runner answers `rejected`, `nonlocal-output-active`.

**When the one application first runs on AMD.** At unit 22, and the first
thing is its option table and `--version`. The first graph is unit 24:
Stitched playback of a saved game into `FAKE`. The first Program picture is
unit 25 and the first archive unit 26.

**When the ROCm build's `hstream-cli` becomes it.** At unit 32, after the
gate. Until then `hstream-cli-one` is a separate ROCm target, as
`hstream-cli-streaming` is today.

### Unit 1: the manifest and the tools

Files: `third_party/deepstream/MANIFEST`, `third_party/deepstream/README.md`,
`third_party/deepstream/BUILD.bazel`, `scripts/sync_deepstream_sources.py`
and its test, `scripts/application_residue.py`, its test and the list of the
files it measures together, `scripts/application_files.txt`,
`scripts/BUILD.bazel`, `AGENTS.md`, and the documents that speak of the pin
or of this plan: this one, `docs/gpu-backend-parity-design.md`,
`docs/gpu-backend-element-contracts.md`,
`docs/gpu-backend-provenance-audit.md` and `docs/amd-gpu.md`. No source, no
notice.

1. The manifest's header says what `replaces` and `rebuilt` mean. No such
   line is added yet. It also says that the pin is the commit, and that
   upstream has moved the tag that named it.
2. `--check` reads them. For `replaces` it hashes the local file and reads
   its licence line. For `rebuilt` it requires that the local file opens,
   on its first byte, with a comment that states `Apache-2.0`, followed by a
   comment that names the upstream path by itself, and that the tag is
   nowhere in the file; unit 1b holds more of both comments. It refuses a
   local path under `third_party/`, a path named twice, and an upstream
   path the pinned commit does not have when `--compare` is given.
   `--compare` also holds a rebuilt file's first comment to its base's,
   byte for byte. The script and the manifest change together: the
   reader stops on a line it does not know, and both builds run it for the
   mux. Each of the six modes that read the manifest refuses a file that two
   lines name, the build's `--apply` and `--verify` among them.
3. `third_party/deepstream/BUILD.bazel` names the application's files the
   manifest holds in one list, `APPLICATION_FILES`, which its `pin` file
   group takes, since `--check` reads runfiles. `--check` holds the list and
   the lines to each other, so a line whose file the list does not name is
   refused in a checkout too. The check reads the list as text, from its
   one assignment, and Bazel reads a build file to its end, so the build
   file may do nothing with the name but add it to another list with `+`:
   `+=`, a method called on it, an item assigned, a second name or a
   function that is handed it are refused. That reading is for a message
   that names the file before a build, and it does not see what Bazel makes
   of the build file: a `load` after the assignment binds the name again,
   and a loaded macro named `filegroup` can leave labels out, and `--check`
   in a checkout passes on both. What holds a line's file to the build is
   `//scripts:deepstream_pin_test`, whose `--check` reads the files Bazel
   gave it and fails on a line whose file is not among them; under Bazel it
   failed on both and named each file. The build files of the three
   packages that hold the application's files, `src/apps/apps-common`,
   `src/apps/hstream-cli` and `configs`, do not change here: a unit that
   adds a line exports its file.
4. A line's file has to be the one of its name under the root that the
   manifest's own path ends in, both followed through every link. Where
   the manifest is not reached the same way, `--check`, `--compare`,
   `--installed` and `--upstream` refuse, and do not read, a file that is a
   link, in the tree or out of it, and a file under a directory that is a
   link. A tree that is reached through links as a whole passes, which
   is what lets a build's tree pass: the pin's test runs in one. The rule
   cannot tell that tree from another laid out so. With the manifest and
   every file a line names linked into one sub-tree of the checkout,
   `--check` and `--compare` pass; with `third_party/`,
   `src/apps/apps-common/` and `configs/` linked to a mirror outside, the
   modes that read read the mirror; and a pinned file under a directory of
   the pin that is a link is read where the link leads. As this unit left
   the script, `--upstream` wrote there too, and a file that is a link to
   itself ended the script in a traceback under Python 3.12: unit 1b
   refuses a refresh through any link, and names such a file. The
   build's two modes read past the lines and look at no such file. An
   upstream path has to be a regular file of the commit: `--upstream` and
   `--compare` refuse a link there, and a directory. A checkout is held to
   the pinned commit and not to its tag, which upstream has moved: no mode
   looks at where a checkout's `v9.2.0` points, or whether it has one, and
   a checkout that does not have the commit is refused. That holds while
   the manifest's `commit` is the commit's full id: as this unit left the
   script it took whatever revision a checkout resolves there, a tag's
   name too, and unit 1b refuses a manifest that names the commit any
   other way. The residue script reads the commit the same way.
5. `--upstream` rewrites a `replaces` file from the checkout and the hash of
   a `rebuilt` base. It writes all it has to write or nothing, as far as a
   file system allows. It reads everything first and leaves a file that has
   its bytes already as it is. It looks at every other target before it
   writes: a link, a file that cannot be written or a directory nothing can
   be written in stops it there. Then it writes each new text to a file
   beside its target, and renames them into place only when all are
   written, the manifest last. What it cannot promise is a rename that
   fails after another succeeded: the files in place stay, and the manifest
   is still the old one. Where the rename alone fails, the script removes
   what it wrote beside the files not yet in place and says how many are in
   place, and `--check` names the files that differ from the manifest.
   Where the directory has lost its write bit, that removal fails too. As
   this unit left the script that was not caught: a Python traceback and
   no count. Since unit 1b the script gives the count and names the files
   it could not remove, which stay beside their targets as
   `.NAME.upstream-PID`, with which `--check` and a second `--upstream`
   exit 1 until they are removed by hand. `--installed`
   compares the `replaces` files with an SDK of the pinned version and no
   base.
6. `scripts/application_residue.py --upstream CHECKOUT --earlier DIR...
   --history COMMIT [FILE...]` prints, for each file, its base at the pinned
   commit, the two shares, the five line counts of this document and the
   line ranges of every column outside the base, with the lines only the
   upper bound counts. `--history` is a commit that holds the pull request's
   commits (choice 10). A fresh clone takes the tag
   `history/pre-squash-pull-2` with every other. A clone made before
   December 24, 2026 needs `git fetch origin tag history/pre-squash-pull-2`,
   which brings `0e383deeb` under that name. The script's help says so,
   takes the tag as its default, and refuses a history whose last tree is
   not the squash's. A file created on master, as `WebRtcSignaling.cpp` was,
   is measured from the commit that created it there, less what that commit
   carried in from another measured file, as that file stood just before
   under the name it had then. The script follows renames as this document
   does, the seventeen moves of `38b0229d8` included, takes a copy as a
   file's beginning, and imports the report's tokenizer, so the two cannot
   disagree. `--upstream` reads every source and configuration file of the
   pinned commit, and `--sdk-sources DIRECTORY` measures against sources in
   a directory. Its test runs it on a small repository with four made-up
   releases, a squash and the branch behind it.
7. The script counts four things that this document's tables do not, or
   count otherwise:
   - **The whole line.** Runs do not tell a short line by itself: a line a
     later commit wrote beside it makes a line of the first version look
     like a later commit's. So a line the runs give to a later commit is
     looked at whole where it still stands as the file's first version had
     it, which an alignment of the two versions' code lines says. It is
     counted as its base's when the base has that whole line, as text
     elsewhere in 9.2 or of an earlier release when one of those has it,
     and otherwise as the first commit's. The output lists each such line
     with what it was counted as. A line of the first version that has
     moved is not counted this way: a line as short as `}` is a line of
     every file. Where it is a line of no release it goes to the upper
     bound.
   - **Configuration files.** A `.yaml`, `.yml` or `.txt` file is measured
     by the line, as the two config files of [The files](#the-files) were,
     against the configuration files of the commit, of the releases and of
     the history. A file of any other kind is refused by name.
   - **The files measured together.** A file's first-commit lines can be in
     another measured file's first version, so its count depends on the
     files measured with it: by themselves the three files of unit 6 give
     278 first-commit lines with `--upstream`, and 294 with the others. So
     every run measures the files `scripts/application_files.txt` lists,
     the 70 of this document and the two config files, with the one source
     unit 12 added to the list since, and any other file named beside them.
     It prints the files named, or all of them, and says
     how many it measured together. A unit that renames or removes a listed
     file changes the list in the same commit.
   - **The edges of the history.** A commit that deletes one file and adds
     one of the same name and kind moved it if at least half of what the
     added file holds is the deleted file's: the seventeen of `38b0229d8`
     keep 92% or more, and two replacements in the history that keep 8% and
     22% are new files. A file that was removed and added again begins
     where it was added last. A file made as a copy begins there, and gives
     no other file a first version. A first version that git cannot give
     stops the script: none is taken for empty. A name that git would quote
     is read as it is.
8. The test of the sync script gains a case for each refusal.

Checks: `//scripts:deepstream_pin_test`,
`//scripts:sync_deepstream_sources_test`, the residue script's test, on a
CUDA host, on `rocky` and in the Jetson configuration.

**The script beside this document's tables.** By runs alone, as the script
was when this unit was first proposed, it reproduced the tables when it was
given what they were measured against, the tag's `src/` as a directory and
the 70 files as they were at `a565d5625`: every cell but one share, which
the tables round twice (`A/deepstream_secondary_preprocess.h`, 93%), and
but for the remark it makes on a base too thin for a row of the report,
which it makes of the base of `A/deepstream_audio_classifier.h` and the
table does not. With the whole line counted too, and the same inputs, 71
of the 731 cells differ, in 27 files: 209 lines leave the last column for
the column their whole text belongs in. With `--upstream` the
script also reads the 762 source files the tag has outside `src/`, 745 of
them under `includes/`, and their text counts as elsewhere in 9.2. Over the
51 files to rebuild:

| Where the text is | The tables | The script, same inputs | With `--upstream` |
| --- | ---: | ---: | ---: |
| In the file's base at `v9.2.0` | 8,542 | 8,698 | 8,697 |
| Elsewhere in 9.2 | 1,330 | 1,333 | 1,406 |
| In 7.1, 8.0 or 9.1.1 and not in 9.2 | 72 | 72 | 61 |
| **Came with a first commit and is in no release: the residue** | **356** | **357** | **354** |
| Written by a later commit | 11,994 | 11,834 | 11,776 |
| The upper bound | 635 | 642 | 630 |

- **The residue of the 51 files is 357 lines, one more.** Line 728 of
  `A/deepstream_dsfieldmask.cpp` came with its first commit and stands
  beside text later commits wrote: 291 for the table's 290.
- **`A/deepstream_dsfieldmask.h` has 119, eight more than its 111**: lines
  88, 121, 122, 195, 196, 299, 309 and 341, each a short declaration beside
  lines later commits wrote.
- **The files that stay tagged.** `A/deepstream_source_bin.cpp` has 28 for
  22 and `A/deepstream_sink_bin.cpp` 21 for 20: each line more is one
  argument of a call, which the first version already had on a line of its
  own, such as `G_TYPE_INT,`. `F/gstdsfieldmask.cpp` has 83 for 82, a
  member of an enum.
- **Of the 209 lines counted whole, 192 are a release's** and 17 the first
  commit's. In the 51 files, 156 go to the base, 3 to text elsewhere in 9.2
  and 1 to the residue. The first two are NVIDIA's text, which the runs
  counted as written here.
- **The upper bound of the 51 files is 642**, for 635. It gains the lines
  that are, whole, lines of the file's own first version and of no release
  and that stand elsewhere than that version had them, and it loses lines
  that are now counted as a release's.
- **Against `git blame`**, which the review of this unit ran through a
  graft of the history: of 109 code lines that blame gives a file's first
  commit and the runs gave a later one, 86 are now counted by the whole
  line, all fourteen that no release has among them. The other 23 are
  lines of a release, such as `}`, `break;` and `goto done;`, which the
  alignment pairs with no line of the first version. They stay later
  commits' lines, and none of them would be residue.

The two config files, with `--upstream`. `configs/ds_hockey_app_config.yaml`
has 283 lines that are not comments: 154 in a 9.2 config, 123 of them in its
base, `test5_dec_infer-resnet_tracker_sgie_tiled_display.yml`; 4 with its
first commit, lines 578, 584, 588 and 594; and 125 from later commits.
Against the tag's `src/` that is 153, 4 and 126, the table's row: one line
is in a config the tag has outside `src/`. Its upper bound is 65 lines, and
44 of the 61 it adds are lines later commits wrote into this file, which
the second file had when `37ac5704e` made it as a copy.
`configs/ds_hockey_configure_stitching.yaml` has 93: 38 in a 9.2 config, 15
with its first commit and 40 from later commits, and against the tag's
`src/` 37, 16 and 40, where the table has 37, none and 56. The table
followed the file through its copy into the first file. The script takes
the copy for the file's beginning, as it does for a source: 14 of the 15
lines were in the first file when the copy was made, where later commits
had written them, and one, `configure-only: 1` at line 215, came with the
copy.

The script measures a file as the checkout has it, so it follows a file
that master changes. `A/WebRtcSignaling.cpp`, which is none of the 51, is
882 lines since `50b2ab7c6`, 702 of them code. Against the tag's `src/`, 7
are in its base, 31 elsewhere in 9.2, none earlier only, 108 the first
commit's and 556 later commits'. 468 of the 556 hold text its first commit
carried in from another measured file, which leaves 88 written since. The
first commit's lines number 108 as before, 105 of them the same text at
other line numbers, and the upper bound is 112 as before.

**What the script's lists are not.** Two reviews of this unit held the
script's lines to `git blame` and to the releases' text, and a review of
unit 3 held seventeen headers to their first versions line by line.
`third_party/deepstream/README.md`, "What the numbers are not", has the
figures. In short:

- **The first-commit list holds more than the first commits wrote.** A line
  is in it when one run of its tokens was a first version's. With
  `--upstream`, of the 353 lines of the 51 files that the runs count, 98
  also hold a token that no release and no first version has, 94 of them
  among the 289 of `A/deepstream_dsfieldmask.cpp`. One more line, counted
  by the whole line, makes those totals the 354 and the 290.
- **It also holds less.** The measure empties string literals and leaves
  comments out, so a line of a first version whose only text that no
  release has is inside a string, or that is a comment, is not listed. Over
  the 70 sources, 44 code lines in 9 files are such lines in a string, and
  the script counts each as a release's. 34 are in the 51 files to rebuild,
  beside the 354 listed: 29 in `A/deepstream_dsfieldmask.cpp`, 2 in
  `A/deepstream_common.cpp` and one each in
  `Y/deepstream_dsexample_yaml.cpp`, `A/deepstream_primary_gie_bin.cpp` and
  `A/deepstream_config_yaml.h`, whose `#include "deepstream_dsfieldmask.h"`
  the review of unit 3 found. The other 10 are in the sink bin (3), the
  source bin (1), `F/gstdsfieldmask.cpp` (4) and `A/WebRtcSignaling.cpp`
  (2). They are held to the releases' text across line breaks: line by
  line, 499 more lines are only a release's statement broken over other
  lines. Across line breaks 55 remain: the 44, 2 that differ in a comment
  on the line, and 9 more, of which three are a release's macro line joined
  over a continued line and six are no release's statement, though every
  token of each lies in a run that a release has. So each of units 3 to 7
  gives two lists: the script's, and the statements of its files' first
  versions, strings and comments kept, that no release has as text across
  line breaks and the script's list lacks. The script did not make the
  second when this unit was merged: unit 1b adds it to the script, whose
  list has one such line more, `C/deepstream_app.cpp:2248`, a statement
  that the first version breaks over two lines.
- **The whole line** is counted where the first version had it, by an
  alignment that can pair a later commit's equal line; it compares with
  strings emptied; and it is tried only for a line the runs give a later
  commit.
- **A copy begins a configuration file**, so unit 7 lists 15 lines of the
  second YAML file of which the history shows 14 being written.
- **Nothing held**, as this unit left the scripts, that `--upstream` of
  the residue script is given a checkout's root, that the manifest's
  `commit` is a full id, or that `scripts/application_files.txt` names
  each file once and is the list of this plan; and five single edits of
  the two scripts passed both tests. Hardening the scripts was not part of
  this unit, which says what they did. Unit 1b holds each of these but the
  last: nothing holds that the list is the list of this plan.

Gate: the pin and tooling rows of the design. NVIDIA deliverables hash-equal
to base under `--config=opt` and `--config=opt --config=jetson`: the mux's
patch step reads the manifest, and its copies must not change. That
equality is also this unit's proof that nothing runs slower. The ROCm set
on `rocky`. The pin row names the behaviour suite on both backends and the
four mux and demux tests on NVIDIA. Nothing they are built from changes
here but the script the mux's step runs, so on NVIDIA their binaries are
compared with the base's like the deliverables, and the tests are run once
at the head on each backend.

### Unit 1b: the two scripts hardened

A follow-up to unit 1, which closes in code what unit 1 and the reviews of
units 3 to 5 left in words. Files: the two scripts and their tests,
`scripts/BUILD.bazel`, `third_party/deepstream/README.md`, `AGENTS.md`,
`LICENSING.md` and this document. No source, no notice, no manifest line,
and nothing in `--apply` or `--verify`, which both builds run for the mux.

`scripts/sync_deepstream_sources.py`:

1. A refresh that fails ends in its message. Where a rename fails and the
   removal of what was written beside the other targets fails too, the
   script says how many files are in place, names each file it could not
   remove and each directory it made that is still there, with what the
   directory holds, and exits 1. The same where the failure comes while
   the files are still being written beside their targets.
2. `--upstream` writes through no link: nothing below the repository's
   root on the way to a file it holds may be one, the manifest and the
   pinned files among them. The three modes that read keep the rule that
   goes by where a path leads, which a build's tree of links needs, so a
   tree laid out as a build's still passes them. A link that leads back to
   itself is named: tried on Python 3.12 and 3.14.
3. Every mode refuses a manifest whose `commit` is not forty hex digits.
4. `--check` holds a rebuilt file's notice to more than its SPDX line: a
   copyright line and the licence's paragraph. And it holds the comment
   after it to the four lines the units write, word for word, with the
   base's path on a line of its own. That the notice is the base's own,
   byte for byte, stays `--compare`'s to hold.

`scripts/application_residue.py`:

5. `--upstream` is the top of a checkout's work tree, and `--root` of this
   repository's: a directory below is refused. Git is run with replace refs
   and a grafts file left out, and without the variables that name another
   repository; a git command that fails stops the script and is named,
   with its status and git's own words, and so does a git that cannot be
   started; a shallow clone of this repository is refused. The pin's
   reader runs git the same way for a checkout. It does not refuse a
   shallow checkout: it reads the pinned commit alone.
6. A name in the list or on the command line is one file however it is
   spelled, and the list names every file the manifest holds: the script
   stops where it lacks one, and its test holds the real list to the real
   manifest.
7. A file the manifest holds is measured against the base its line names.
   The row says so, and names the closest file where that is another.
8. The second list: the lines that stand in a first version and in no
   release with their strings and comments kept, the lines of statements
   of the first version whose code no release has, and the comment lines
   that hold such a statement. A statement is found where it stands in
   the file token for token: of one that a later commit changed, only the
   lines that are no release's by themselves are listed. A following of
   such a statement by position was tried and taken out, because it listed
   two lines that master wrote in 2026 as first-version text. A code line
   is given with its class, its text and what the first lists counted it
   as, and a comment line by its number. A line that has code and a comment
   that holds such a statement is listed once, where it is listed for its
   code, and marked there.
   [The README](../third_party/deepstream/README.md#measuring-a-file-before-it-gets-a-line)
   has the rule and its limits.
9. The tests have a case for each of these, and for each of the five single
   edits that passed both tests in unit 1's second review.
10. The help texts and docstrings say what the scripts do now, and the
    README's list of what nothing holds is shorter by what this unit holds.

Gate: both scripts' tests and the pin's under CUDA, ROCm and the Jetson
configuration; the real pin's four modes on the unit's own tree, which
holds units 2 to 7, and with these scripts over unit 8's tree; the mux's
patched copies identical with master's script and this one's, and every
NVIDIA output of `//...` identical to master's but the tests' own file
lists, on x86 and in the Jetson configuration; the residue numbers of the
72 files equal to master's but for the two rows whose base the manifest
records and the runs do not choose: `A/deepstream_dsfieldmask.h`, whose
five counts stay 6, 16, 0, 119 and 71 while five lines enter its base and
five leave it, and `A/deepstream_dsfieldmask.cpp`, which has 241 lines in
its base and 240 elsewhere in 9.2 for 235 and 246; single edits of this
unit's code, each failing its case.

### Unit 2: replace the thirteen, and the version header

Files: the thirteen of the first table, `A/deepstream_app_version.h`, the
manifest, the pin's `APPLICATION_FILES`, the build file of
`src/apps/apps-common`, which exports them, `LICENSING.md`,
`docs/gpu-backend-provenance.md`.

Three commits, so that each has its own measure.

1. **The nine headers.** Each becomes the file `git show
   v9.2.0:src/apps/common/includes/NAME` prints, and gets its `replaces`
   line. Measure: every NVIDIA deliverable hash-equal to base, both
   configurations.
2. **The four sources.** Each becomes upstream's `.c` file under its `.cpp`
   name. Measure, for each of the four objects: build base and head with
   `--per_file_copt=src/apps/apps-common/NAME\.cpp@-D__LINE__=0` and compare
   with `cmp`. GCC warns once for each file. Then a normal build, in which
   the deliverables that link those four objects differ and no other does,
   and the CUDA suite.
3. **The version header.** It becomes 9.2's, and the line is kept (choice
   4). Measure: `PipelineApp.o` is the one object that differs;
   `hstream-cli --version` prints `deepstream-app version 9.2.0`. The pull
   request says so in its first lines.

Before the first commit: `tokdiff`, the token comparison this document used,
on all thirteen against the pinned commit, expecting eleven equal and two
with the include order.

Checks: `--check` passes with fourteen `replaces` lines. 53 files carry the
tag. The provenance report, regenerated, lists the fourteen with Apache-2.0
as their own notice, as far as each makes a row.

Gate: as measured above, on x86-64 and in the Jetson configuration. The ROCm
set, which compiled none of these until
[unit 9](#unit-9-split-deepstream_apps_common). Residue to show: none.

**As built**, on December 25, 2026: the three commits, each measured by
itself, and after them commits that change no input of a compilation: the
documents, and after review `.clang-format-ignore`, `.gitattributes` and a
sentence of a packaging script's help. The measures came out as planned.
What building it showed, for the units that use the same measures:

- **How NVIDIA was measured.** `//...` was built at the unit's base and at
  each of the three commits, with no disk cache, on x86-64 and natively on
  the Jetson with its Qt applications, so every object compared was compiled
  in that run. After each build every output on disk was hashed: 8,897 files
  on x86-64 and 8,909 on the Jetson.
  For each output that differs, the comparison names the action that made it
  and says whether a changed file reaches that action. The tools are on the
  development hosts' shared home, under `~/.hstream-parity/amdcal/w17/tools/`:
  `snap.sh`, `gatecmp.py`, `line0.sh`.
- **The nine headers.** No object, archive, library or program differs, in
  either configuration. Fifteen outputs do, and no compiler or linker made
  any of them. Nine are the headers themselves, which Bazel links into the
  output tree under the library's include prefix. Six are the lists of files
  of the three tests that are given the pin's files, which name nine more,
  and they grow again with each of the next two commits. 225
  compilations declare one of the nine as an input, and the build ran 121
  actions again.
- **The four sources.** With `__LINE__` fixed, each object is equal by `cmp`
  before and after, in both forms the build makes of it, `.o` and `.pic.o`.
  In the normal build twenty outputs differ beside those lists, the same
  twenty in both configurations: the eight objects, the four dependency
  lists of the two sources whose include moved, the library's two archives,
  its shared object and the link to it, and four programs. `hstream-cli`
  holds all four objects, and `hstream-ui`, `hstream-web-job` and
  `uri_playlist_switch_test` hold `deepstream_dewarper_bin.o`. 39 other
  programs name the library and are identical: 34 load its shared object,
  and 5 hold none of the four objects.
- **The version header.** `PipelineApp.cpp` is compiled for two targets,
  `hstream-cli` and `pipeline_application_test_library`, so the one object is
  three files. They differ, with `hstream-cli` and that library's two
  archives, shared object and link, and nothing else does but the header
  itself and the lists.
  `hstream-cli --version` printed `deepstream-app version 7.1.0` before the
  commit and prints `deepstream-app version 9.2.0` after it, on x86-64 and on
  the Jetson.
- **The Jetson's SDK has been 9.2.0** since December 2, 2026. This plan was
  written against 9.1.1 and says so where it speaks of the Jetson. The
  installed check therefore compares the fourteen on the Jetson too, and
  they are the SDK's files there as on x86-64.
- **The report** has thirteen of the fourteen as rows, with Apache-2.0 as
  their own notice. The version header is too short to make a row. The
  thirteen are untagged now, so the report follows them through the earlier
  releases: each has all of its runs in its counterpart in all four.
- **The licence check of a ROCm build reads the fourteen.** The pin's file
  group names them for its tests, and no other ROCm target did until
  [unit 9](#unit-9-split-deepstream_apps_common). The check
  passes because they no longer carry the tag, and it refuses the group by
  name when a tagged file is put back.
- **What could change a replaced file.** Nothing in the repository rewrites
  one by itself: no hook, no script or test that applies `.clang-format`,
  and the web contract fingerprints none of the fourteen. A person's tools
  can, in three ways, and `--check` names the file in each.
  `clang-format` with this repository's style changed thirteen of the
  fourteen and all 72 of the pin's sources, and it is what once moved the two
  includes in the old sources. A clone with `core.autocrlf=true` gave every
  file the manifest hashes CR line ends: the fourteen, the pin's 73 and the
  five patches. Since review, `.clang-format-ignore` names the fourteen and
  the pin's sources, so `clang-format` 18 and later leaves one alone when it
  is named on the command line, and `.gitattributes` marks those 92 files
  `-text` and no other, so git converts no line end in them. An editor that
  pipes a file through standard input under its name is not covered: 18.1.3
  formats it all the same, and 21.1.8 prints nothing, so an editor that
  writes the output back empties the file. `--check` names the file either
  way. A file that gets a `replaces` line gets a line in each; with its line
  taken out, the file is rewritten as before and `--check` names it. The
  plan replaces no other file: the units after this one add `rebuilt`
  lines, whose files keep this repository's layout and are not hashed, so
  the two lists are complete. The third way stays: saving
  `deepstream_preprocess.h` in an editor that follows `.vscode/settings.json`
  adds the final newline that upstream's file does not have.
- **What `--check` cannot name.** An edit of a replaced file that also
  writes the file's new hash into the manifest. `--check` passes on it, and
  so do both pin tests on a host without the SDK: the manifest is all they
  have to compare with. `--compare` against a checkout that has the pinned
  commit names the file, and so does the installed test on a host where
  DeepStream 9.2.0 is installed. A change to the hash of a `replaces` line
  is reviewed with one of those two.
- **Residue: none.** `scripts/application_residue.py` puts every code line
  of the thirteen in its base, before the unit and after it. The version
  header's six code lines were 7.1's and are 9.2's.
- **Performance**, which the owner made part of every unit's gate on
  December 25, 2026, has one proof for each commit. The headers' commit
  leaves every object the file it was. The sources' commit changes the line
  numbers four objects print and nothing else in them. The version header's
  commit changes `PipelineApp.o`, so [the reference run](reference-run.md)
  was measured on the RTX 4090 at the unit's base and at its head, three
  runs each: 77.336 and 77.321 frames per second at 7,216 MiB in the
  standard memory profile, 68.666 and 68.567 at 4,876 MiB in the low one,
  within the budget in both.

### Unit 3: rebuild the model's headers

Files: the fifteen tagged headers among the rebuilt files
(`deepstream_audio_classifier.h`, `deepstream_common.h`,
`deepstream_config.h`, `deepstream_config_file_parser.h`,
`deepstream_config_yaml.h`, `deepstream_dsexample.h`, `deepstream_gie.h`,
`deepstream_perf.h`, `deepstream_primary_gie.h`,
`deepstream_secondary_gie.h`, `deepstream_secondary_preprocess.h`,
`deepstream_sinks.h`, `deepstream_streammux.h`, `deepstream_tracker.h`,
`C/deepstream_app.h`), the untagged `deepstream_sources.h`, and
`deepstream_dsfieldmask.h`; the manifest, the pin's `APPLICATION_FILES`,
the two packages' build files, which export them, `LICENSING.md`, the
report.

1. Run the residue script on the seventeen and put its ranges in the pull
   request. By this document's tables it gives 12 lines of residue: 2 each
   in `deepstream_config.h`, `deepstream_dsexample.h`, `deepstream_gie.h`,
   `deepstream_sinks.h` and `deepstream_sources.h`, 1 each in
   `deepstream_config_file_parser.h` and `deepstream_primary_gie.h`, and
   none in the other nine with a base. `deepstream_dsfieldmask.h` has 111
   there, and 119 as the script counts since
   [unit 1](#unit-1-the-manifest-and-the-tools). Earlier only: 19 lines in
   the sixteen against the tag's `src/`, and 11 with `--upstream`, which
   reads the tag's `includes/` too; 10 of them have a token of the file's
   first version, and the pull request names each. `deepstream_app.h` was
   7.1.0's file when first committed and has no residue. The unit proceeds
   on the reading that the residue is the owner's (choice 1): the
   description lists every such line by file and line, and the pull request
   is merged once its review rounds are complete
   ([December 25](#december-25-all-the-units-their-merging-and-performance)).
2. Each of the sixteen with a base gets its base's notice, the change
   comment and its `rebuilt` line. It is `Apache-2.0 AND GPL-3.0-or-later`
   (choice 3).
3. `deepstream_dsfieldmask.h` loses the tag, with its first-commit lines in
   the same list. It was to take the default notice, on the premise that no
   release has a file for it. The premise was wrong, and the header is
   rebuilt on `includes/deepstream_dsexample.h` like the sixteen: "As built"
   below says why.
4. A line that an earlier release has and 9.2 does not is tried one at a
   time, in both configurations (choice 2). It takes 9.2's text only where
   there is one and every NVIDIA deliverable stays hash-equal. Where the
   objects would show the change, as for a struct member, or where 9.2 has
   no such line, it stays as it is and is listed with the residue. No line
   of this unit takes the application gate.

Checks: `--check` with seventeen `rebuilt` lines, the sixteen that were
planned and the one of `deepstream_dsfieldmask.h`. 37 files carried the tag
then. The
licence check passes a scratch ROCm target that names the seventeen as its
headers. That target could not compile them then: `deepstream_app.h` pulls
in 64 first-party headers. `configurator.h` among them includes
`pipeline_utils.h`, which a ROCm build has since unit 10, and others belong
to the application's library, whose headers a ROCm build has since
[unit 9](#unit-9-split-deepstream_apps_common) split it:
`application_header_test` compiles `deepstream_app.h` on both backends. The
seven SDK headers the seventeen include are all pinned.

Gate: every NVIDIA deliverable hash-equal to base, both configurations: a
header's notice and its line numbers reach no object. If one differs, the
header holds code that prints a line, and that source is compared with
`__LINE__` fixed. The ROCm set.

**As built**, on December 25, 2026: one commit for the sixteen, one for
`deepstream_dsfieldmask.h`, and one for the documents; then, after the
unit's first review round, one that rebuilds `deepstream_dsfieldmask.h` too,
and documents commits after that round and after the second. The measure
came out as planned, and no
line took 9.2's text. What building it showed:

- **The two comments.** Each of the seventeen opens with its base's first
  comment as the pinned commit has it, byte for byte: sixteen lines where
  the proprietary notice had eleven. An empty line follows, and then a
  comment of six lines, the same words in every file with the base's path on
  a line of its own. It says that HockeyMONStream changed the file, from
  which file NVIDIA published, that the manifest names the commit and has
  that file's hash, and that the changes are under this repository's own
  licence, which `LICENSING.md` states. Against the unit's base every line
  below moves down by twelve, and by twenty-four in `deepstream_sources.h`,
  which had no notice. In `deepstream_dsfieldmask.h` the lines moved up by
  twelve when the unit's second commit took its notice away and down by
  twenty-four when it was rebuilt, twelve in all. The file keeps one SPDX
  line, its base's: the changes' licence is said in words and in
  `LICENSING.md`, as it is for every file of the repository that carries no
  notice.
- **`deepstream_dsfieldmask.h` is rebuilt too, on
  `includes/deepstream_dsexample.h`. That is this plan's choice, and the
  owner's to overrule.** The plan took the header to have no upstream file:
  the file of the pinned commit that shares the most runs of ten tokens
  with it, a V4L2 source, shares 17 of its 864, `deepstream_dewarper.h`
  shares 14 and the sample header shares 3. The unit's second commit
  followed the plan, and the header
  opened with its include guard and no notice. The unit's first review
  round read the header line by line, and the premise was wrong. The
  header's first version, `c84a55097`, opens with the notice of DeepStream
  7.1's `deepstream_dsexample.h` byte for byte and has that header's five
  comment lines word for word. It declares that header's bin structure, all
  five members in order, and its create function, under other names, for
  the field mask, the play tracker and the stitcher; its config structure
  keeps four of the sample's nine members in the sample's order, and its
  include guard is the sample's with another name in it. Below its notice
  the sample header is the same bytes at 7.1 and at the pinned commit, and
  a changed name ends every run of ten tokens, which is why the measure saw
  none of this. The base rests on more than that reading. The first versions
  named here arrived by a move: commit `c84a55097` of February 28, 2025 took
  sixteen of the seventeen, byte for byte, out of the owner's earlier
  repository, which this repository's history has as the submodule
  `external/deepstream` and which is private, so a reader without it cannot
  follow what is cited from it. There the header begins with commit
  `640bfbc` of December 22, 2024, which git itself shows as a copy of
  `deepstream_dsexample.h`: 46 lines, of which 39 are that header's with
  `dsexample` renamed, and 28 later commits change its text before the
  move. The other sixteen begin there as the 7.1 release's files, in the
  import `4585900` of November 28, 2024, where no file under
  `sources/apps/apps-common/` differs from the release. By this plan's own
  rule a file that descends from a sample
  is rebuilt on its counterpart, so the header opens with that file's
  notice and the change comment and has a `rebuilt` line, as the sixteen
  have. Two files name one base, which the pin's script allows. This is not
  one of the ten choices and was not made on the owner's word: it corrects
  a premise, and which notice the header carries is his to decide. One
  block of the header, `NvDsHmVideoPrepConfig` and `NvDsHmVideoPrepBin`,
  follows 7.1's `deepstream_dewarper.h` in the same way, with that file's
  bin structure, all eight members in order, in the first version. That
  file opens with the same notice at the pinned commit, byte for byte, and
  a line of the manifest names one base.
- **Nothing below a notice changed.** In all seventeen the bytes below the
  notices are the bytes that were there.
- **How NVIDIA was measured.** As in unit 2: `//...` in one clone and one
  output root with no disk cache, the unit's base built from nothing and
  each later commit on top of it, on x86-64 and natively on the Jetson with
  its Qt applications, and every output on disk hashed after each, 8,897
  files and 8,909. No object, archive, library or program differs, in
  either configuration. 22 outputs do, the same 22 in both, and no compiler
  or linker made any of them. Sixteen are the changed headers of
  `src/apps/apps-common` themselves, which Bazel links into the output tree
  under the library's include prefix. Six are the lists of files of the
  three tests that are given the pin's files, which name seventeen more.
  The build declares one of the changed files as an input of 304
  compilations, 18 archives and 52 links. `//...` builds 225 of those
  compilations; the other 79 are position-independent variants that nothing
  asks for. The build of the unit's first two commits ran 177 actions again
  in each configuration, 147 of them in the sandbox, and the build of the
  commit that rebuilds `deepstream_dsfieldmask.h` ran 103, 89 in the
  sandbox: the compilations that read a changed header are among them, and
  each made the file it had made before. So no header holds code that
  prints a line, and no source had to be compared with `__LINE__` fixed.
  Bazel's query of `//...` at two commits, with no build, names the same
  reach in both configurations. For that last commit 18 actions have another
  definition, all of them among the actions that put those three tests'
  files together, and 541 have the same definition and a declared input
  that differs, the 304 compilations among them.
- **Residue.** The script, run on the 74 files of its list together, gives
  what [the order](#the-order) says it gives since unit 1: 12 lines in seven
  of the sixteen, and 119 in `deepstream_dsfieldmask.h`. The unit's
  description lists each by file and line. Three things are to be read
  with that list. It over-counts: a listed line holds a token of the
  file's first version, and by `git blame` with its default options,
  through the joined history, 25 of the 131 were last written by a later
  commit, 22 of them in `deepstream_dsfieldmask.h`, so 106 are the first
  commit's by blame. With `-w -M`, the options the pin's README counts
  with, they are 23 and 21. Of
  the header's 119, 28 are a sample header's declarations with the names
  changed, 31 are whole lines the pinned commit has, `};` twelve times
  among them, and 60 are the rest. And the script saw no comment and no
  string when this unit was merged: a comparison of whole lines of the
  seventeen with their first versions and with every file of the four
  releases found one more code line, `#include "deepstream_dsfieldmask.h"`
  in `deepstream_config_yaml.h`, and 54 comment lines, five in
  `deepstream_sinks.h` and 49 in `deepstream_dsfieldmask.h`. The
  description has that second list too. A third kind was in neither list:
  code of a first version that a later commit turned into a comment. The
  seventeen have two such lines, in `deepstream_config.h`, and the
  description names them. [Unit 1b](#unit-1b-the-two-scripts-hardened)
  makes the second list the script's, and it prints the code line, 53 of
  the 54 comment lines and both lines of `deepstream_config.h`. The 54th is
  the comment `// All` in `deepstream_dsfieldmask.h`, which the script takes
  for a release's by its one word. And "first commit" means the move for
  sixteen of these files: the earlier repository's history shows who wrote
  a listed line that still stands as the first version had it, and the
  description says what was read of it.
- **Earlier only: eleven lines, and none is text that 9.2 lacks.** Eight are
  lines the base has as they are: `#endif` at the end of
  `deepstream_config_file_parser.h`, `link_to_demux` in
  `NvDsSinkSubBinConfig`, `global_gpu_id` in `NvDsConfig`, and five members
  of `NvDsSourceConfig`. They count because a run of ten tokens crosses into
  the line beside them, and 9.2 has put other text there: two declarations
  in the parser's header, and three, four and seven members in the three
  structs. One is the declaration of `get_absolute_file_path`, to whose
  first parameter this repository added `const`. One is this repository's
  own member, `sink_id`, whose `;` begins such a run. One is
  `#include <cstdlib>`, whose `#` ends a run that 7.1 and 8.0 have in an
  unrelated plugin's source.
- **What was tried.** Each place got 9.2's text, one at a time, and the
  application and its library were built and every object counted against
  the head's snapshot. 9.2's declaration without `const` does not compile:
  the application's key-file parser passes a `const gchar*`. Each of the six
  insertions of 9.2's members changes between 5 and 16 objects, as a
  struct's size and its members' places must. So no line took 9.2's text,
  all eleven stay, and the unit's description lists them with the residue.
  The two declarations that 9.2 has in the parser's header, a type and a
  function that nothing here defines, would change no object. They were not
  added: they are new declarations and no line's text.
- **The licence check of a ROCm build** reads seventeen more files for the
  pin's file group, passes, and refuses the group by name when a rebuilt
  header gets its proprietary notice back. A scratch library of headers
  alone that names the seventeen passes it and has no other action. With
  the seventeen as they were, the check names the sixteen that were tagged.
- **What holds a rebuilt file, and what does not.** `--check`, which a test
  runs in every configuration, holds three things: the file's first comment
  states Apache-2.0, the comment after it names the base's path, and the
  tag is nowhere in the file. `--compare`, against a checkout that has the
  pinned commit, holds two more: the first comment is the base's first
  comment byte for byte, and the recorded hash is the base's. No test runs
  `--compare` on the repository's files: the script's own test runs it on a
  pin it makes for itself. So a notice cut down to its SPDX line in one of
  these headers passed every test, as this unit left the script.
  Nothing held the words of the second comment beyond the path: cut down
  to the path alone it passed both modes, so the sentence that says the
  file was changed here and the one about the changes' licence were kept by
  review. [Unit 1b](#unit-1b-the-two-scripts-hardened) holds both in
  `--check`: the notice's copyright line and paragraph, and the second
  comment's four lines, word for word. And nothing holds that a base is the
  right file: a header declared built on another file, in its line and in
  its comment alike, passes every mode. Sixteen of the seventeen are built
  on the file the residue script finds closest, which was read off its
  output by hand, and the seventeenth on the file it was written from.
  Since unit 1b the script measures each against the base its line names
  and names the closest file where that is another, which it is for
  `deepstream_dsfieldmask.h` alone. `clang-format` with this repository's
  style leaves both comments as they are in all seventeen.
- **One base is another text upstream now.** The pin was made under tag
  `v9.2.0`, which named the pinned commit in the checkout the pin was made
  from. Upstream's tag of that name now names a later commit, `2a77198174`,
  and `deepstream_streammux.h` has one more struct member there. The other
  fifteen bases are the same bytes at both, and every line records the
  pinned commit's file.
- **The report** states Apache-2.0 as their own notice for fifteen rows: the
  fourteen that were tagged and make a row, and `deepstream_sources.h`.
  That is the notice such a file opens with. The file as a whole is
  `Apache-2.0 AND GPL-3.0-or-later`, which `LICENSING.md` states and the
  report does not. `deepstream_audio_classifier.h` and
  `deepstream_dsfieldmask.h` make no row and leave the list of tagged files
  that make none. The fourteen are followed through the earlier releases
  now, as every untagged file the report lists is. No share moves.
- **Performance, and what does change for NVIDIA.** Every object, archive,
  library and program of an NVIDIA build is the file it was, on x86-64 and
  on the Jetson, so nothing can run slower or take more memory, and nothing
  was measured on a GPU. One file a package installs does change:
  `LICENSING.md`, which `scripts/make_deb.sh` installs as the package's
  `copyright`, lists the seventeen. It cites `third_party/deepstream/LICENSE`,
  which the package does not stage. That is not this unit's to change: unit
  7 compares packaged trees.

### Unit 4: rebuild the parsers

Files: the nineteen configuration parsers among the rebuilt files, which
are the thirteen tagged YAML parsers of `Y/`, the three untagged ones
(`deepstream_source_yaml.cpp`, `deepstream_config_yaml.cpp`,
`deepstream_dsanalytics_yaml.cpp`), the key-file parsers
`A/deepstream_config_file_parser.cpp` and
`C/deepstream_app_config_parser.cpp`, and the application's untagged
`C/deepstream_app_config_parser_yaml.cpp`; the manifest, the pin's
`APPLICATION_FILES`, the two packages' build files, which export them,
`LICENSING.md`, the report.

1. Each of the nineteen gets its base's notice, the change comment in the
   words unit 3's headers have, and its `rebuilt` line. It is `Apache-2.0
   AND GPL-3.0-or-later` (choice 3). The four that carried no notice get
   both comments, as `deepstream_sources.h` did.
2. Run the residue script on all the measured files together and put the
   nineteen's ranges into the description. By this document's tables: 6
   lines of residue, 1 in `Y/deepstream_gie_yaml.cpp` and 5 in
   `Y/deepstream_dsexample_yaml.cpp`, and 8 earlier-only lines. As the
   script counts with `--upstream`: 6 and 5.
3. A line that an earlier release has and 9.2 does not is tried one at a
   time, in both configurations (choice 2): it takes 9.2's text where there
   is one and its source's object stays equal with `__LINE__` fixed.

Measure: a source prints line numbers where a header cannot.
`NVGSTDS_ERR_MSG_V` prints `__func__` and `__LINE__`, GStreamer's log
macros pass `__LINE__` on, and a longer notice moves every line below it.
So each of the nineteen is compiled at base and head with
`--per_file_copt=PATH\.cpp@-D__LINE__=0`, and each object has to be equal
by `cmp`. Then a normal build: the outputs that hold a changed object
differ and no other, and a changed object differs in immediates alone.

Checks: `--check` with 36 `rebuilt` lines, unit 3's seventeen and these
nineteen, and 49 with unit 5's thirteen beside them. 22 files carry the
tag after this unit alone, and 8 with unit 5. The licence check passes
scratch ROCm targets that name the nineteen.

Gate: as measured above, on x86-64 and in the Jetson configuration. The
ROCm set, which compiled none of these until
[unit 9](#unit-9-split-deepstream_apps_common).

**As built**, on December 25, 2026: one commit for the nineteen, one for
two lines that took the pinned commit's text, and one for the documents;
then, after the unit's first review round, merges of the units below it
and commits for the documents alone. The measures came out as planned.
What building it showed:

- **The two comments** are unit 3's. Every one of the nineteen bases opens
  with the same sixteen-line notice but for its years, so every line below
  moves down by twelve in the fifteen that were tagged and by twenty-four
  in the four that had no notice. `C/deepstream_app_config_parser.cpp` had
  no empty line between its notice and its first include and has none
  after the second comment: the bytes that followed the old notice were
  written back as they were, in that file as in the others.
- **How NVIDIA was measured.** One clone and one output root on each host,
  x86-64 and the Jetson natively with its Qt applications, and no disk
  cache: the unit's base built from nothing, then each commit on top of
  it, where Bazel runs again only the actions whose inputs changed. After
  each build every output on disk was hashed, 8,897 files and 8,909, and
  each action was reduced to a digest of its key, its arguments, its
  environment and the paths of its declared inputs, 9,818 actions and
  9,827. Two from-nothing builds of one commit in two output roots differ
  in over a hundred outputs for nvcc's own reasons, so nothing here
  compares across roots. The tools are on the development hosts' shared
  home, under `~/.hstream-parity/amdcal/w22/tools/`: `snap.sh`, `line0.sh`,
  `gatecmp4.py`, `objcmp.py`, `who-holds.py`, `actions.py`.
- **With `__LINE__` fixed** every object of the nineteen is equal by `cmp`
  at the unit's base, `b1e519341`, and at each of its two commits that
  change a source, `7996f8b91` and `6c98e3cf5`: 44 objects on x86-64 and
  42 on the Jetson.
  They are the library's seventeen sources in both forms the build makes,
  the two parsers of `src/apps/hstream-cli` as `hstream-cli` and
  `pipeline_application_test_library` compile them, the YAML parser as
  `stitcher_launch_rotation_test` and `plugin_property_yaml_parser_test`
  compile it, and on x86-64 the two as the manual `configurator_guard`
  compiles them. The option was on the compile line of each and of no
  other source. No later commit of the unit changes one of the nineteen,
  and none was built this way. At the merge of unit 3's later head, which
  rebuilds a header that most of them include, the 42 objects of the
  nineteen that the normal build of `//...` makes on x86-64 have the
  hashes they had.
- **The normal build.** Thirteen of the nineteen print no line number and
  compile to the object they compiled to. Six print one:
  `A/deepstream_config_file_parser.cpp`, the application's two parsers,
  and the YAML parsers of the detector, the OSD and the message consumer.
  34 outputs differ, the same 34 in both configurations. 16 are the
  objects of those six. 12 are what holds one of them: the library's two
  archives, its shared object and the link to it, the same four of
  `pipeline_application_test_library`, and four programs: `hstream-cli`,
  `tiled_inference_fixture`, `plugin_property_yaml_parser_test` and
  `stitcher_launch_rotation_test`. 6 are the lists of files of the three
  tests that are given the pin's files, which name nineteen more. Of the
  45 outputs of a link below the nineteen's objects, the six that differ
  each hold a changed object. The other 39 hold none of the nineteen: they
  load the library's shared object, or their link took no such member of
  its archive. The actions whose digest differs are the 18 that make those
  three tests' runfiles.
- **A changed object differs in line numbers alone.** In each of the 16,
  on both architectures, the file has the size it had, `readelf` prints
  the same sections, symbols and relocations, every byte that differs is
  inside a section of instructions, and every instruction that differs is
  the same instruction with an immediate that is 12 larger, or 24:
  `mov $N,%edx` and `mov $N,%r8d` on x86-64, `mov w2, #N` and `mov w4, #N`
  on aarch64, the line as the third argument of `g_print` and as the fifth
  of `gst_debug_log`. There are 808 of them over the 16 objects on x86-64
  and 810 on aarch64, 276 and 277 of them in one object of
  `A/deepstream_config_file_parser.cpp`. The largest number is 1,952.
  Fifteen of them cross 127 or 255 between base and head, none crosses
  4,095, and no instruction changed its length or its form.
- **Residue.** The script gives what [the order](#the-order) says it gives
  since unit 1: 6 first-commit lines in two files. A second list was made
  beside it, of first-version lines that no release has and that the
  script's measure could not see when this unit was merged, because the
  measure empties strings and leaves comments out: whole lines, strings
  kept, compared with every source file of the four releases.
  [Unit 1b](#unit-1b-the-two-scripts-hardened) makes that list the
  script's, and it prints the same five lines. Fifteen of the nineteen
  first versions are 7.1.0's files byte for byte and can have no such line.
  The other
  four give 5 lines: a test of one more key, two assignments that are the
  sample parser's with another type, and a test and an assignment of the
  source parser. Held token by token against 7.1.0's files of the same
  names, the first versions add four lines more that neither list shows,
  because each is a whole line of another parser in every release: the
  `batch-size` branch of the dsexample parser, and the tests of the
  detector parser's two `processing-*` branches. The fourth of the four,
  the sink parser, differs from 7.1.0's file in layout alone. The unit's
  description has both lists and those four lines.
- **Earlier only: five lines, and two took the pinned commit's text.**
  `Y/deepstream_tracker_yaml.cpp` set `config->sub_batches = {};`, which
  is 7.1's and 8.0's line; the pinned commit has `= NULL`, and the member
  is a pointer. `Y/deepstream_msgconsumer_yaml.cpp` declared `topicList`
  inside the branch that reads `subscribe-topic-list`, as 7.1 and 8.0 do;
  the pinned commit declares it at the top of the function. Each of the
  two was tried by itself: every object of the nineteen stays equal with
  `__LINE__` fixed, on x86-64 and on the Jetson, and in a normal build no
  output differs at all between the commit without the two lines and the
  commit with them. The other three stay. The macro
  `CONFIG_GROUP_SOURCE_RTSP_RECONNECT_INTERVAL_SEC` is the base's own line
  and counts because 9.2 has two more macros beside it; they would change
  no object and were not added, being new lines that nothing here uses.
  `if (!g_strcmp0(*key, CONFIG_GROUP_SINK_MAX_OUTPUT_WIDTH))` was written
  on master on November 18, 2026, and
  `if (config->uri && g_str_has_prefix(config->uri, "file://")) {` by a
  later commit of the history; each matches ten tokens of an unrelated
  file of 7.1 and 8.0 by chance, and 9.2 has no text for either.
- **Nothing else below a notice changed.** In seventeen of the nineteen
  the bytes below the notices are the bytes that were there, and in the
  two above they differ in that one line each.
- **Nothing reads the line numbers.** The six sources print them in two
  ways: `** ERROR: <function:line>: ...` on standard output, and file,
  line and function into GStreamer's debug log. No file of this
  repository or of the web service's reads either form: the first stands
  in the two files that write it, `A/deepstream_common.h` and
  `A/deepstream_dsfieldmask.cpp`, and in this paragraph. No test expects
  one of the messages. The configurator comparison keeps
  `HSTREAM_` records alone, and the calibration failure synthesis looks
  for words in a line and takes no number from it.
- **Three bases are another text upstream now**, as
  [Rebuilt on the 9.2 counterpart](#rebuilt-on-the-92-counterpart) says.
  Upstream has moved the tag `v9.2.0` to `2a77198174`, a commit of
  November 5, 2026; when it moved the tag, git does not say.
  `src/deepstream_config_file_parser.c` has 6 lines more at that commit,
  and the application's two parsers 13 each. The other sixteen bases are
  the same bytes at both commits, and every line records the pinned
  commit's file.
- **A ROCm build** then compiled none of the nineteen, and none of its outputs
  was hashed. Bazel's query of `//...` under ROCm at the unit's base and at
  its head, with no build, names 12,156 outputs, and 22 of them are made by
  an action with another definition. Seven belong to each of the three
  tests that are given the pin's files: two repository mappings, the
  runfiles tree and its two lists, the test's zip and its licence check.
  One is the licence check of the pin's file group. No compilation,
  archive or link is among them.
- **The licence check of a ROCm build** reads nineteen more files for the
  pin's file group and passes, and refuses the group by name when a
  rebuilt source gets its proprietary notice back. Scratch targets that
  name the nineteen and compile none pass it with the licence check as
  their only action; with the nineteen as they were it names the fifteen
  that were tagged.
- **What nothing holds** of a rebuilt file, as
  [unit 3](#unit-3-rebuild-the-models-headers) says of a header, shown
  here on a parser, as this unit left the script. With its notice cut down
  to the SPDX line, `--check` and the pin's test passed and only `--compare`
  failed. With its second comment cut down to the base's path, or without
  the sentence on the changes' licence, all three passed.
  [Unit 1b](#unit-1b-the-two-scripts-hardened) holds the notice's copyright
  line and paragraph and the second comment's four lines in `--check`, so
  each of those fails the pin's test now. With its comment and its line of
  the manifest both naming another parser's base, and that base's hash, all
  three pass, then and now. Each of the nineteen is built on the file the
  residue script finds closest, which is the sample's file of its own name.
  That was read off the script's output and is kept by review; since unit
  1b the script measures each against the base its line names and would
  name another closest file beside it.
- **The report** states Apache-2.0 as their own notice for nineteen more
  rows, fifteen that were tagged and four that had none, and follows the
  fifteen through the earlier releases now. Two shares move, with the two
  lines: the consumer's parser shares 89% of its runs with its base where
  it shared 86%, and the tracker's 64% for 63%.
- **Performance, and what changes for NVIDIA.** 34 outputs of an NVIDIA
  build change, the same 34 on x86-64 and on the Jetson: the 16 objects of
  the six sources that print a line number, the 12 archives, shared objects
  and programs that hold one, `hstream-cli` among them, and the 6 lists of
  files of the pin's three tests. In an object, and so in what holds it,
  what differs is the value of an immediate that is handed to a function
  that prints it, on the path of a message. Every other output is the file
  it was, so nothing can run slower or take more memory, and nothing was
  measured on a GPU. One file a package installs changes too:
  `LICENSING.md`, which `scripts/make_deb.sh` installs as the package's
  `copyright`, lists the nineteen.

### Unit 5: rebuild the helpers and small bins

Files: thirteen tagged sources of `src/apps/apps-common` among the rebuilt
files: the three helpers (`deepstream_common.cpp`, `deepstream_perf.cpp`,
`deepstream_streammux.cpp`), eight of the sample's bins
(`deepstream_c2d_msg.cpp`, `deepstream_c2d_msg_util.cpp`,
`deepstream_osd_bin.cpp`, `deepstream_secondary_preprocess.cpp`,
`deepstream_tiled_display_bin.cpp`, `deepstream_dsexample.cpp`,
`deepstream_secondary_gie_bin.cpp`, `deepstream_audio_classifier_bin.cpp`)
and the detector's and the tracker's bins (`deepstream_primary_gie_bin.cpp`,
`deepstream_tracker_bin.cpp`); and `WebRtcSignaling.cpp`. The manifest, the
pin's `APPLICATION_FILES`, the package's build file, which exports them,
`LICENSING.md`, the report.

1. Each of the thirteen gets its base's notice, the change comment and its
   `rebuilt` line, as unit 3's headers did. Its base is
   `src/apps/common/src/NAME.c` at the pinned commit.
2. `WebRtcSignaling.cpp` loses the tag (choice 5).
3. The residue script's lines for the fourteen go into the unit's
   description: by [the order](#the-order), 42 first-commit lines in six
   files, the 108 of `WebRtcSignaling.cpp`, and 9 earlier-only lines.
4. A line that an earlier release has and 9.2 does not is tried one at a
   time, in both configurations (choice 2), by the measure below.

Gate: each of the fourteen objects equal by `cmp` with `__LINE__` fixed, on
x86-64 and in the Jetson configuration. Then a normal build, in which the
outputs that hold one of the changed objects differ and no other does. The
ROCm set.

**As built**, on December 25, 2026: one commit for the thirteen, one for
`WebRtcSignaling.cpp`, and the documents after them. The measure came out as
planned, and no line took 9.2's text. What building it showed:

- **The two comments** are unit 3's, word for word, with the base's path on
  a line of its own. Each of the thirteen had the proprietary notice of
  eleven lines and has the sixteen lines of its base's notice, an empty line
  and the six lines of the change comment in its place, so every line below
  moves down by twelve. Nothing below a notice changed: the bytes are the
  bytes that were there.
- **`WebRtcSignaling.cpp`** lost its notice and the empty line after it and
  opens with its first `#include`, as the other first-party sources of its
  directory open. It is twelve lines shorter.
- **Each base is the file its source came from**, and not only the closest
  by runs. The first version of each of the thirteen, in the history behind
  the squash, is `src/apps/apps-common/src/NAME.c` of commit `c84a55097`:
  for eight of them 7.1.0's file of that name byte for byte, and for five
  that file with the owner's first changes
  (`deepstream_common.c`, `deepstream_c2d_msg_util.c`,
  `deepstream_osd_bin.c`, `deepstream_dsexample.c`,
  `deepstream_primary_gie_bin.c`). All thirteen carried 7.1.0's notice
  with its years. The file of the same name at the pinned commit, which
  upstream moved from `apps/apps-common/src` to `apps/common/src`, is the
  base, and it is the file the residue script finds closest.
- **The first commit here is a move, and the history before it agrees.**
  `c84a55097` (February 28, 2025) moved the thirteen out of the owner's
  earlier repository, which is private: what is cited from it here is
  commit ids, dates, paths and counts, and a reader without it cannot
  follow them. Each of the thirteen is byte for byte its file of the same
  name at `d5bbc1589` (February 27, 2025), the commit this repository
  pinned until the move. Each first appears there in its import of the
  SDK, `4585900` (November 28, 2024), as
  `deepstream/sources/apps/apps-common/src/NAME.c`, and for all thirteen
  the import's file is the 7.1 release's byte for byte. `82c0628`
  (December 29, 2024) moves them to `sources/` with the bytes they had. No
  commit between the import and the move changes a byte of the eight. Nine
  change the five, from December 15, 2024 to February 2, 2025: `407f80c`
  (`deepstream_common.c`), `8d5d6b5` (`deepstream_c2d_msg_util.c`),
  `81774f3` (`deepstream_osd_bin.c`), `929a7d2` and `640bfbc`
  (`deepstream_dsexample.c`), `ae58d68`, `c5a295a`, `ab2c34a` and
  `014b2ed` (`deepstream_primary_gie_bin.c`). All nine carry the owner's
  name. So what this plan calls a file's first version is the state the
  move brought, and the lines of it that no release has were written by
  those commits: of list 1's 41 lines in the thirteen that are of a file's
  own first version, 38 stand whole in the moved file, none of them in
  the import's file, and each first stands in its file after one of the
  nine. The other three are halves of two lines that `38b0229d8` (March 1,
  2025) broke in two here. Of list 2's 26 lines in the thirteen, 23
  likewise, and three are the fourth half and the two lines of a comment
  that another commit of that day wrapped. The lists were not reworked for
  this.
- **Whether `WebRtcSignaling.cpp` has a base** was asked again, after the
  commit that took its tag off and before the pull request was opened, because
  the review of unit 3 found a sample header's text in
  `deepstream_dsfieldmask.h`, the other file this plan had said has no file
  to be built on. Commit `4cab29871` split the file out of the sink bin,
  which descends from the sample's `deepstream_sink_bin.c`, and gave it
  the sink bin's notice. Its first version on master and the file as it is
  were read beside the sample's sink bin at the pinned commit and in 7.1.0,
  8.0.0 and 9.1.1, by whole lines with strings and comments kept, and by
  the longest stretch of tokens the two share when every name is replaced
  by one placeholder. Of the first version's 667 lines that are not empty,
  95 are lines a sample sink bin has: the eleven lines of the notice it was
  given, `(void)user_data;`, and 83 lines of any C file (`}` 64 times,
  `#endif` seven, `#else` five, `} else {` four, `return FALSE;` and
  `return TRUE;` three). No comment line of the sample stands in it but the
  notice's. The longest shared stretch is 18 tokens, where the sink bin
  itself, in that commit's parent, shares 610 with 7.1.0's sample and 343
  with the pinned commit's. None of its 22 functions has a name of the
  sample's eleven, and none of its string literals, 40 then and 56 now
  outside the viewer's page, is one of the sample sink bins' 111.
  Two passages follow a sample's shape and hold none of its lines. `Start`
  ends as the sample's `start_rtsp_streaming` ends: it unlocks the
  servers' mutex, announces the server in the sample's frame (`*** HStream:
  WebRTC preview signaling on ... ***` where the sample has `***
  DeepStream: Launched RTSP Streaming at ... ***`) and returns `TRUE`. And
  the message handler parses with JSON-GLib's calls in the order, and with
  the names `parser`, `data`, `size`, `error` and `object`, of the
  sample's `nvds_c2d_parse_cloud_message` (`deepstream_c2d_msg_util.c`
  86-99 in 7.1.0). That is also the library's documented idiom, and with
  every name abstracted the longest stretch the file shares with that
  sample file is 24 tokens, where this repository's own
  `deepstream_c2d_msg_util.cpp`, which descends from it, shares 904 with
  the pinned commit's and 953 with 7.1.0's.
  The 40 lines the script counts as the pinned commit's text in the file as
  it is are nine `#include` lines, the two ends of the page's raw string,
  seventeen lines that are `}`, `};`, `return;`, `return nullptr;` or
  `return FALSE;`, and twelve lines of
  GLib and JSON-GLib use (`json_parser_new`, `if (error) {`, `g_error_free`,
  `g_object_unref`, `g_clear_error`, and four `g_printerr` calls with this
  repository's messages). The script matches each in some file of the
  pinned commit, none of them the sink bin; six of the twelve are in the
  parse just named, and the script matches three of those in the sample's
  `deepstream_c2d_msg_util.c`. So the file holds no text that descends
  from the sample's sink bin, as far as these comparisons can tell, and it
  loses the tag with no notice, as planned. The owner's earlier
  repository, out of which the sink bin was moved here, has no file of
  this name in any commit of any branch, and
  no file of its tree mentions WebRTC, at the commit the move left or at
  the tip of its working line: the signaling server was written here.
  That choice is this plan's own, and the owner's to overrule: were it
  read the other way, the
  file would be rebuilt on `src/apps/common/src/deepstream_sink_bin.c`,
  with that file's notice and a `rebuilt` line.
- **How NVIDIA was measured.** `//...` was built at the unit's base from
  nothing, with no disk cache, in one output root on each host, x86-64 and
  natively on the Jetson with its Qt applications, and everything else was
  built on top of it in the same root: the fourteen sources' objects with
  `-D__LINE__=0` for those fourteen files alone, at the base and at the
  head, and then the head as it is built. After the base's build and the
  head's every output on disk was hashed, 8,897 files on x86-64 and 8,909 on
  the Jetson.
- **With `__LINE__` fixed** each of the fourteen objects is equal by `cmp`
  before and after, in both forms the build makes of it: 28 of 28, on both.
- **In the normal build** 38 outputs differ, the same 38 on both, and no
  other. 22 are the objects of the eleven sources that print a line number,
  in both forms. Ten hold one of them: the library's two archives, its
  shared object and the link to it, and six programs (`hstream-cli`,
  `hstream-ui`, `hstream-web-job`, `uri_playlist_switch_test`,
  `tiled_inference_fixture`, `tracker_reid_native_test`). 37 more archives,
  libraries and programs read the library, as the build declares inputs, and
  are identical. Six are the lists of files of the three tests that are
  given the pin's files, which name thirteen more. After the builds with
  `__LINE__` fixed, the head's build as it is ran 143 actions in each
  configuration, 74 of them in the sandbox.
- **Three of the fourteen print no line number**: `deepstream_perf.cpp`,
  `deepstream_streammux.cpp` and `WebRtcSignaling.cpp`. Their objects are
  the same bytes before and after in the normal build too, and at the base
  the same bytes with `__LINE__` fixed as without.
- **The 22 objects differ in immediates alone.** Each has the size it had,
  the same section table, and the same bytes in every section that holds no
  instructions: symbols, relocations, strings and unwind tables. 132
  instructions differ in each form, 264 in all: `mov $N,%edx` or `mov
  $N,%r8d` on x86-64 and `mov wN, #N` on the Jetson, each with a number that
  is twelve more at the head. The 132 instructions of a form load 131
  line numbers: one use, `deepstream_c2d_msg_util.cpp:50` (38 before the
  unit), is loaded twice, in both forms and on both processors. Each is a
  line of the base's source that prints it: 75 uses of
  `NVGSTDS_ERR_MSG_V`, 20 of
  `NVGSTDS_LINK_ELEMENT`, 17 of `NVGSTDS_WARN_MSG_V`, 16 of
  `NVGSTDS_BIN_ADD_GHOST_PAD` and one each of `NVGSTDS_INFO_MSG_V`,
  `GST_DEBUG` and `GST_CAT_DEBUG`. The largest is 425, far below where an
  immediate takes another instruction on either processor.
- **No action changed but the three tests' lists.** `bazelisk aquery` of
  `//...` at base and head, with a digest of each action's key, arguments,
  environment and the paths of its inputs: of 13,547 outputs on x86-64 and
  13,554 on the Jetson, 18 are made by another action, six each of
  `deepstream_pin_test`, `deepstream_pin_installed_test` and
  `deepstream_mux_copies_sdk_test`. No compilation and no link is asked
  anything else than before.
- **Residue.** The script, run on the 74 files of its list together, gives
  what [the order](#the-order) says: 42 first-commit lines in six of the
  thirteen, 108 in `WebRtcSignaling.cpp`, and the same counts before the
  unit and after it. The script emptied strings and measured no comment
  when this unit was merged, so the description has a second list, of what
  it could not see: 33 lines that stand in a file's first version and in no
  release once strings and comments are kept.
  [Unit 1b](#unit-1b-the-two-scripts-hardened) makes that list the
  script's, and it prints 32 of the 33: the 33rd is the comment `// Get
  capabilities` in `deepstream_common.cpp`, which the script takes for a
  release's by its two words. Five of the 33 differ from a release's
  statement in a string alone, 17 are comments, and eleven are lines of two
  statements of the detector's bin that the script counts as text found
  elsewhere in 9.2. 20 of the 33 are in the caps filter that the first
  version put into the detector's bin, four in `print_pad_properties` of
  `deepstream_common.cpp`, seven in `WebRtcSignaling.cpp`, and two are
  commented-out lines. 42 more lines of the detector's bin stand in its
  first version and in no release as whole lines, and are a release's
  statements laid out otherwise.
- **The second list's rule, as the unit's review settled it.** A line
  belongs when every token of it comes from a statement that the first
  version has and no release has, whether or not the line alone also
  stands whole in a release. The first form of the list compared whole
  lines and missed two lines of the caps filter's call for it:
  `G_TYPE_INT,`, which the first version had on one line with the argument
  after it and a later commit broke in two, and `0,`, which releases have
  as a line of their own. The unit's review found both. So a code line
  counts when the tokens of its statement, strings kept, stand in order in
  the first version and in no release. 285 lines of the thirteen are no
  whole line of their first version or of a release and belong to a
  first-version statement. The statement of 284 is a release's: they are
  the sample's statements as `clang-format` laid them out after the first
  version, and are set aside with the 42. The 285th is the first of the
  two.
- **What the two lists are not.** Together they are every line of the
  fourteen that comes from a statement or a comment which a first version
  has and no release has, as far as the comparison can tell. They are not
  every line the first changes added. Compared line by line with 7.1.0's
  files, the five changed first versions have 136 lines of their own: 38
  are in list 1, 23 in list 2, 42 are the lines set aside, nine are no
  whole lines of the head any more, and 24 are in neither list, because
  a release has the same statement, brace or comment: `return;`, `}`,
  `g_free(caps_str);`, `// assert(false);` and the like. And the 467 lines
  of `WebRtcSignaling.cpp` that its first commit carried in from the sink
  bin are in neither, because later commits wrote them there.
- **The second list was held against another count.** The review of unit 1
  counted such lines over all the measured sources by a rule of its own.
  Joined line by line for the fourteen, the five string lines are the same
  five, and every other difference is one of rule. That count takes only
  code lines that the script counts as a release's, so it has none of the
  seventeen comment lines: sixteen have no code, and the code of the
  seventeenth is counted as a later commit's. It reads a line by itself
  where this list reads it with its statement, so eight lines of the caps
  filter's `gst_caps_new_simple` call are a release's text to it, one of
  them but for its comment, and the two lines the review added are no
  candidates of its, because it takes whole lines of the first version
  that are no line of a release. And it has two `g_printerr` lines of
  `WebRtcSignaling.cpp` that this list leaves out: the file's first commit
  carried them in from the sink bin, where master's `8c5380100` had written
  them, so the history shows them being written.
- **Earlier only: nine lines, and none took 9.2's text.** Each line that
  has a text at the pinned commit was tried with it in its place: the
  library was built with `__LINE__` fixed, and the source's two objects were
  compared with the head's, on x86-64 and on the Jetson.
  `g_hash_table_insert(hashMap, sensorStr, &sensorId);` in
  `deepstream_c2d_msg_util.cpp` is 7.1's and 8.0's line, where 9.1 and the
  pinned commit allocate the value: with their three lines the function
  grows. `element_size = 1;` and `break;` after
  `case INT8:`, in the secondary detector's, the audio classifier's and the
  detector's bins, are lines the base has as they are, with `case UINT8:`
  before them: with that label the switch's table grows in all three. The
  last two, the first lines of the message "gpu-id: %u in primary-gie group
  is ignored", are 7.1's alone: 8.0 already dropped the message, so there is
  no text to take. All nine stay and are listed.
- **What holds a rebuilt source, and what does not.** `--check`, which the
  pin's test runs in every build configuration, holds that the source's
  first comment states Apache-2.0, that the comment after it names the
  base's path, that the tag is nowhere in the file, and that its `rebuilt`
  line and the pin's list name it. `--compare`, which is run by hand against
  a checkout of NVIDIA's repository and by no test, holds that the first
  comment is the base's first comment byte for byte and that the recorded
  hash is the base's. Neither held the rest of the second comment as this
  unit left the script: cut down to the path, it passed both.
  [Unit 1b](#unit-1b-the-two-scripts-hardened) holds the second comment's
  four lines in `--check`, and the notice's copyright line and paragraph.
  Neither holds that the base is the right file: a source given another
  file's notice, path and hash passes both.
  Both were tried on `deepstream_perf.cpp`. That each of the thirteen is
  built on the file it came from is the comparison above, made by hand.
  `WebRtcSignaling.cpp` has no line, so nothing holds it to carrying no tag
  but the licence check of a ROCm build, and only once a ROCm target names
  it.
- **Two bases are another text upstream now.** At the commit upstream's
  `v9.2.0` names now, `deepstream_streammux.c` sets one more property of the
  mux, and `deepstream_secondary_gie_bin.c` has a case for one more kind of
  detector. The other eleven bases are the same bytes at both, and every
  line records the pinned commit's file.
- **The report** states Apache-2.0 as their own notice for thirteen more
  rows, and follows those thirteen through the earlier releases now.
  `WebRtcSignaling.cpp` was the last tagged file that makes no row. No share
  moves. 18 of the 93 files it lists carry the tag.
- **The licence check of a ROCm build** reads thirteen more files for the
  pin's file group and passes. A scratch file group that names the fourteen
  passes it with the licence check as its only action; with the fourteen as
  they were it names all fourteen, and with `WebRtcSignaling.cpp` alone as
  it was it names that file. No ROCm target names `WebRtcSignaling.cpp`
  yet: its library stays NVIDIA-only, because nothing in an AMD build uses
  it.
- **The browser service's contract** is the same file at base and head, and
  so is the list of config checksums: it fingerprints none of the fourteen.
- **Performance.** The fourteen objects are the objects they were when the
  line number is held fixed, and where they differ as built, 132 moves of a
  constant into a register load another constant. No instruction is added,
  removed or moved, so nothing can run slower or take more memory, and
  nothing was measured on a GPU.

### Unit 6: the three application sources

Files: `C/deepstream_app.cpp`, `C/PipelineApp.cpp` and
`A/deepstream_dsfieldmask.cpp`, three of the four files both builds are to
compile, none of which carried a notice; the manifest, the pin's
`APPLICATION_FILES`, the two packages' build files, which export them,
`LICENSING.md`, the report.

1. Say what each of the three came from. No notice says it, and the table of
   [untagged files](#untagged-files-that-need-the-same-treatment) names for
   each the file that shares the most runs with it, which is another
   question.
2. Run the residue script on the three and put its ranges in the pull
   request. By this document's tables it gives 296 lines, 290 of them in
   `deepstream_dsfieldmask.cpp` and 6 in `PipelineApp.cpp`, and 294 as the
   script counts since [unit 1](#unit-1-the-manifest-and-the-tools), with
   36 earlier-only lines either way. The unit proceeds on the reading that
   the residue is the owner's (choice 1): the description lists every such
   line by file and line.
3. Each of the three gets its base's notice, the change comment and its
   `rebuilt` line, and is `Apache-2.0 AND GPL-3.0-or-later` (choice 3).
   Nothing below the notice changes.
4. A line that an earlier release has and 9.2 does not is tried one at a
   time (choice 2), and takes 9.2's text only where the measure stays
   equal.

Checks: `--check` with three more `rebuilt` lines. The count of files that
carry the tag does not move: none of the three carried it. The licence check
of a ROCm build reads the three for the pin's file group and passes. No ROCm
target compiles one of them.

Gate: each object of the three equal by `cmp` with `__LINE__` fixed, both
configurations, and in the normal build nothing differs but immediates. The
ROCm set.

**As built**, on December 25, 2026: one commit for the seven files of code,
which are the three sources, the manifest and three build files, the two
packages' and the pin's; one for the documents; and two more for the
documents after the unit's first review round. The measure came out as
planned, and no line took 9.2's text. What building it showed:

- **What each of the three came from.** `deepstream_app.cpp` is the sample
  application's `deepstream_app.c`. Its first version, `eb711b13f` of
  December 20, 2024, is DeepStream 7.1.0's file but for one line, where the
  name of a property differs inside a string. The file has been edited ever
  since and more than half of its code is still the sample's: 9,530 of its
  17,758 code tokens, 1,226 whole lines among them, stand in 55 blocks of
  forty tokens or more that the pinned commit's `deepstream_app.c` has with
  every string as written, and no line stands in such a block of a
  release's file that is not a `deepstream_app.c`.
  `PipelineApp.cpp` is the sample's `deepstream_app_main.c`. Its first
  version, the same commit's file of that name, is 7.1.0's but for four
  lines, each with a C++ cast added; `51e5c54d9` renamed it to `.cpp` and
  `464ae9ff3` to `PipelineApp.cpp`. Little of the sample is left in it: of
  11,235 lines, 36 stand whole in nine such blocks of the base, and 2% of
  its runs are the base's. The 826 lines the script finds elsewhere in 9.2
  are spread over 140 files, with no range longer than six lines, so no
  second sample gave it a block.
  `deepstream_dsfieldmask.cpp` has no file of its name in any release. It
  began as the sample's bin builder `deepstream_dsexample.c` with other
  names. Its first version here, `c84a55097` of February 28, 2025, is 936
  lines and fifteen functions. It opens with the 7.1 notice with the years
  2018-2024, which `deepstream_dsexample.c` has and `deepstream_dewarper_bin.c`
  has not; it has the sample's two comment lines word for word; and its
  builders for the stitcher, the field mask and the play tracker each hold
  39 of the 52 statements of the sample's `create_dsexample_bin` in the
  sample's order, with every string as written, once the sample's names are
  put to theirs. A fourth builder, for the video-prep element then and for
  the cropper now, holds 58 of the 76 statements of `create_dewarper_bin` in
  the same way. Those four are 351 of the first version's 936 lines. Four
  more of the fifteen hold text of the samples. `setup_rgb_nvvm_caps_filter`
  is the caps block of the two base builders made a function: its five calls
  are theirs, three of them token for token, and the earlier repository's
  `dbbd4af` of January 31, 2025 adds it with four statements of the builder
  that was the dewarper's. `create_hmimagemetamerger_bin` and
  `create_hmaudio_bin` keep the builders' frame, the `ret` and `done:` lines
  and the failure message: 9 of the 17 statements of the one and 19 of the
  102 of the other are `create_dsexample_bin`'s in order with no renaming.
  `link_elements` is the macro `NVGSTDS_LINK_ELEMENT` of the sample's
  `deepstream_common.h` written as a function. The other seven, which are
  the four ghost-pad helpers, `link_audio_pad_to_muxer` and the two pad
  callbacks, share with the builders only what any such function has:
  closing braces, `goto done;`, `return ret;` and one `gst_caps_unref`. The
  base's notice covers all of this text. That first version arrived by the
  move
  [unit 3](#unit-3-rebuild-the-models-headers) describes, and the owner's
  earlier repository shows the file being made. That repository is private,
  so a reader without it cannot follow what is cited from it. There commit
  `640bfbc` of December 22, 2024 creates the file as 87 lines, of which 82
  are lines of 7.1.0's `deepstream_dsexample.c` with `dsexample` put to
  `dsfieldmask`. The play tracker's builder comes the same day (`ef4f334`)
  and the stitcher's on February 15, 2025 (`136a686`), each as that builder
  with other names; the video-prep builder comes on December 29, 2024
  (`014b2ed`) and is made the dewarper's builder with other names on January
  3, 2025 (`ca61aad`). Thirty-eight commits there write the file and one
  moves it, and what they leave on February 27, 2025 is byte for byte this
  repository's first version. The other two files are there as well. The
  import of November
  28, 2024 (`4585900`) holds both as 7.1.0's files. Two commits of December
  15, 2024 leave one line of `deepstream_app.c` other than 7.1.0's, and the
  second (`929a7d2`) is byte for byte this repository's first version. No
  commit there changes `deepstream_app_main.c`, so the four casts came with
  this repository's first commit of the file.
- **`deepstream_dsfieldmask.cpp` is built on
  `src/apps/common/src/deepstream_dsexample.c`. That is this plan's choice,
  and the owner's to overrule.** The table of
  [untagged files](#untagged-files-that-need-the-same-treatment) names
  `src/deepstream_dewarper_bin.c` beside it, and the report still does:
  that is the file of the pinned commit that shares the most runs of ten
  tokens with it, 4% of its runs, because the dewarper's builder is the
  longer one and a changed name ends every run. The script did too when
  this unit was merged. Since
  [unit 1b](#unit-1b-the-two-scripts-hardened) it measures the file against
  the base this line records and names the dewarper's builder beside it as
  the closest file. It is not the file this one began as. The file's first
  form was the example's builder alone, and three of the four functions
  that follow a sample follow that builder. By
  this plan's own rule a file that descends from a sample is rebuilt on its
  counterpart. A line of the manifest names one base, and both files open
  with the same sixteen lines at the pinned commit, byte for byte, so the
  notice the file opens with is the same under either. What the choice
  decides is the path that the second comment and the manifest's line name.
  It is not one of the ten choices and was not made on the owner's word.
- **The two comments.** Each of the three opens with its base's first
  comment as the pinned commit has it, byte for byte, sixteen lines; an
  empty line; the comment of six lines that the rebuilt headers have, with
  the base's path on a line of its own; and an empty line. That is
  twenty-four lines ahead of a file that had no notice, so every line of the
  three stands twenty-four lower than it did. Nothing below changed: the
  commit's diff of each source is those twenty-four lines.
- **How NVIDIA was measured.** As in units 2 and 3: `//...` in one clone and
  one output root with no disk cache, the unit's base built from nothing and
  the unit's commit on top of it, on x86-64 and natively on the Jetson with
  its Qt applications, and every output on disk hashed after each, 8,897
  files and 8,909. 25 outputs differ, the same 25 in both. Six are the lists
  of files of the three tests that are given the pin's files, which name
  three more. Nineteen are what a compiler or a linker makes of the three
  sources: nine objects, four archives, two shared objects and the two links
  to them, and two programs, `hstream-cli` and `pipeline_graceful_stop_test`.
  Of the 51 linked outputs below those objects the other 41 are programs
  and tests that take no code of the three, `hstream-ui` and
  `hstream-web-job` among them, and each is the file it was. The build
  declares one of the three as an input of twelve compilations. `//...`
  builds nine; the other three are position-independent variants of a
  program's objects that nothing asks for. On x86-64 the manual test binary
  `configurator_guard` compiles two of the sources once more, which makes
  eleven objects there.
  With `__LINE__` fixed at 0 for the three sources and for no other file,
  the objects of base and head are equal by `cmp`: eleven of eleven on
  x86-64 and nine of nine on the Jetson.
  In the normal build each pair of objects was read section by section, and
  instruction by instruction where an executable section differs. Every
  section that is not executable is the same bytes, the symbol table among
  them, so no function moved or changed its length. On x86-64, 100 of the
  12,193 instructions of `deepstream_dsfieldmask.o` differ, 88 of the 8,069
  of `deepstream_app.o` and 18 of the 161,346 of the program's
  `PipelineApp.o`: each at the same address, with the same length, mnemonic
  and relocation, in one immediate operand that is 24 larger. On the Jetson
  it is 103 of 11,479, 88 of 8,616 and 18 of 148,865, each a `mov`. Those
  are the lines the sources' messages print. The programs and shared objects
  linked from those objects differ in the same instructions and in their
  build identifier, the note `.note.gnu.build-id`, and in nothing else.
- **A control.** A scratch commit, never part of the branch, is the base
  with twenty-four empty lines ahead of each of the three sources and
  nothing else. Its normal build makes the head's objects, byte for byte,
  and each of its outputs is the head's but for the six lists. So the
  head's build is the build of the base's code moved down by twenty-four
  lines.
- **`assert`, and the cross toolchain.** `-D__LINE__=0` does not reach an
  `assert`: in C++ glibc's macro takes its line from `__builtin_LINE()`. The
  x86-64 build and the Jetson's native build define `NDEBUG` when they
  optimise, so the fourteen `assert` calls of `PipelineApp.cpp` and
  `deepstream_dsfieldmask.cpp` are in none of the objects measured above.
  The cross toolchain (`toolchains/jetson/BUILD.bazel`) does not define it.
  Its sysroot is on `meshy` alone, and no cross build was made for this
  unit. What one would show was tried in both configurations with the three
  sources' asserts compiled in (`-UNDEBUG` for those three). With `__LINE__`
  fixed, the objects of the two sources that assert differ between base and
  head, in nine and in four `mov` instructions whose immediate is 24 larger,
  on x86-64 and on the Jetson alike. With `__builtin_LINE()` fixed as well
  (`-D__builtin_LINE()=0`) every object is equal. A later unit that compares
  such a source where `NDEBUG` is not defined needs both definitions.
- **Who reads those line numbers.** Nobody. The three print a line through
  `NVGSTDS_ERR_MSG_V`, `NVGSTDS_WARN_MSG_V` and `NVGSTDS_INFO_MSG_V` of
  `deepstream_common.h` (`** ERROR: <function:line>: `), through the macros
  `deepstream_dsfieldmask.cpp` makes like them, and through an `assert`
  where one is compiled in. `deepstream_app.cpp` also hands its line to
  GStreamer, in one `GST_CAT_DEBUG` and two `GST_ELEMENT_ERROR`, so the debug
  text of such a bus error names a line twenty-four larger. No file of this
  repository and none of HockeyMONWeb's matches either shape: the readers of
  the runner's output anchor records of their own, and where a message is
  kept it is kept as text.
- **Residue.** The script, run on the 72 files of its list together, gave
  the same counts at the head as at the base when this unit was merged,
  with every line of the three twenty-four lower. That was the script that
  chose a file's base by its runs. Since
  [unit 1b](#unit-1b-the-two-scripts-hardened) the row of
  `deepstream_dsfieldmask.cpp` is measured against `deepstream_dsexample.c`:
  3% of ours and 59% of theirs for 4% and 59%, 241 lines in the base and
  240 elsewhere in 9.2 for 235 and 246, and the other three counts as they
  were. The first-commit lines are the same: 294, 290 in
  `deepstream_dsfieldmask.cpp`, 4 in `PipelineApp.cpp` and none in
  `deepstream_app.cpp`. This document's tables have 296. Two `#include`
  lines of `PipelineApp.cpp` and one of `deepstream_dsfieldmask.cpp` are in
  a header under the pinned commit's `includes/`, which the script reads
  with `--upstream` and the tables did not, and one line of
  `deepstream_dsfieldmask.cpp` comes in by the script's whole-line rule. Of
  the 290, 278 are in the file's own first version and 12 in the first
  version of `deepstream_dsfieldmask.h`. The list over-counts. A line is
  listed when a run of ten of its tokens is in a first version and in no
  release, so a listed line can hold text that a later commit wrote, and a
  release's text too: by `git blame -w -M` through a graft of the history,
  134 of the 290 were last written by 51 later commits. The script's tokens
  are single characters of punctuation, so `; ppc << "" << config->` is a
  run of ten tokens of the first version, and each later line that adds one
  more such setting is listed. In three groups: 20 are lines of a
  sample's bin builder with the names changed, 17 of `deepstream_dsexample.c`
  and 3 of `deepstream_dewarper_bin.c`; 45 are whole lines the pinned commit
  has, `}` nineteen times among them; and 225 are the rest, most of them in
  the functions that follow no sample. The four lines of `PipelineApp.cpp`
  are in the first version of `deepstream_source_bin.cpp`, and a commit on
  master wrote them, `d00c285f0` of August 15, 2026: nothing that no release
  has is left of the file's own first version. "First commit" means the
  move for `deepstream_dsfieldmask.cpp`: the earlier repository's history
  shows those lines being written from December 22, 2024 on, on top of the
  renamed sample. The list was not reworked from it.
- **The second list.** The script emptied strings and read no comment when
  this unit was merged. A second list holds first-version text that no
  release has as written and that the script therefore counted as a
  release's or as a later commit's. [Unit 1b](#unit-1b-the-two-scripts-hardened)
  makes such a list the script's. Of `deepstream_dsfieldmask.cpp` it prints
  37 of the 60 code lines below, the 30 comment lines with line 1200 among
  them, and one line more, 999, which it counts as a later commit's. Of the
  23 it lacks, 22 stand in first-version statements that a later commit
  changed: 13 lines of a caps call whose last argument was renamed, 8 of a
  `gst_bin_add_many` call in which two were, and line 100, of a call that
  was changed and moved. Each is by itself text a release has, and the
  script finds a statement only where it stands in the file token for
  token; the second pass below paired statements by their likeness. The
  23rd, line 660, opens a call that master wrote on June 7, 2026, which
  that pass paired with a call of the first version: the script is right to
  lack it. It prints line 2248 of
  `deepstream_app.cpp`, and nothing of `PipelineApp.cpp`. The list below
  was made in two passes. The first takes whole lines of the head that
  stand whole in the file's first version and in no file of the pinned
  commit, 7.1.0, 8.0.0 or 9.1.1. The second reads by tokens across line
  breaks: a statement of the first version, of three tokens or more, that no
  C or C++ file of those releases has is taken, the head's statements are
  paired with such statements, and a head line all of whose code tokens come
  from them is found; and it reads the head's comments as code, for a
  statement that a later commit turned into a comment. A line belongs to
  the list by its statement: a piece of a first-version statement that no
  release has is listed where a release has the piece's own tokens too, as
  it has `NULL);`. Together the passes give, beyond the script's list: in
  `deepstream_dsfieldmask.cpp` 60 code lines, 29 of which differ from a
  release's line only inside a string and 26 of which are such pieces, of
  five statements; 30 comment lines, one of which, line 1200, is a statement
  of the first version that a later commit turned into a comment; and 42
  lines set aside, 33 of them a release's statement laid out otherwise. In
  `deepstream_app.cpp` one line, 2248: the one line in which
  the first version differs from 7.1.0. In `PipelineApp.cpp` none: each of
  the four statements to which its first version added a cast stands, with
  the cast, in another file of a release. The description has the list and
  says what its rule cannot tell.
- **Earlier only: 36 lines, and none takes 9.2's text.** 3 are in
  `deepstream_dsfieldmask.cpp`, 24 in `PipelineApp.cpp` and 9 in
  `deepstream_app.cpp`. 31 match by chance a file of 7.1 or 8.0 that this
  code never came from and that 9.2 no longer has, the audio samples and
  templates and an older mux library among them, or are the test
  `#if defined(__aarch64__) && !defined(AARCH64_IS_SBSA)`. Five are the
  base's text as 7.1 had it where 9.2 reads otherwise: the condition of the
  latency measurement in `PipelineApp.cpp`, two lines; and three places of
  `deepstream_app.cpp`, a print that 9.2 puts inside a condition, an
  `} else {` ahead of which 9.2 sets one more property, and a condition to
  which 9.2 adds a member this application's configuration does not have.
  Each place got 9.2's text, one at a time, and the application was built
  in both configurations with `__LINE__` and `__builtin_LINE()` fixed and its
  objects compared with the head's. Three change an object and the fourth
  does not compile, the same on x86-64 and on the Jetson. So all 36 stay,
  and the description lists them.
- **The licence check of a ROCm build** reads three more files for the
  pin's file group, passes, and refuses the group by name when one of the
  three is given the proprietary notice. A scratch file group that names
  the three passes it. The only target of a ROCm build that names one of
  the three is the pin's file group, which compiles none.
- **What holds a rebuilt file, and what does not** is as
  [unit 3](#unit-3-rebuild-the-models-headers) says, and one of its limits
  shows here: `deepstream_dsfieldmask.cpp` declared built on
  `deepstream_dewarper_bin.c`, in its line and in its comment alike, passes
  every mode of the check. That its base is the right file is kept by this
  section and by review. `clang-format` with this repository's style leaves
  the two comments as they are in all three.
- **The report** states Apache-2.0 as the own notice of the three rows,
  which read `none recognised` before, and gives each twenty-four more
  lines. The row of `PipelineApp.cpp` has two more besides, 11,235 where
  master's report says 11,209: master's file gained two lines after its
  report was last made
  ([https://github.com/cjolivier01/HockeyMONStream/pull/719](https://github.com/cjolivier01/HockeyMONStream/pull/719)),
  and the report here is the script's at this tree. No share moves. It
  names `deepstream_dewarper_bin.c` as the closest file of
  `deepstream_dsfieldmask.cpp`, as before: the report measures runs, and
  the manifest records what a file is built on.
- **Performance, and what does change for NVIDIA.** In the objects of the
  three sources, 206 instructions on x86-64 and 209 on the Jetson load a
  line number that is 24 larger, for a message. Every other instruction and
  every byte of data in them is what it was, and what is linked from them
  differs besides only in its build identifier. Nothing can run slower or
  take more memory for that, and nothing was measured on a GPU.
  The messages of the three sources name lines twenty-four larger.
  `LICENSING.md`, which a package installs as its `copyright`, lists the
  three.

### Unit 7: the structural files

Files: `configs/ds_hockey_app_config.yaml`,
`configs/ds_hockey_configure_stitching.yaml`, the manifest, the pin's
`APPLICATION_FILES`, `bazel/licence.bzl`, `src/apps/hstream-cli/Makefile`,
`LICENSING.md`.

1. Each of the two files opens with its base's notice and then the change
   comment, as `#` lines, and gets its `rebuilt` line and its label in the
   pin's list. `configs/BUILD.bazel` exports both already. Nothing below the
   comments changes: no key, no value, no order, no empty line.
2. `TAGGED_ALLOWED` loses its one entry in the same commit, because the
   licence check fails a ROCm build on an exception whose file is not
   tagged.
3. The sample's Makefile is removed.
4. The description lists the residue: by this document's table the 4 lines
   of the first file, and as [unit 1](#unit-1-the-manifest-and-the-tools)'s
   script counts also 15 of the second.

Checks: `--check` with two more `rebuilt` lines. The licence check of a ROCm
build with no exception. The count of files that carry the tag.

Gate: the two files are the documents they were, by the application's parser
and by PyYAML; the configurator comparison of
[the reference run](reference-run.md#native-configurator-comparison) is
equal; no output of an NVIDIA build that a compiler or a linker makes
differs; the packaged trees are equal but for the two files' comments. The
twelve ROCm targets that name the first file build, both AMD runners load
it, and the ROCm set passes.

**As built**, on December 25, 2026: one commit for the two files with the
manifest, the list and `TAGGED_ALLOWED`, one for the Makefile, one for a
licence file the package lacked, and the documents; then, after the unit
was first read by others, a third comment in each file and corrections to
these documents. No key or value changed, and the measures came out as
planned. What building it showed:

- **The comments.** Each file opens with the first comment of its base as
  the pinned commit has it, byte for byte: 14 `#` lines where the
  proprietary notice had 11. An empty line follows, and then the comment
  [unit 3](#unit-3-rebuild-the-models-headers)'s headers carry, in the same
  words, as four `#` lines with the base's path on a line of its own. A
  third comment follows that, of three lines in the first file and two in
  the second: where the file's text began, which is not the file the second
  comment names. Every line below moves down by twelve in the first file and
  by eleven in the second. Unit 1's `--check` reads a YAML file's comments
  as runs of `#` lines, holds the first two and accepts a third, and needed
  no change.
- **One base for both.** The residue script, which chose a file's base by
  its lines when this unit was merged, chose
  `src/apps/sample_apps/deepstream-test5/configs/test5_dec_infer-resnet_tracker_sgie_tiled_display.yml`
  for both files, and since [unit 1b](#unit-1b-the-two-scripts-hardened) it
  measures both against that file because their lines record it, and finds
  no closer one: of the pinned commit's 729 configuration files it has the
  most of each one's lines, 55 of the first file's 179 distinct lines and 17
  of the second's 68, where the next file has 52 and 16. It is the file this
  document names for the first. The second was made as a copy of the first,
  by `37ac5704e` of March 6, 2025, so it is built on the same file. The
  manifest has two lines with one upstream path and one hash, which unit 1
  allows. The file is the same bytes at the pinned commit and at the commit
  upstream's `v9.2.0` names now.
- **Where the first file came from.** Not from that file. An SDK installs
  sample configurations under `samples/configs/deepstream-app/`. The
  repository the manifest names holds no such directory at the pinned
  commit, and the releases' `sources` do not either, so neither the manifest
  nor the residue script can name one of them. The file began as a copy of
  the one DeepStream 7.1.0 installs there as
  `source4_1080p_dec_infer-resnet_tracker_sgie_tiled_display_int8.yml`. The
  file's first version, `f56468fd9` of November 28, 2024, is that sample
  with 10 of its 166 lines changed and 17 put in their place. It has 72 of
  its 78 distinct lines from the sample, where the test5 file has 58, and it
  opens with the sample's notice byte for byte: the proprietary notice both
  structural files carried until this unit. The 7.1.0 tree that was read
  stands on one development host beside 9.2.0; no package owns it there any
  more, so its file is held to no checksum. DeepStream 9.2.0 installs the
  sample's successor as
  `source4_1080p_dec_infer-resnet_tracker_sgie_tiled_display.yml`. Its
  notice is Apache-2.0, by its `SPDX-License-Identifier` line. Below the
  notices the two differ in three engine file names, `int8` in 7.1.0 and
  `fp16` in 9.2.0, and in one comment line that 9.2.0 adds; the 9.2.0 sample
  has 70 of the 78.
- **The owner's earlier repository says the same.** It is private, so a
  reader without it cannot follow this; commit ids, dates, paths and counts
  are all that is taken from it. Its import of the 7.1 SDK tree, `4585900`
  of November 28, 2024, holds `hockey.yml` in that sample directory beside
  the sample: 71 of its 78 distinct lines are the 7.1.0 sample's, it opens
  with the sample's notice, and no later commit there changes it. This
  repository's file was committed two hours before that import, and 73 of
  its 78 distinct lines are `hockey.yml`'s. So the two are copies of one
  working file made from the sample, and no commit of the earlier repository
  carries the file over: its first commit here is not a move, as it is for
  the application's sources. `f56468fd9` is the commit that adds the file:
  the second of the 1,609 commits that follow the DeepStream-Yolo history
  this repository began from, twenty minutes after `73c646329`, and the
  202nd of the history's 1,809 counted from its root.
- **The recorded base is this plan's choice, and the owner's to overrule.**
  The manifest records the test5 file, and each file's second comment names
  it, although the first file did not begin as that file. The reason: a
  `rebuilt` line can record only a file of the pinned commit, whose hash the
  check then holds, and the sample the file began as is in no commit of
  NVIDIA's repository: none of the 430 commits of its 22 refs, as cloned on
  December 25, 2026, holds a sample directory. The test5 file is the closest
  file the commit has, and it is the same configuration as the test5 sample
  keeps it, so its notice is the one a file built on NVIDIA's published text
  can carry. This is not one of the ten choices and was not made on the
  owner's word. The alternative is his: to record no base of the commit for
  these two files, and to take them out of the manifest and give them the
  notice of the installed 9.2.0 sample, which nothing in the repository
  could then hold to its source. So that the files' own words and these
  documents agree, each file's third comment says where its text began, and
  `LICENSING.md` has the account.
- **The four lines are NVIDIA's sample text, not the owner's.** The script
  gives the first file four first-commit lines, at 590, 596, 600 and 606
  now: the engine files and config files of the sample's two secondary
  detectors, which are off. All four are lines of the 7.1.0 sample as they
  stand, its lines 146, 152, 156 and 162. So
  [choice 1](#the-ten-choices-and-how-they-were-made)'s reading of these
  four as the owner's text does not hold. Two of them, 596 and 606, the
  config files' names, are lines of the 9.2.0 sample too.
- **Two lines are an earlier release's and not 9.2's, and stay.** Lines 590
  and 600 of `configs/ds_hockey_app_config.yaml`:
  `model-engine-file: ../../models/Secondary_VehicleTypes/resnet18_vehicletypenet_pruned.onnx_b16_gpu0_int8.engine`
  and
  `model-engine-file: ../../models/Secondary_VehicleMake/resnet18_vehiclemakenet_pruned.onnx_b16_gpu0_int8.engine`.
  They are 7.1.0's text. No file of the pinned commit, of the 8.0 and 9.1.1
  `sources` or of the installed 9.2.0 tree has them: 9.2.0's sample has
  `fp16` where they have `int8`. The script counts them as first-commit
  lines and none as earlier only, because it reads no sample directory.
  Given each release together with the sample configurations it installs,
  the same script counts the two as earlier only, of 7.1.0, and leaves the
  first file no first-commit line at all: the other two of the four are the
  9.2.0 sample's lines as they stand, and that sample is then the base the
  script names. By [choice 2](#the-ten-choices-and-how-they-were-made) such
  a line takes 9.2's text where NVIDIA's result stays equal, and stays where
  it would not. Here 9.2's text would change the resolved configuration, at
  its lines 715 and 724 in the standard profile, which this unit's measure
  forbids. So the two stay as they are and are listed as earlier only, here
  and in the unit's description. They are the names of the engine files of
  two detectors that are off. A later change that may alter the resolved
  configuration can take 9.2's text for them.
- **The second file's fifteen.** Fourteen were written into the first file
  by commits between January 3 and March 2, 2025, before the copy, and one,
  `configure-only: 1`, is new with the copy. Every one of those commits is
  this repository's: the earlier repository holds no version of either file
  but `hockey.yml`. With the installed samples read the script counts
  thirteen: `num-surfaces-per-frame: 1` and `num-output-buffers: 4` are
  lines of a sample that both SDKs install.
- **Comments, which the script does not measure.** A configuration file is
  measured by its lines that are not comments, each whole with its value, so
  no line that says something is left out, and every line that begins with
  `#` is. Since [unit 1b](#unit-1b-the-two-scripts-hardened) the script's
  second list has a configuration file's comment lines that say something,
  that stand in its first version and that no configuration file of a
  release has as a comment: eight of the first file, which are the five
  here and the three the description sets aside, and 68 of the second,
  which are 62 of the description's 68 and the six it sets aside. A line
  set aside is a release's line behind a `#`, the same text once the `#` is
  taken out, and no release has it as a comment. The six of the
  description's 68 that the script leaves out are rows of `#` alone, which
  say nothing. Five comment lines of the first file stand in its first
  version and in no file of the pinned commit or of the three earlier
  releases' `sources`: four of them are lines of the 7.1.0 sample itself,
  and one, `# width: 2048`, is in no file of NVIDIA's that was read. The
  second file has 68 such lines: two were in the first file's first
  version, and 66 were written into the first file by later commits before
  the copy. The unit's description lists all of them.
- **Nothing below the comments changed.** The bytes below the three comments
  are the bytes that were below the old notice. yaml-cpp, the parser the
  application loads the file with, gives the same nodes in the same order
  with the same tags, styles and scalars, each twelve lines lower in the
  first file and eleven in the second: 573 nodes for the first file and 191
  for the second, and the same emitted document. PyYAML gives the same
  tokens, the same node graph and the same values, key order included.
- **The configurator comparison is equal.** `scripts/configurator_guard.py`
  on the RTX 4090, with the reference calibration and its fourteen chapters:
  the base twice and then the head, each in the standard and in the low
  memory profile, with a setting it accepts and one it refuses. All twelve
  launches agree: the resolved configuration is the same file in base and
  head, 1,575 lines in the standard profile and 1,588 in the low one, and so
  are the generated inference and tracker configurations, the ordered
  `HSTREAM_` records, the exit statuses and the inventories of the game and
  output trees. The guard binary is the same file at both commits. With one
  value of the head's file changed, the comparison fails and names the
  resolved configuration.
- **It reads the first file only.** The guard starts the application with
  one configuration file. The second file is read by a two-stage launch, and
  one was made with both files when the unit was read by others: the
  document resolved for stage -1 is the same bytes from the base's second
  file and from the head's, 1,361 lines.
- **The guard could not compare the base with itself.** It makes a launch
  repeatable by pointing the detector's parser at a fixed private copy in
  `config_infer_yolov8_hockey.yaml` and its FP16 file. Since `21a134a7f` of
  December 6, 2026 the baseline's detector is
  `config_infer_yolov8m_hockey_roles.yaml`, which the guard does not pin, so
  its second launch of the base differs from the first in the parser's path,
  which holds a process id. For this unit both config directories were given
  the same pin in the two hockey-roles files before the guard read them, and
  nothing else. The guard's script is not changed here. The pin takes
  nothing from the comparison's worth: it is the same text in both
  directories, a changed value still fails the comparison, and without the
  pin the base differs from the head exactly as it differs from itself, in
  that process id and the digest it feeds.
- **How NVIDIA was measured.** As in units 2 and 3: `//...` at the unit's
  base from nothing with no cache, then each commit on top of it in the same
  clone and output root, on x86-64 and natively on the Jetson with its Qt
  applications, and every output on disk hashed, 8,897 files and 8,909.
  Nothing a compiler or a linker made differs for the two files, the
  manifest, the list or the Makefile. Six outputs do, the same six in both
  configurations: the lists of files of the three tests that are given the
  pin's files, which name two more. A configuration file is data: no
  compilation, link or rule's command reads either one. Each is an input of
  runfiles trees and of Python zips that are not built, and of nothing else:
  23 trees and 4 zips for the first, 4 and 3 for the second. A runfiles tree
  is links to the sources. The step that patches the SDK's mux reads the
  manifest, ran again and made the same six files. The commit for the
  package's licence file changes a test's source, and with it that test's
  object and program and nothing else. A query of every action of `//...`
  before and after says the same from the other side: 18 of 13,547 outputs
  on x86-64, and 18 of 13,554 on the Jetson, are made by an action whose
  description changed, all of them the runfiles of those three tests. The
  third comment came after these builds and nothing was built again for it:
  it changes the two files, which no action reads but those trees and zips.
- **The packages.** The desktop package was built for Ubuntu 24.04 and for
  26.04 at the unit's base and at its first documents commit, as a
  deployment builds it, in build caches of the comparison's own: the base
  from nothing, the head on top of it. The head's build ran one action again
  in the sandbox, the step that patches the SDK's mux, and took every
  compilation and link from the base's. Unpacked, a package has 429 files at
  the base and 430 at the head. In each release 424 of them are the same
  bytes at both commits, the 14 programs and 9 libraries among them. Five
  differ and one is new, the same six in both releases: the two
  configuration files, by comment lines alone and as the same documents; the
  copyright file, which is `LICENSING.md`; the licence file this unit adds;
  the control file's version, commit, epoch and installed size; and the
  commit the installed web contract records. The package has no checksum
  list of its files. So "the packaged trees are equal but for the two files'
  comments" holds with those named additions. Staging rewrites one model
  path in each of the two files, at the base and at the head alike. The
  third comment came after these packages: a package built now has the two
  files with four and three comment lines more, and the copyright file as
  `LICENSING.md` reads now. No Jetson package was built: its builder keeps
  one build root on the Jetson that every deployment shares, and the same
  script stages the same files there.
- **The browser service's contract does not move.** It was expected to: it
  carries checksums of installed configs. It fingerprints `baseline.yaml`
  and the sixteen detector inference files, and lists the seven scoreboard
  layouts with them, and neither structural file. Generated from the base
  and from the head with one revision string, the contract and its checksum
  list are the same bytes, and HockeyMONWeb's own check passes against both.
  The web repository is not changed.
- **The licence check has no exception.** `TAGGED_ALLOWED` is empty, and the
  mechanism stays. Thirteen ROCm targets name the first file: the twelve the
  exception listed, and the pin's file group, which alone names the second.
  All of `//...` builds under ROCm with the check, and a scratch file group
  that names the two passes it and is refused, with both files named, when
  the two are put back as they were. Built on unit 3, the unit left 34
  tagged files of 37. It lands after units 4 and 5, where it leaves 5 of 8:
  `deepstream_sink_bin.cpp` and `deepstream_source_bin.cpp` of
  `src/apps/apps-common`, `src/gst-plugins/gst-fieldmask/gstdsfieldmask.cpp`,
  and the dewarper's two sample configs, `config_dewarper_action1.txt` and
  `config_dewarper_null.txt` under `configs/deepstream/`. Those are the five
  this document counts.
- **Both AMD runners load the file.** The standard ROCm CLI opens
  `configs/ds_hockey_app_config.yaml` once and
  `configs/amd_streaming_archive.yaml` not at all, under its default runner
  and when `HSTREAM_AMD_PROGRAM_RUNNER` asks for the shared graph, and plays
  the pair it is asked for on the Radeon 780M. The lifecycle harness's
  one-pair case passes for both.
- **The Makefile** named `apps-common/src` and `apps-common/includes`,
  directories this repository does not have, and a DeepStream 7.1
  installation. No build file, script, package or test names it, and no glob
  takes it. Removing it changes no output and no action.
- **A licence file the package lacked.** The package installs `LICENSING.md`
  as its copyright file. Since unit 2 that file says the application's
  replaced and rebuilt files are under Apache-2.0 and names
  `third_party/deepstream/LICENSE` for the text, and the package carried no
  such file. With this unit the package ships such files as they are, the
  two configs, so `scripts/make_deb.sh` installs that licence file beside
  the copyright file, under the path it is named by, as the two MIT notices
  already are, for the desktop and the Jetson packages alike. The packaging
  policy test holds the script's text: it fails when that command is removed
  or its destination changed, and it cannot tell a command that is there and
  disabled. That the file is staged is what the unpacked packages show. The
  Windows installer's bootstrapper installs `LICENSING.md` too and is not
  changed here.
- **Performance.** Every object, archive, library and program an NVIDIA
  build ships is the file it was, on x86-64 and on the Jetson. The two files
  are the documents they were, and the application resolves the same
  configuration from them. So nothing can run slower or take more memory,
  and nothing was measured on a GPU for speed.

### Unit 8: the session comparison

Built, and described on [its own page](session-comparison.md). This is what
the eleven units that take the application gate have from it.

Files: `scripts/session_comparison.py`, the table
`scripts/session_normal_form.yaml`, the sixteen sessions of
`scripts/sessions/`, `scripts/session_comparison_test.py` with its stand-in
application, the text kept for each session and the recordings kept under
`scripts/session_comparison_testdata/`, `scripts/BUILD.bazel`, the page. No
source of the application.

1. `record` starts the build's own `hstream-cli` as its child on a private
   copy of the reference game and runs a session against it: waits, each
   with a deadline, and what to send or signal after each. In the twelve
   sessions with `desktop: true` it names itself in `HSTREAM_UI_PARENT_PID`,
   which is what makes the application speak the desktop's protocol. It
   gives the application a home of its own, new for every recording,
   private settings, state, cache and output directories and an environment
   built from nothing: nothing of the caller's home is named to it. What
   the application needs from outside comes as seeds, each given by its
   path, listed before and after every run and only read: the game's state,
   the chapters, the models and an engine cache. **The recorder alone names
   the game, and a session file is held to a schema.** The schema is every
   key a file may have and every value a key takes, each a closed
   vocabulary and as narrow as what the application takes;
   `scripts/session_comparison.py schema` prints it, the test keeps its
   text and reads the page's copy, and a file with anything else is refused
   before anything starts. A file is written in a small part of YAML, which
   the tool reads from the parser's events: an anchor, an alias, a merge
   key, a tag, another spelling of a flag or a number, a key written
   `? key` or a value on the line after its key is refused in one line,
   with its line and column, before it is followed or built, and everything
   in a file has a bound. One function compiles every pattern the tool is
   given, and refuses in one line what Python's compiler raises or warns
   of. A session's arguments are a list of
   options the tool holds by name, none of which takes a path, and three
   launch preferences; every spelling of the game's option and every other
   option is refused.
   What a session sends is one key of a list or one command of a list with
   each argument of its kind, none of them a path or free text, and the
   recorder writes it in one spelling: the application's two commands that
   take a path are not on the list. The recorder checks the command line
   it built and where its private game leads before it starts the
   application, and reads the fixture's listing before and after the run. It
   keeps the whole output, what the run did to the game's state and beside
   it, what it left in its directories, and how many processes it had to
   end. The game is made again from its fixture before every run. When a
   session ends, the recorder ends the application's process group, and
   what the application left in a session of its own, which the kernel
   hands to the recorder as it does to the desktop's process guard. A
   recorder that is told to end by a signal only notes it where it comes,
   stops the application, writes the recording with the steps it did not
   come to, and then ends. A recorder that is killed outright runs no code:
   the kernel ends the application with it, which the recorder asks for when
   it starts it, and each recording has a guard, a process of its own that
   holds a pipe from the recorder and ends what the recording started when
   the pipe closes unannounced: a helper in the application's own group or
   in a session of its own, and in a desktop launch an application that
   refuses SIGTERM or was stopped. A guard signals a process only if it
   holds the recording's mark or is in the application's process group, and
   started no earlier than the guard itself. Every signal leaves the tool
   through one function, and a list of a recording's processes only says
   where to look: the function reads of its target that it is the
   recording's and no older than the guard, and refuses a number that can
   be no recording's, the tool's own process and its parent among them.
   What a recorder killed together with its guard can leave all the same,
   the next recording names and refuses to record beside. A helper that the
   application gives a session and an environment of its own carries
   neither the mark nor the group: a killed recorder leaves it, and the
   next recording does not name it.
2. The sessions, one file each: `bounded-run`, `archive`, `keys` (`q`, `p`
   and `r`, each at its byte), `clean`, `backend`, `version`,
   `runtime-info`, `low-memory`, `seek`, `mute`, `source-error`,
   `browser-preview`, `browser-seek`, and the desktop's three:
   `desktop-play`, which switches among the preview channels, and
   `desktop-stitched` and `desktop-camera`, each of which opens on one
   channel and stays there. A seek of either kind is followed by the wait
   for its answer and then by a wait for the next progress record, each in
   one spelling, and the tool refuses a session file without them. A
   session's own line rules only keep a line that no rule of the table
   matches. The page's table says which unit's row asks for which. Units
   13, 15 and 18 name no scenario and record them all.
3. The normal form is what two recordings are held to, and
   `scripts/session_normal_form.yaml` is its table. Every `HSTREAM_` record
   is kept whole but for what a rule takes out. A rule takes a value out for
   one of two reasons, and the test holds it to that: the value is of a kind
   that cannot be the same in two runs, told by its form, as a duration is;
   or two kept recordings of one build and one session differ in it. A count
   of pictures is taken out only in a run that its session ends, by what the
   session does and not by its name; a run that ends by itself keeps its
   count, so one that loses a picture differs. The progress record a wait
   found is kept with the playback horizon and the topology, and where it
   says the run is has to be no further than twenty seconds past where the
   run landed, or forty where the run went on after a refused seek or a
   resume; progress between two waits is dropped, and a form of the record
   no recording has is not classified. A JSON record is compared by value
   and the pipeline's graph element by element. **Of the lines the
   application prints outside a record, only the kinds the table names are
   kept. Every other line is dropped, the application's own among them**,
   and `compare` lists, without a change of status, the lines that are not
   compared, those a rule drops among them, that every recording of one of
   its two sides prints and no recording of the other. A complaint of GLib's
   or GStreamer's is kept by its form, under whatever name its process has,
   and so is what CUDA, TensorRT, a crash or a sanitizer prints. A rule that
   drops a line matches the whole line by an anchored pattern: the
   terminal's progress display, one complaint that comes and goes, and the
   plugin scanner's two lines. The test holds every rule that drops against
   a list of lines a comparison has to see.
   The run's directories read by name, and the
   names of the files a run wrote are compared as they are. A record the
   table does not name, and a line that begins as a record and is not one,
   fail the comparison until they are classified.
4. Order is compared, but for four lanes, each for a record that another
   thread prints and that recordings of one session at master had in two
   places. A lane has a lower and an upper bound, the records of the others
   it comes between, and a record that leaves them differs.
5. `compare` exits 0 when every recording ran to its session's end and all
   are equal; 3 when that holds but for recordings set aside, each a failure
   the table knows or one that ended as a base recording did; 1 when two
   differ, a head stopped in a way of its own, or a side has nothing that
   ran to its end; and 2 for what the table does not classify, for a
   recording that cannot be read or names no session file, and for a
   session whose recordings were made under two session files or by
   recorders of two formats: a recording names its session file by the
   file's hash. An error of the tool's own that it did not foresee is one
   line and status 70, whatever it was asked for. It says
   where two recordings part: the section, the record before, and the lines
   of the two outputs. A recording that did not run to its end is never
   compared and never "equal": it is named with its end and the step it
   stopped at, and counted for its side.
6. `keep` rewrites a recording for the repository, which is public: the
   account, the host, the scratch directories, the seeds, the application's
   home and the GPU's identifier are replaced, and a recording in which one
   of the forms the page lists is left is refused, as is one that names a
   home other than the application's own. The list is of forms, and the
   rest passes: `output.log` is read before it is committed. The test's
   recordings come through `keep` and are read against the same list. They
   are fixtures of the comparison, of master `de0d25c2f`, and not a
   description of today's application.

**How a unit uses it.** Build the base and the head each in a checkout of
its own. On the RTX 4090, with one recorder, which is the tool, the table
and the sessions of one commit, the head's, record every session ten times
with each, and `browser-seek` twenty times. Give the recorder its seeds: the
models, and an engine cache that holds every engine the sessions use, the
low-memory profile's among them, built with those models. Compare the
base's recordings with each other first. Those that ran to their session's
end have to be equal. A difference there is settled before the head is
looked at: by a lane with its bounds or a value the rule names, with the
two recordings that show it kept beside the test; or by a wait in the
session. Then compare
the base with the head, and explain each line that `compare` lists as
printed by one side only. The base and the head are recorded under the same
session files: after any edit of a session file both are recorded again. A
unit that touches a Jetson path also records on the Jetson the sessions that
host runs. A unit that records the desktop sessions records its base under
a window first: no recorder since round 4's has run under a window, and
that one on the Jetson alone.

**A recording that did not run to its end** is set aside on both sides,
counted and reported: base N of M, head N of M. For every session but one
that is a failure to explain before the comparison counts: of the
application or the host at the base, of the head at the head, and a head's
that ended as no base recording did is status 1. `browser-seek` is the one,
for a base before commit `883f9d28d`: master crashed there in about one
such seek in ten. The table knows that crash by its signature: SIGSEGV at
the wait for the seek's completion, after the
seek's publication and the `Pipeline running` that follows it, before any
`HSTREAM_SEEK_TIMING`. A recording with that signature is set aside as that
failure whatever the base held. What the comparison of `browser-seek` then
holds: the recordings that ran to the end are equal, the head's to the
base's, with one or more on each side, and every recording set aside is
that failure or ended as a base recording did. What it does not hold is
how often the crash comes: a head that crashes twice as often passes nine
comparisons in ten that are held to five more crashes than the base in
twenty, and the crashes come in runs. **For a base before `883f9d28d` the
comparison is no gate against more crashes of this kind in a browser's
seek.** Master no longer has the crash from that commit on
(https://github.com/cjolivier01/HockeyMONStream/pull/736), and a base that
holds it has no known failure of `browser-seek`: the entry stays in the
table for recordings of an earlier base, and a `known:` line of a later one
is a crash that has come back. Units 14 and 19 change that path: one that
records an earlier base says so, reports its counts beside its base's, and
shows the equal recordings and the signature of every crash.

**What the recordings found at master**, none of it this unit's to change,
each as the recordings have it:

- The application died of SIGSEGV in a seek of a browser preview in 9 of
  the 100 recordings of the base build on the RTX 4090 that sent one, in 4
  of the 39 of the builds with one edit, and so in 13 of 139 together, all
  thirteen in round 1 (9 of its 96 and 4 of its 32), each after
  the seek's `HSTREAM_SEEK_RECREATION status=published` and the `Pipeline
  running` that follows, before any `HSTREAM_SEEK_TIMING`. One crash report
  with its core is kept, of a scratch build. Master no longer has the crash
  from commit `883f9d28d` on.
- On the RTX 4090 host, under the recorder's own windows, every preview
  renderer after a launch's first failed to make its GLX context current,
  113 of 113. No run of the desktop is in the evidence, so it is not
  established for the desktop. Unit 17 moves that code, and no recording on
  that host holds a first picture after a switch of channels.
- On the Jetson the Stitched preview failed 10 of 10 times, the 3840x2160
  Program archive ended in CUDA errors from the detector 4 of 4 times, and
  the browser preview was refused 8 of 8 times because the H.264 encoder
  lacks a low-latency property. So the Jetson runs thirteen of the sixteen
  sessions. It was shared with builds while it was recorded. The archive's
  failure is of a program before commit `afe29309b`
  (https://github.com/cjolivier01/HockeyMONStream/pull/739); `archive` has
  not been recorded there since.

The page has each with its recordings, the list of what the comparison
cannot see, each item with what a unit shows another way, and a table of
units 11 to 21 with what a recording shows of each cut and what it does
not. Among what it cannot see: what the configurator wrote into the game,
what an archive holds, the playback horizon of a bounded run, a line no
rule keeps, what a run leaves in the caches that are kept from one run to
the next, and what the application does in a home that is not new.

**What is not settled.** A session with windows takes the caller's display,
and the RTX 4090's host had one for the recordings of round 1 alone: its
recordings of the three desktop sessions are round 1's, made by the first
recorder, of `desktop-play` as it was before it waited for progress after
its seek. No edit recorded since has a recording with a window there, and
`desktop-stitched` and `desktop-camera` compared equal under each of the
four edits that were recorded with one. No recorder since round 4's has run
under a window, and that one on the Jetson alone; the recorder as it is has
recorded `keys` on the RTX 4090. Units 13, 15, 17 and 18 record the desktop
sessions, and each starts with its own base under a window. Unit 14 has no
Jetson session.

Checks: `//scripts:session_comparison_test`, on a CUDA host, on `rocky` and
natively on the Jetson, where the Jetson configuration's tests run. Under
Bazel on those hosts the test is in the machine's first process namespace,
so it runs the 246 cases that end no process by a list and skips the 146
that start a recorder, a guard or a sweep. All 392 run in any other process
namespace: the test tells the machine's first from another and no more, and
the page's two commands give it one of its own. No target, rule or script
runs those two: the 146 run by hand. Whole runs were made in one
of its own on the CUDA host, twenty of them four at a time, on `rocky`, six
under Python 3.12 and 3.14, and on the Jetson, three one after the other;
the unit's pull request has them. Each rule of the table, each
behaviour
of the recorder, each key of a session file's schema, each kind of file
outside the file's language and each session file has a case; everything the
table lets through has two kept recordings of one build and one session file
that show why; and single edits fail the test. Of the tool as it is, 822
were made on its syntax tree, one for each comparison, condition, raise,
call and number on the lines the fifth review round changed and on every
line of the 27 functions and classes that read a file's language, compile a
pattern, list, signal or end a recording's processes or take the recorder's
last steps; 140 more change what the one function for signals is handed at
one of its ten calls, and six what that function's two calls to the kernel
are given. Each was run in a process namespace of its own, where it sees and
can signal only what it started, beside two processes older than every guard
of the test and two more started every third of a second. 889 failed the
test as it was when the sweep began, and 79 passed it or did not end under
it. 36 of those showed a case that was missing and fail the test as it is,
each run again against the cases added for it. The 43 others change nothing
that a case there is can see, each named by its line in the unit's pull
request: a bound on elapsed time moved between `>` and `>=`,
the pause of a loop that looks again, a line that an exception takes anyway,
an argument that is not read, a size or a length that no case tells, and
what is refused a step later in the same words or cannot be reached. Of
fifteen of them drawn and read again, nine can be seen by no case, and six
by a case that is not there: one changes a recording, in which an
application that ends by itself a second after a wait gave up is recorded
with its own status under the edit and as stopped by the recorder without
it; one turns the wait for the application's exit into a loop without a
pause; one cuts a refusal a character later; and three move a bound by an
instant. One of
the processes beside the test got a signal under one edit, the one that
hands the kernel -1 for a process: it ended everything in its namespace, and
the test now fails under it in a case that reads what the kernel is handed
and sends nothing. The 140, the 56 syntax-tree edits of that function, the
six, and 149 edits of the functions that make a list of a recording's
processes were also each run through recorders that are killed, told to end
or run to their end, each beside six processes older than its recording's
guard and nine not older. There are fifteen such scenarios. An edit inside
the function ran through all of them, but for the three of the six that
ended the process that ran them, after twelve, after eight and before the
first. An edit at a call ran through fourteen, and the fourteen edits at the
guard's own kill through the fifteenth too, in which a guard has to be
killed. An edit of a function that makes a list ran through nine, and the
eleven edits of the guard's own code through all fifteen. Under none of the
140, the 149 and the 56 did one of those processes get a signal; three of
the six reached processes that were none of the recording's, as the page
says. The 172 edits of the table as it
is, every one a table the reader accepts, fail the test too. Of the tool as
it was in the fourth round, 791 edits on the lines that round changed and on
every line of the fifteen functions that then listed, signalled or ended a
recording's processes: 744 failed that round's test and 47 changed nothing a
case could see. Of the files as they were in the third round, 1,322 edits
each failed the test: 578 of the tool, 299 of them made on its syntax tree
and 279 written by hand, 223 of the table, every one a table the reader
accepts, and 521 of the sixteen session files, beside 138 more that the tool
refuses to read.

Gate: every NVIDIA deliverable hash-equal to base, on x86 and built natively
in the Jetson configuration. The row's "Base against base compares equal"
holds of the recordings that ran to their session's end: one that did not
is set aside and counted, as above.
Base against base on the RTX 4090, ten recordings of each of the sixteen
sessions as they were in round 1: 157 ran to their session's end and are
equal to their session's first, and the three others are `browser-seek`
runs in which master crashed, each with the known failure's signature, set
aside. With the recorder and the sessions of round 3, ten recordings of
each of `keys`, `seek` and `mute` and two of each of the ten other sessions
without a window: 50, all equal; and five in two new scratch directories,
equal to each other and to those, the first recording in each directory
among them. Nine edits of the application, each in a scratch build, each
caught and named: two acknowledgements swapped, one dropped, a refusal's
reason changed, a key that waits for its line, a bounded run that delivers
one picture fewer, another tracker configuration, a playback horizon one
second longer, a browser's seek answered `accepted` after it was completed,
and progress after a seek that names the topology from before it; all but
the dropped acknowledgement, which needs a window, recorded again in round
3 under the sessions as they then were. On the Jetson the thirteen sessions
it runs: 81 recordings in round 1, all equal, 21 in round 2, 20 equal and
one that the batch's time limit told the recorder to end, and 9 in round 3
of six sessions, the three desktop sessions among them, all equal.
With round 4's recorder, which gives the application a home of its own and
its models and engines as seeds, and a build of master `f2235f946`: two
recordings of each of the thirteen sessions without a window in a scratch
directory made new, equal in twelve sessions, the directory's first launch
among them. The thirteenth, `low-memory`, built an engine its seed did not
hold in its first recording, and that launch then met the application's own
watchdog and played nothing; with that engine in the seed, two more in
another new directory are equal. The refusal's changed reason and the lost
picture were recorded again at that master and caught, and `keys` six
times more as the tool changed, the last two with the tool as it is, each
two equal to the round's two. On the Jetson, two
recordings each of `keys`, `seek` and `desktop-play`: equal but for the
first of `keys`, which built an engine in the same way, and two more of
`keys` with the seed whole, equal.

### Unit 9: split `deepstream_apps_common`

Built. Files: the `BUILD.bazel` of `src/apps/apps-common`, of
`src/apps/int8-calib-builder` and of `src/apps/hstream-cli`, one build macro,
`bazel/source_partition.bzl`, and two new tests. No source and no header of
the library changed.

`//src/apps/apps-common:deepstream_apps_common` was one NVIDIA-only target of
40 sources and 31 headers. It is four targets:

| Target | Builds for | Holds |
| --- | --- | --- |
| `deepstream_apps_model` | both | 30 headers: the configuration structs the parsers fill and the bin structs the builders fill, with the declarations of both. No source |
| `deepstream_apps_parsers` | both | 17 sources: the sixteen YAML group parsers of `deepstream-yaml/` and `deepstream_config_file_parser.cpp` |
| `deepstream_apps_bins` | both | 17 sources: the helpers every bin builder uses, the builders of the sample's bins and the cloud messages' parser |
| `deepstream_apps_common` | NVIDIA | NVIDIA's sides, 6 sources when the library was split and more since. It links the two parts that hold sources and publishes the library's 31 headers under its own name, so every dependent gets what it got |

**The parsers.** `deepstream_config_yaml.cpp`, which has the path helpers the
others call, the fifteen group parsers beside it (dewarper, analytics, the
example element, inference, image saving, the message consumer and converter,
the on-screen display, preprocessing, segmentation, sinks, sources, the stream
mux, the tiler, the tracker) and the key-file parser. They call each other,
`hm::interpolation_method_from_string`,
`hm::detection::ReadTileInferenceSettings` and
`hm::utils::set_config_from_yaml`, which are portable libraries', and nothing
of the bins, of NVIDIA's sides or of the SDK.

**The shared bins.** Six helpers: `deepstream_common.cpp`,
`deepstream_perf.cpp`, `deepstream_streammux.cpp`,
`deepstream_video_converter.cpp`, `ProgramTrackColors.cpp` and
`NativeSinkSchema.cpp`, which is only assertions that hold
`program:sink_schema` to the model's sink numbers. Ten builders of the
sample's bins: `deepstream_audio_classifier_bin.cpp`,
`deepstream_dewarper_bin.cpp`, `deepstream_dsanalytics.cpp`,
`deepstream_dsexample.cpp`, `deepstream_osd_bin.cpp`,
`deepstream_preprocess.cpp`, `deepstream_secondary_gie_bin.cpp`,
`deepstream_secondary_preprocess.cpp`, `deepstream_segvisual_bin.cpp` and
`deepstream_tiled_display_bin.cpp`, which make their elements by factory name
and call GStreamer. And `deepstream_c2d_msg_util.cpp`, which parses a cloud
message and the sensor list. On AMD the one application is to refuse those
features by name (seam 9), so there the builders are linked and not run. Of
the SDK the seventeen call one function, `gst_buffer_get_nvds_batch_meta` in
`deepstream_perf.cpp`, which the pin's library defines. They call
`is_hstream_lossless_nvstreammux` of the mux both backends build, and nothing
of the parsers or of NVIDIA's sides but one entry of the factory table:
`deepstream_video_converter.cpp` named NVIDIA's converter as the default
until [unit 15](#unit-15-the-factory-table) cut it, and asks
`hm::factories::DefaultVideoConverter()` since.

**NVIDIA's sides**, and what keeps each there:

| Source | Compiles under ROCm today | Why it is NVIDIA's | Until |
| --- | --- | --- | --- |
| `deepstream_source_bin.cpp` | No: `cuda_runtime_api.h`, and it carries the tag | NVIDIA's decode, seam 1 | Stays (choice 6) |
| `deepstream_sink_bin.cpp` | No: `cuda_runtime_api.h`, and it carries the tag | NVIDIA's encode, seam 3 | Stays (choice 6) |
| `deepstream_primary_gie_bin.cpp` | No: `TiledInference.h` is the NVIDIA-only `:tiled_inference`'s | The detector's bin, seam 6: AMD gets a builder of its own | Unit 25 |
| `deepstream_tracker_bin.cpp` | Yes | It defines `create_tracking_bin`, which seam 6 gives an AMD side. In a shared part only a dependency it lacks refuses it today, and with that named the application's debug category does | Unit 25 |
| `deepstream_c2d_msg.cpp` | Yes | It calls `nv_msgbroker_connect`, `nv_msgbroker_subscribe`, `nv_msgbroker_disconnect`, `NvDsSRStart` and `NvDsSRStop`, which the pin does not define: a ROCm program that links the shared bins as a shared object stops at them | Seam 9. Unit 13 took its callers out of the shared file, and it stays NVIDIA's |
| `deepstream_dsfieldmask.cpp` | Yes | One of the four shared files. It calls `hm::gpu_preview::register_elements` and `renderer_available`, the sink bin's `link_webrtc_rtp_src_to_sink` and `render_playback_realtime`, and the source bin's `link_uri_source_audio_src` | Cuts 17 and 21. Unit 22 compiles it for AMD |

The six call the shared bins (`link_element_to_tee_src_pad`,
`create_dewarper_bin`, `video_converter_element_name`), and no shared part
calls them, so the four targets make no cycle and a shared part names no
NVIDIA-only target. Whether each compiles under ROCm was tried, each alone in
a scratch target.

**The headers.** Thirty are the model. The thirty-first,
`UriPlaylistDiscovery.h`, declares one function of the source bin, and only
that source and its test include it: it is NVIDIA's. The build file names the
31 once, in the order the library named them. The model publishes the thirty,
and the label that kept the library's name publishes all 31, as the library
did: an NVIDIA source finds each header in the directory it found it in, and a
part's source and a ROCm build find the same files under the model's name.
`gst_plugin_properties.h` is also the header of `:gst_plugin_properties`, as
it was before: `deepstream_dsfieldmask.h` includes it by its bare name, which
a compiler looks for beside the including header. The model depends on the
SDK's headers through `//src/libs/dsbase:deepstream`, which is the installed
SDK on NVIDIA and the pin on AMD, on `program:video_converter`,
`program:archive_interpolation` and `common:fs`, and on GLib, GStreamer and
yaml-cpp.

**What an NVIDIA build compiles.** The old label names the library's 39
dependencies in the library's order, behind the two parts. The parts have no
header and take what they need as `implementation_deps`, which hands a
dependent their objects and no directory. So the six sources of NVIDIA's sides
and every source of a dependent are compiled by the action that compiled them
before the split: of the 2,454 compile actions both commits have on x86-64,
2,382 have the command line they had, argument for argument, and on the Jetson
2,380 of 2,452. The 72 that differ are the 34 moved sources', two each, an
object and its position-independent twin, and the 4 of the two tests this unit
gives other dependencies. A moved source is compiled against what its part
depends on, which is less than the library did. The define
`-D_GLIBCXX_USE_CXX11_ABI=1` is gone: the pinned `@hm` gave it to every user
of the library, and it is the compiler's default. A parser names 16
directories with `-I` where it named 150, 14 with `-iquote` where it named 40,
and 8 with `-isystem` where it named 49; a shared bin 22, 18 and 10. The
numbers are the same on x86-64 and on the Jetson. The directories it keeps
with `-iquote` and `-isystem` stand in the order they had, yaml-cpp and
GStreamer among them. The ones it keeps with `-I`, this repository's and the
SDK's, do not all: a part reaches the SDK's headers, `gst_plugin_properties`
and `common:fs` through the model, ahead of its other dependencies, where the
library met `tile_inference`, `sink_schema` and the mux's directories first,
and an order of `deps` that gave the library's back would have a part name
targets whose headers it does not include. The options are the library's, word
for word: the parts keep its `copts`. Without them the 68 objects are the same
bytes today; they stay, so that a moved source's line differs only by what the
split takes from it. Each of the 68 objects is the bytes it was. Each of the
68 dependency files names the files it named, in the order it named them, once
the model's directory is read as the library's: 68 of 68 on x86-64 and 68 of
68 on the Jetson.

**The build file holds the rules' sources.** The three source lists are named
once, and under the three rules that hold sources the build file calls
`source_partition` (`bazel/source_partition.bzl`). It reads what each rule was
given as `srcs`, and the package does not load unless each of the directory's
sources that the library had is in the `srcs` of exactly one of the three, and
they compile nothing else. A link would not say: it takes the first of two
definitions, and nothing asks for a source that defines no symbol, as
`NativeSinkSchema.cpp` defines none. It reads the rules and not the lists, so
a source put into one rule beside its list stops the load too, and it reads
them on either backend, the old label included, which a ROCm build loads and
leaves out. A `select` of two branches in one of the three `srcs` stops the
load, because it would hide what a configuration compiles. One with a default
alone does not: Bazel hands the macro its list, and the check reads that list
as it reads any other.

It is a check at load time and not a test, for what the two ways to read
configured targets in a test cost. A rule that takes its dependencies' `srcs`
needs an aspect, and an aspect in the build changes what
`bazel cquery 'rdeps(//..., TARGET)'` answers. A test with such a rule was
written first, and with it in the build the query named 516 tests and programs
for the model under ROCm, where four reach it, and as many for a library below
the parts; under CUDA it named 652 where 78 reach the model. The ROCm number
is of the query as this unit's lists of dependents ask it, with ROCm's options
written out and without the aspect that `--config=rocm` has of its own, the
licence check's. Asked with `--config=rocm` as `.bazelrc` writes it, the query
names 658 tests and programs for the model with no such test in the build,
1,633 labels in all where 7 reach it, and so does a query without that aspect
when it is asked of a Bazel server that has answered one with it.
`--noinclude_aspects` gives the four each time. Bazel's `genquery` loads every
branch of every `select` below its scope, the installed SDK's among them, and
stops on a ROCm host, which has no SDK.

**What no check holds of the split.** Which list a source is in: the three
lists are the statement of which source is shared, and there is nothing to
hold a statement to. A shared source moved to NVIDIA's list is still in the
`srcs` of exactly one rule, so the package loads, and the old label links all
three rules, so a program that links it has the source either way. Under ROCm
each of the 34 was moved so in turn. For nine the tests of the parts stop at a
name the moved source defines: `deepstream_config_yaml.cpp`,
`deepstream_msgconv_yaml.cpp`, `deepstream_sink_yaml.cpp`,
`deepstream_streammux_yaml.cpp`, `deepstream_config_file_parser.cpp`,
`ProgramTrackColors.cpp`, `deepstream_common.cpp`, `deepstream_streammux.cpp`
and `deepstream_video_converter.cpp`. For the other 25, twelve parsers and
thirteen bins, the package loads and the tests pass, and
`deepstream_dsexample.cpp` so moved passes the check of the target kinds as
well. And a copy: `source_partition` reads the rules it is told of, so a
source compiled by a fourth rule as well as by its part loads. Taken out of
its part for that rule it does not.

**Four header targets.** `encoder_dimensions_headers`,
`detector_preprocessing_check_headers` and `hm_gpu_preview_headers` in
`src/apps/apps-common` and `bf16_engine_headers` in
`src/apps/int8-calib-builder` each name one header of an NVIDIA-only library
for a file both backends compile: `EncoderDimensions.h`,
`DetectorPreprocessingCheck.h`, `HmGpuPreview.h` and `Bf16Engine.h`. The
library keeps the header among its own and is the rule it was, so what
compiles against it is compiled as it was; `bf16_engine` has its second
header, `EnginePrecision.h`, as before. `EncoderDimensions.h` includes
`EncoderDimensionFit.h`, `HmGpuPreview.h` includes `PreviewCaptureReceipt.h`
and `RinkMiniMapOptions.h`, and the other two include abseil's status: all
portable. No header's content changed. `configurator.cpp` includes the first,
`PipelineApp.cpp` the second and third, and `TensorRtModelCache.h` the fourth.
That is what the paragraph "What unit 22 needs" was waiting for:
`TensorRtModelCache.h` included the BF16 builder's header, and
`PipelineApp.cpp` included `HmGpuPreview.h`, from targets a ROCm build leaves
out, and each of those headers has a target a ROCm build can name now.

**Tests.** `sink_interpolation_parser_test` took the whole library for two
parsers, and `player_analytics_routing_test` for two functions of a header:
they depend on the parsers and on the model now and lost their kind.
`deepstream_apps_parts_test` is new: every header of the model and the four
headers in one source, both compiled parts linked as shared objects, so that a
name one of them leaves to NVIDIA stops the link; one stream mux group parsed
as YAML and as a key file to the same struct; that group given to
`hstreamlosslessmux` through `set_streammux_properties`; and the tee helper,
the converter's name and the track colours. `application_header_test` is new:
`deepstream_app.h`, with `configurator.h` behind it, compiles with the model,
the three libraries of unit 10 and the four header targets, and nothing of
NVIDIA's sides. So the structs the application holds by value, `AppCtx`,
`NvDsPipeline` and `NvDsConfig`, compile for AMD since units 3, 9 and 10. All
four run on both backends. The other tests that name the library stay
NVIDIA-only: each builds one of NVIDIA's bins, compiles `configurator.cpp` or
loads NVIDIA's `libnvdsgst_videoprep.so`.

**The measure for NVIDIA: every object equal, link order moved.** `//...` was
built at the unit's base and at its head in one clone and one output root with
no cache, on x86-64 and natively on the Jetson with its Qt applications. All
80 objects of the library, the 40 and their position-independent twins, have
the SHA-256 they had, each in the target that compiles it now, and so has
every other object. On x86-64 8,672 of the base's 8,923 outputs are
byte-identical, and 136 stand under another name: the 34 moved sources'
objects and dependency files. What differs is 115: 72 lists of a target's
files; the dependency files of the two tests this unit edits, which name the
model's directory; the library's two archives and its shared object with the
build's link to it, which hold 6 of the 40 objects where they held all; and 37
linked programs. A link names the library's objects as one group in the order
of its sources, which is alphabetical. By part that order is fifteen runs, so
no split by what a source is keeps it, and a split that kept it would be
fifteen targets chained. The head names the same objects in three groups.
Where a program's objects keep their order it is the same bytes: in a
development build the desktop and `hstream-web-job` are. `hstream-cli` is not,
nor is one test fixture; 33 tests that load the library as a shared object
name two more, and the two tests this unit edits name a part where they named
the library. With a package's link options, which give the linker archives,
`hstream-cli`, the desktop and `hstream-web-job` differ. No plugin differs
either way.

Each of the 40 linked or archived outputs that differ on x86-64 was made again
from the head's files with the base's command, the moved objects taken from
where the head has them: every one is the base's file, byte for byte. So the
two commits' outputs differ by the order and grouping of the same objects and
by nothing else. Each was then compared with the head's by symbol: 38 are the
same, the two archives by their members, and the other 2 are the two tests
this unit edits. In `hstream-cli` that is 16,213 symbols, 11,608 functions
whose instructions are equal once a call or an address is compared by what it
names, and 1,010 data objects. The library's shared object is compared with
the head's three together. The two tests this unit gives other dependencies
are not held to the base: they are run instead. The package's three programs
pass both checks as well. On the Jetson 8,684 of 8,935 outputs are
byte-identical and 136 stand under another name, and the same 115 differ,
`hstream-cli` and the test fixture among them. The 40 relinked are the base's
bytes, and by symbol 38 are the same, the two archives by their members, and 2
are the edited tests. An aarch64 link writes three more things by where code
lands, and the comparison reads through each: an instruction moved into a
veneer for an erratum of the Cortex-A53 (12 in the base's `hstream-cli` and 16
in the head's), an `adrp` written as an `adr` where its page is near, and the
order of the offset table's slots. In `hstream-cli` 60,216 adds, loads and
stores on a page are compared by what they reach; 435 more, whose page
register the comparison did not follow, differ in their low twelve bits alone
and are set aside, so a wrong low twelve bits there would not be seen. The
comparison by symbol does not read padding, the linkage table's stubs, unwind
tables or exception tables, and it reads an unnamed constant or jump table
only by its section and first sixteen bytes; the relinked files are the
complete statement.

**NVIDIA's manual targets.** `//...` names no target tagged `manual`, so the
hardware tests are in none of those lists. They were listed from Bazel:
`bazel query` for every rule with the tag, `cquery` of exactly those for the
ones the configuration builds, and `cquery`'s `rdeps` among them for the ones
whose dependencies reach the library, one of its parts or a library with a
header target. Under CUDA 310 rules carry the tag at the head and 312 at the
base, the two more being wrapper rules of the two tests that lost their kind.
The configuration builds 210 of them (212), 49 reach the library or a part
(50), 18 of them tests and programs, and 69 with the libraries that have a
header target (71). On x86-64 all 210 and 212 were built, head after base, in
the gate's root: of the base's 5,644 outputs 5,476 are byte-identical, 136
stand under the parts' names and 32 differ. Every compile output is the same,
2,406 of them. The 11 linked outputs that differ, with the library's 2
archives, are the six hardware tests that name the library,
`archive_codec_policy_gpu_test`, `configurator_guard`,
`source_camera_playback_test`, `hstream-cli` and the library's shared object:
all 13 made again with the base's command are the base's bytes, and the 11 are
the same by symbol. One target does not link at either commit, with the same
message: `configurator_scoreboard_uri_test`, an undefined
`nppiResize_8u_C4R_Ctx` in a plugin's library. On the Jetson the lists have
the same numbers, and the 69 and 71 that reach the library, a part or a
library with a header target were built: of the base's 5,172 outputs 5,004 are
byte-identical, 136 stand under the parts' names and 32 differ; every compile
output is the same, 2,256 of them; the same 11 linked outputs and 2 archives
differ, all 13 made again are the base's bytes, the 11 are the same by symbol,
and the same one target does not link at either commit. The six that name the
library directly were run on the RTX 4090 at base and head, one run a side,
each test alone: all six pass at both. `hm_gpu_preview_test` ran without a
window, for want of an X session on that host, so the cases that draw were
skipped at both.

Because a deliverable differs, the reference run was measured at base and
head. On the RTX 4090: 77.327 against 77.339 frames per second and 7,216 MiB
both in the standard profile, 68.958 against 68.952 and 4,876 MiB both in the
low one, within the budget in each. Those runs were of an earlier commit of
the branch. They stand for this head because the files they loaded are this
head's: `hstream-cli` and the plugins, built at the head in the clone that was
measured, have the SHA-256 they had, on the RTX 4090's host and on the Jetson.
On the Jetson the rule's half is not met. With the reference run's command the
base's own `hstream-cli` took a GPU fault a few seconds after its first batch,
two tries of two ([Seen along the
way](gpu-backend-parity-design.md#seen-along-the-way)), so there was no base
to hold a head to; the head made no frame with the archive either, its one
launch with it having built the detector's engine and been ended by the stall
watchdog before a first batch. What stands in its place is the objects' and
the relinked files' equality above, and one measure that is not the reference
run: with `FAKE` in place of the 4K archive and the cropper's scoreboard off,
20 s of video three times a side gave 7.868 against 7.799 frames per second,
which `compare` holds, with noise floors of 12.8% and 11.8% on a host that
other work shares. It cannot show a loss under that floor, and it shows
nothing of the encoder. The Jetson's half of the rule is owed. The fault was
found since in the SDK's converter on the GPU, and the Jetson converts every
archive on VIC now ([Stitched archive
resolution](stitched-archive-resolution.md)); the reference run has still to
be made there, base and head of this unit on a master with that change. The
CUDA suite ran at the unit's first cut: 429 of 430 tests pass, and
`runtime_worker_test` missed a time limit once beside other builds, passes
alone three times, and its outputs are the base's bytes. No suite was run at
the base, so that one test is held by those two facts and not by a base's
result. It stands for this head because every test program but three is that
commit's file, byte for byte, and the three, tests of the parts, were run
again. The target kinds hold in both configurations.

**The measure for AMD.** Built the same way under ROCm, with
`hstream-cli-streaming` beside `//...`, the base from nothing in an empty
output root and then the head: all 8,458 outputs of the base are
byte-identical at the head, the two CLIs, the desktop and the plugins among
them, and 214 are new, of 13 targets. No compile line of the 2,110 both
commits have changed, and every one of the 6,446 outputs of the manual targets
a ROCm build has, the AMD hardware suites among them, is made by the same
action. The licence check read every file the new targets name and passed.
Single edits fail the check that holds them: a kind put back on a part or on a
header target, a part given an NVIDIA-only dependency, each of NVIDIA's six
sources moved into the shared bins, a source dropped or named twice, a source
in two of the rules, in none or compiled beside its list, a header target
given its library, and an edit of each behaviour the new test holds.

Not done here: none of the four shared files builds for AMD;
`deepstream_dsfieldmask.cpp` stays in NVIDIA's target until its cuts. Nothing
a ROCm build ships links the parts. The converter's default is unit 15. The
sample features' refusal by name is unit 22: unit 13 put the features behind
hooks and refuses nothing.

#### What unit 22 has to do with these targets

Unit 22 links the application for AMD. These targets ask four things of it.

1. Name the model beside the parts. `deepstream_apps_parsers` and
   `deepstream_apps_bins` take the model as `implementation_deps`, so a target
   that names a part gets its objects and none of its headers. The AMD
   application's target names `deepstream_apps_model` with them, as the tests
   of the parts do.
2. Keep NVIDIA's branch on the old label. `deepstream_apps_common` publishes
   the 31 headers under its own name and names the library's 39 dependencies
   in the library's order behind the two parts, which is what leaves every
   compile line of an NVIDIA dependent as it was. An NVIDIA target that named
   the model and the parts in its place would be compiled by other lines, as
   the two tests this unit edits are.
3. Give a source that one backend compiles a rule of its own, with that
   backend's kind, and name the rule to `source_partition` as one more part,
   as the old label is the rule of NVIDIA's sources. The check takes any number of
   rules. It refuses a `select` of two branches in the `srcs` of any of them,
   and a new `deepstream_*.cpp` of this directory, or a new source under
   `deepstream-yaml/`, that is in none of them, so a `select` inside one of
   the three needs the check changed first.
4. Publish `UriPlaylistDiscovery.h` from a target a ROCm build can name before
   a file both backends compile includes it. It is the old label's alone: the
   model publishes the other thirty, and today only the source bin and its
   test include it.

### Unit 10: three fenced libraries

Built. Files: the `BUILD.bazel` of `src/libs/common`, `src/libs/scoreboard`
and `src/libs/camera`, three tests, and one line of `TempFile.h`. Nothing
in a source had to change for the three libraries to build for AMD. The one
line is the `<fstream>` include that `TempFile.h` lacked: a test that
includes the header first needs it, and no object changes with it.

**The 28 calls**, counted again at `master` `de0d25c2f` by the rule of
[the seams](#the-seams):

| Name | Calls | In |
| --- | ---: | --- |
| `hm::save_dot_file` | 4 | `PipelineApp.cpp` 2, `configurator.cpp` 1, `deepstream_dsfieldmask.cpp` 1 |
| `hm::seek_element` | 4 | `configurator.cpp` |
| `hm::getVideoInfo` | 6 | `PipelineApp.cpp` 2, `configurator.cpp` 4 |
| `hm::getVideoBitDepth` | 1 | `configurator.cpp` |
| `hm::gstStateToString` | 2 | `configurator.cpp` |
| `hm::waitForPipelineStop` | 1 | `PipelineApp.cpp` |
| `hm::connectElementsWithGhostPads` | 2 | `deepstream_dsfieldmask.cpp` |
| `hm::get_pipeline_element` | 1 | `deepstream_dsfieldmask.cpp` |
| `hm::parse_watchdog_budget_us` | 1 | `deepstream_app.cpp` |
| `gst_element_request_pad_simple` | 4 | `PipelineApp.cpp` 1, `deepstream_app.cpp` 2, `deepstream_dsfieldmask.cpp` 1 |
| `hm::camera::auto_focus_cameras` | 1 | `PipelineApp.cpp:3301` |
| `hm::scoreboard::InstallSourceSegmentClock` | 1 | `configurator.cpp:9615` |

The first ten are names of `pipeline_utils.h`. Nine are functions of
`common:utils`, with 22 calls. The tenth is GStreamer's: the header
defines `gst_element_request_pad_simple` only for a GStreamer before 1.20,
and the hosts have 1.24 and 1.28, so those four calls need GStreamer alone.
The script prints three calls of
`auto_focus_cameras`. Two are the application's own member function of that
name, and one is the library's.

None of the eleven got an AMD body. Each does on AMD what it does on NVIDIA,
from the same source. The nine of `common:utils` need GStreamer and GLib,
and `getVideoInfo` needs OpenCV. The clock stamps a buffer through the
batch library, which is the pinned one in a ROCm build.
`auto_focus_cameras` focuses a Jetson's CSI camera with `i2cset` and
`nvarguscamerasrc`. The application calls it only for a CSI source.

What the call does without that camera was measured for one camera on a
numbered bus, on rocky under ROCm and on meshy under CUDA. Both have
GStreamer 1.28.2 with its plugins, no `nvarguscamerasrc` and no `i2cset`.
There are four cases, by whether the lens write succeeds and whether
GStreamer has any plugin:

| GStreamer | The lens write | The call returns | After |
| --- | --- | --- | ---: |
| Its plugins, as the hosts are | fails: no `i2cset` | `INTERNAL: Could not focus camera` | 35.0 s |
| Its plugins | succeeds: an `i2cset` that only exits 0 | `OK` | 100.0 s |
| No plugin at all | fails | `INTERNAL: Could not focus camera` | 0.0 s |
| No plugin at all | succeeds | `INTERNAL: Unable to open camera` | 0.0 s |

The lens write comes first: where it fails the call says so and never looks
at the capture. With plugins OpenCV spends 30 seconds on the camera's
pipeline before that write, and where the write succeeds it reports the
capture open, no frame comes, the library prints `Failed to capture frame.`
at 95 seconds and returns success at 100. With no plugin, which is how the
library's test runs it, OpenCV cannot make the pipeline and the answer comes
at once. The two hosts gave the same answers and the same times in all four
cases, from the one source.

1. **`common:utils`** stays one library under its label, and its `srcs`,
   `hdrs` and `deps` select on the backend. NVIDIA's branch of each is the
   list it had, in its order, with `cuda_dependencies("utils", ...)` as it
   was. A ROCm build compiles `pipeline_utils.cpp` and depends on
   `application_payload_hip`, `plot_context_hip` and `render_set_hip`, which
   already compiled the other three sources for AMD. So no source is
   compiled twice for a backend, those three libraries are as they were, and
   the five headers come with `common:utils` on both. Its other dependencies
   under ROCm are NVIDIA's list with `//src/libs/dsbase:deepstream` for the
   SDK and without the CUDA kernels and runtime, which no source of the
   library names.
2. **`scoreboard:source_segment_clock` and `//src/libs/camera`** lose the
   kind and nothing else. So does `camera:auto_focus_main`: its source calls
   the library and names nothing of NVIDIA's, which is what the rule for an
   executable goes by. What it focuses is a Jetson's CSI camera. On either
   backend it has to be given the bus with `-i`: without it the program ends
   `Could not determine i2c bus for /dev/device0`, because the function that
   should find the bus returns none on every path.
3. **Tests.** `video_bitrate_test`, `watchdog_budget_test` and
   `video_bit_depth_test` named `common:utils` and lose the kind with it.
   `source_segment_clock_test` and `auto_focus_test` are new, because
   neither library had a test that runs on AMD. The first sends buffers
   through a pad with the clock installed and hands each to a frame with
   `nvds_copy_gst_meta_to_frame_meta`, the function the mux uses, between
   two items of another library's metadata, and reads the stamp in a copy of
   the batch as well. The second gives the library an `i2cset` of its own
   and a GStreamer without plugins, so that no host writes to a bus or opens
   a camera. It holds the search for a bus, what is remembered of a focused
   camera and what `force` does with it. It does not hold what a sweep over
   pictures writes to the lens. `utils_headers_test` is new too: each of the
   five headers of `common:utils` first in a source of its own, with the
   library as the one dependency, so a header or a dependency missing from
   one backend's branch fails it. All six run on both backends.

Measure: `//...` built at the base and at the head in one clone and one
output root with no cache, for x86-64, natively on the Jetson, and under
ROCm. Every output of the base is byte-identical at the head in all three,
but for `TempFile.h` itself, which Bazel links into the output tree.
The head adds the three tests on NVIDIA, and under ROCm the three libraries,
`auto_focus_main` and the six tests as well. Two builds in separate output
roots are not comparable this way: the kernels' objects and the runfiles
manifests, among others, differ between two roots whatever the commit.
That nothing an NVIDIA or an AMD build ships differs is also the proof
that nothing runs slower. The target kinds hold in both configurations. A
scratch ROCm target that includes the three headers links all twelve names
and runs.

Not done here: in a ROCm build the stitcher and the play cropper still
compile the clock's reading out, behind `HSTREAM_USE_HIP`, as they did.
Nothing in a ROCm build installs the clock yet: the call is the
configurator's.

### Unit 11: the start-up

Built. It is the first of the eleven cuts. Files: `ApplicationStartup.h`,
`DeepStreamApplicationStartup.cpp` and `RunningExecutablePath.h`, new,
beside `PipelineApp.cpp` in `src/apps/hstream-cli`; `PipelineApp.cpp` and
`PipelineApp.h`; three tests with their targets,
`ApplicationStartupTest.cpp`, `ApplicationLaunchTest.py` and
`ApplicationLimitLengthTest.cpp`, and a case in
`PipelineSeekAdmissionTest.cpp`; and two comments in
`src/libs/stitching/LoadSnapshotScratch.h` and `.cpp` that said where two of
the moved functions were.

**The seam** is one header, `ApplicationStartup.h`, with five functions of
`hm::application`. It names GLib's `GOptionEntry` and nothing of NVIDIA's.
It stands beside `PipelineApp.cpp` because its three callers are that
file's: `main`, the option table and the key handler.

| Function | What the application's file asks | NVIDIA's side, which is the code that was there |
| --- | --- | --- |
| `BackendName()` | The word `--benchmark-backend` answers with | `"nvidia"` |
| `StartUp(argc, argv)` | To prepare the process before it reads an option. A value is the status the launch ends with, and `main` returns it | What `main` did there: the preparation unless this process made it, `hstream-cli runtime setup failed: ...` and 78 where it fails, and the execution of the process again. It returns 78 or nothing |
| `TimeLimitOption()` | The entry of `--time-limit` for the option table | The entry the table had: GLib's integer option, with its help |
| `TimeLimitNanoseconds()` | What that option read, as a length. Zero is no limit | The seconds times `GST_SECOND` where they are positive, and zero otherwise |
| `TakeCommandByte(out)` | One byte of the input, once the command it belongs to may be acted on | `hm::TakeReadyByte(STDIN_FILENO, out)`: the byte as it arrives |

**Where the plan was wrong.** The table under [the order](#the-order), the
list of the seams' interfaces and the table of choice 7 are kept as the plan
had them. Of this unit they say four things that were not built so.

- *One call that also names the backend* (row 11, and item 5 of the seams'
  interfaces: "one call before GStreamer starts, which also names the
  backend"). Five functions were built. `main` answers `--benchmark-backend`
  before it asks for the proof of its descendants' cleanup and checks its
  parent, and prepares the process after them. One call that gave the name
  and prepared would have to change that order: a launch with
  `--benchmark-backend` under a stale `HSTREAM_UI_PARENT_PID` answers
  `nvidia`, and a launch refused for its parent has chosen no runtime cache.
  So the preparation is the one call, and the name is a function beside it.
- *The call "says" which form a time limit takes and where a command ends*
  (row 11). Each of the three differences that are kept here
  ([choice 7](#the-ten-choices-and-how-they-were-made)) is a function, not
  an answer the shared file branches on. A branch would hold the other
  backend's behaviour in the shared file, where NVIDIA never takes it and no
  NVIDIA test reaches it, and a unit of AMD code could not change it. As a
  function, NVIDIA's side is the code that was there and AMD's side is
  written with the AMD units, with no further cut:
  - *A launch may end in the start-up.* `StartUp` returns the status. AMD's
    cleans return theirs from it.
  - *The form of a time limit.* The option's entry is the backend's, so GLib
    reads NVIDIA's whole seconds and words their refusals as before, and an
    AMD side can give an entry that reads `SECONDS` or `HH:MM:SS`. The limit
    travels as a length.
  - *Where a command ends.* The key handler's two readers, the key and the
    rest of an `@` command, take their bytes through `read_stdin_char`,
    which asks `TakeCommandByte`. NVIDIA's hands a byte out as it arrives. A
    side that ends a command at its line holds the bytes until the line is
    complete.
- *`time_limit_seconds_`, "which 28 lines name"* (the table of choice 7).
  The member is `time_limit_ns_` since this unit. 27 lines of
  `PipelineApp.cpp` and one of `PipelineApp.h`, the member, named the
  seconds. Of the 27, 22 tested the seconds against zero or multiplied them
  by `GST_SECOND` behind such a test. They name the length with the same
  test, `> 0` as it was and `== 0` for `<= 0`, and without the
  multiplication. The five others, by line of master `6994a8a76`:
  - `:1693` assigned the clip end's watchdog, in seconds. It assigns those
    seconds times `GST_SECOND`.
  - `:2179` and `:2336` multiplied with no test before them: they are
    reached only in a player scan, whose range check has passed. They name
    the length.
  - `:4229` was the option entry's address. The entry left with it, to
    NVIDIA's side.
  - `:4425` handed the seconds to the player scan's range check. It hands
    the length's whole seconds, and a length that is not whole seconds is
    refused before it, which is the next paragraph.

  So a limit of zero or less is no limit, as it was, and nothing an NVIDIA
  launch does changes.
- *298 lines* (row 11). 354 lines left the file. The row's 298 are
  `:892-1189`. The four helpers at `:678-707` and the block of `main` at
  `:11112-11132` are 51 more that it did not count: only the start-up called
  the helpers, and the block is where a launch ends with 78 and where the
  process is executed again, which a side that prepares otherwise must not
  inherit.

**The one statement only another backend's option entry can reach** is
`PipelineApp.cpp:4087`, `time_limit_ns_ % GST_SECOND != 0 ||`, in the player
scan's test of its arguments. The scan takes its search duration in whole
seconds from 1 to 300 and the limit is a length, so the conversion has a
remainder: a length that is not whole seconds is outside the range, not the
second below it. Without the statement 1.5 s would be read as 1 s. NVIDIA's
option reads whole seconds, so no NVIDIA launch takes it. It is part of the
conversion the seam needs, not a backend's refusal, and no other statement
of the shared file is of that kind. `application_limit_length_test` holds it
with a side of the seam of its own, below.

**State behind the seam.** Before the unit the limit was `gint
time_limit_seconds_`, a member of the application object: zero when the
object is made, written by GLib when `run` reads its option table. Since the
unit it is two things. The seconds GLib reads are `time_limit_seconds`, a
variable of NVIDIA's side with file scope. `TimeLimitOption()` sets it to
zero and returns the entry that names it, GLib writes it when the table is
read, and `TimeLimitNanoseconds()` reads it. The length is `time_limit_ns_`,
a member of the application object: zero when the object is made, set in
`run` right after the table is read, and set once more where a clip end
without a limit sets its watchdog. A second call of `TimeLimitOption()`
starts a second table at zero. One table is read at a time, which the header
says; `main` makes one application and reads one table.

`time_limit_ns_` is the class's last member. The four bytes of the seconds
were followed by a member eight bytes wide, so taking them out moved
nothing, and a member after the last moves nothing: only functions that name
the limit change.

**What moved**, by line of `PipelineApp.cpp` at master `6994a8a76`:

| Lines | What | Where it is |
| --- | --- | --- |
| `:678-707`, 30 | `host_arch_name`, `bazel_solib_directory_name`, `runtime_host_key`, `runtime_launch_key` | `DeepStreamApplicationStartup.cpp:46-75` |
| `:892-910`, 19 | `prepend_env_path` | `:77-95` |
| `:912-921`, 10 | `running_executable_path` | `RunningExecutablePath.h`, an inline function of `hm::pipeline_internal` |
| `:923-1189`, 267 | `select_runtime_cache_root`, `stage_bazel_gst_plugins`, `validate_bazel_runtime_artifacts`, `stage_bazel_runtime_libraries`, `configure_pipeline_runtime_environment` | `:97-363` |
| `:11112-11132`, 21 | The block of `main` that ran them | The body of `StartUp`, `:377-397` |
| `:4225-4231`, 7 | The entry of `--time-limit` | `TimeLimitOption` |
| `:5566` | `hm::TakeReadyByte(STDIN_FILENO, out)` | `TakeCommandByte` |
| `:11089` | `"nvidia\n"` | `BackendName` |

By tokens, with comments left out and strings kept, the four runs of
`:678-707`, `:892-910`, `:923-1189` and `:11112-11132`, 2,662 tokens, stand
whole in NVIDIA's side. What that file holds beyond them is its includes, a
`using` line, the integer the option reads into, and the five functions' own
lines. `running_executable_path` gained `inline`, its namespace and an alias
for `std::filesystem`: the application also calls it at `:4570`, which is
`:4236` now, where it finds its default configuration file, so it could not
go to NVIDIA's side.

`PipelineApp.cpp` without the runs differs from the head's in 40 places:

| At master `6994a8a76` | Its tokens | At the head | Its tokens |
| --- | --- | --- | --- |
| before `:52` | nothing | `:52` | `#include "ApplicationStartup.h"` |
| `:54` | `#include "InputPoll.h"` | before `:55` | nothing |
| `:57` | `#include "PipelineRuntimeEnvironment.h"` | before `:57` | nothing |
| before `:61` | nothing | `:60` | `#include "RunningExecutablePath.h"` |
| `:1689` | `time_limit_seconds_ > 0 ? static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND : 0` | `:1357` | `time_limit_ns_` |
| `:1692` | `time_limit_seconds_ <=` | `:1360` | `time_limit_ns_ ==` |
| `:1693` | `time_limit_seconds_` | `:1361` | `time_limit_ns_` |
| before `:1693` | nothing | `:1361` | `static_cast<uint64_t>(` |
| before `:1693` | nothing | `:1361` | `) * GST_SECOND` |
| `:1953` | `time_limit_seconds_` | `:1621` | `time_limit_ns_` |
| `:1954` | `uint64_t(time_limit_seconds_) * GST_SECOND` | `:1622` | `time_limit_ns_` |
| `:2179` | `static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND` | `:1847` | `time_limit_ns_` |
| `:2336` | `static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND` | `:2004` | `time_limit_ns_` |
| `:4225-4231` | `{"time-limit", 't', 0, G_OPTION_ARG_INT, &time_limit_seconds_, "Stop after processing this many seconds of video", "N"}` | `:3893` | `hm::application::TimeLimitOption()` |
| before `:4363` | nothing | `:4024` | `time_limit_ns_ = hm::application::TimeLimitNanoseconds();` |
| `:4369` | `time_limit_seconds_ <=` | `:4032` | `time_limit_ns_ ==` |
| `:4394` | `time_limit_seconds_` | `:4056` | `time_limit_ns_` |
| before `:4424` | nothing | `:4087` | `time_limit_ns_ % GST_SECOND != 0 \|\|` |
| `:4425` | `time_limit_seconds_` | `:4089` | `static_cast<int64_t>(time_limit_ns_ / GST_SECOND)` |
| before `:4570` | nothing | `:4236` | `hm::pipeline_internal::` |
| `:4913` | `time_limit_seconds_` | `:4579` | `time_limit_ns_` |
| `:4926` | `time_limit_seconds_ <=` | `:4592` | `time_limit_ns_ ==` |
| `:4952` | `time_limit_seconds_ <=` | `:4618` | `time_limit_ns_ ==` |
| `:4966` | `static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND` | `:4632` | `time_limit_ns_` |
| `:5044` | `time_limit_seconds_` | `:4710` | `time_limit_ns_` |
| `:5045` | `static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND` | `:4711` | `time_limit_ns_` |
| `:5084` | `time_limit_seconds_` | `:4750` | `time_limit_ns_` |
| `:5471` | `time_limit_seconds_` | `:5137` | `time_limit_ns_` |
| `:5490` | `time_limit_seconds_` | `:5156` | `time_limit_ns_` |
| `:5566` | `TakeReadyByte` | `:5232` | `application::TakeCommandByte` |
| `:5566` | `STDIN_FILENO,` | before `:5232` | nothing |
| `:7867` | `time_limit_seconds_` | `:7533` | `time_limit_ns_` |
| `:7868` | `static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND` | `:7534` | `time_limit_ns_` |
| `:9269` | `time_limit_seconds_` | `:8935` | `time_limit_ns_` |
| `:9585` | `time_limit_seconds_` | `:9251` | `time_limit_ns_` |
| `:10000` | `time_limit_seconds_` | `:9666` | `time_limit_ns_` |
| `:10025` | `time_limit_seconds_ <=` | `:9690` | `time_limit_ns_ ==` |
| `:10028` | `static_cast<uint64_t>(time_limit_seconds_) * GST_SECOND` | `:9693` | `time_limit_ns_` |
| `:11089` | `"nvidia\n"` | `:10754` | `hm::application::BackendName() << "\n"` |
| before `:11135` | nothing | `:10777-10778` | `if (const auto finished = hm::application::StartUp(argc, argv)) return *finished;` |

**Whose text moved.** `PipelineApp.cpp` is built on the sample's
`deepstream_app_main.c` ([unit 6](#unit-6-the-three-application-sources)),
so the new files were measured for that file's text. By the provenance
report's measure, 703 of the file's 11,235 lines hold part of a run of ten
tokens that the sample has, and of the 356 lines that moved four do: the
edges of the `--time-limit` entry, whose braces, commas and emptied strings
continue the neighbouring entries of the option table. No line of the
start-up's functions or of `main`'s block does.
`scripts/application_residue.py` at the head, with the new files named
beside its list, gives `DeepStreamApplicationStartup.cpp` this row: 419
lines; 1% of its runs in its closest file of the pinned commit,
`gstdsnvmultiurisrcbin.cpp`, and 0% of that file's in it; and by column:

- *In the base, 16*: lines that closest file has too. They are ten
  `#include` lines, six of this repository's headers, three of abseil's and
  `<unistd.h>`, and the six lines of the artifacts' paths, each read with
  its string emptied.
- *Elsewhere in 9.2, 14*: lines some other file of the pinned commit has.
  They are eight `#include <...>` lines, four lines of the option's entry,
  the `};` that ends the list of artifacts, and one `setenv`.
- *Earlier only, 0*: no line that only an earlier release has.
- *First commit, 38*: lines that are new with this file: the five functions'
  own lines, the `using` line and the like.
- *Later commits, 295*: lines this commit carried in from `PipelineApp.cpp`,
  a measured file, where later commits of this repository wrote them.

The two other new files, by the same script. `RunningExecutablePath.h`: 24
lines; 6% of its runs in the same closest file and 0% of that file's in it;
nothing in the base; 2 elsewhere in 9.2, the `#include` lines of
`<optional>` and `<string>`; nothing earlier only; 12 of its first commit;
and 4 that the commit carried in from `PipelineApp.cpp`, the function's
statements. `ApplicationStartup.h`: 41 lines; 3% and 0% against its closest
file, a C source of the pinned commit's skills (`ds_image_eval.c`); 1 in the
base, the `#include` of `<glib.h>`; nothing elsewhere, nothing earlier only;
10 of its first commit and none carried in.

So no new file carries a notice, each for what its row shows: what the
start-up's file shares with the pinned commit is `#include` lines, the six
artifacts' paths read with their strings emptied, four lines of the option's
entry, a `};` and a `setenv`, and no line of a function that moved; the
function's header shares two `#include` lines; the seam's header one.
`scripts/application_files.txt` is as it was: the unit renames and removes
no file of the list. `docs/gpu-backend-provenance.md` is the script's output
at this tree: the row of `PipelineApp.cpp` reads 10,881 lines where it read
11,235, no share moves, and no new file makes a row.

What the preparation does is in the order it was, and the head of
`DeepStreamApplicationStartup.cpp` says it: the replacement `nvstreammux` is
selected, which is the mux's choice of [seam 7](#the-seams); a launch from a
Bazel output tree has to find the six artifacts built with its executable,
and ends with 78 without one; a runtime cache and a GStreamer registry are
chosen and exported; the plugin and loader paths get the installation's and
DeepStream's directories; and a Bazel tree's plugins and runtime libraries
are staged under the runtime cache. Then the process executes itself again,
once, because the loader has read its path by then.
`HSTREAM_RUNTIME_ENV_READY` says that an environment was prepared and
`HSTREAM_RUNTIME_ENV_PID` by which process. Nothing but the application sets
them: the desktop prepares the same environment for its runner in
`HStreamWindow.cpp` and the installed `run.sh` in shell, and the runner
still prepares its own and is executed again under both. Neither names the
moved code, and neither changed.

`StartUp` is marked cold. It runs once in a process. While `main` alone
called this code the compiler saw that and compiled it for size, and for a
function of another file it does not: without the mark the same statements
are 48,848 bytes more of `hstream-cli`'s code on x86-64. With it the code is
1,520 bytes smaller there than it was, and 264 bytes larger on the Jetson.
The mark is for code that runs once: on code that runs more often it would
make the program smaller and slower.

**NVIDIA's side is a source, not a library.**
`DeepStreamApplicationStartup.cpp` is among the sources the NVIDIA
application compiles from its directory, as `DeepStreamPlayerFrameScan.cpp`
and `TensorRtModelCache.cpp` are, and no ROCm target names it: the AMD
application's sources are a list. A library of its own would need
`select_runtime_paths`, which both applications compile among their own
sources, so it would reach back into the program that links it. The build
file gains the tests' targets and nothing else. The command line of every
compile action that both commits have is the same: 1,876 actions under the
CUDA configuration on x86-64, compared by their defines, the order of their
include directories and every other option. The head has 14 more: the new
source in the application and in its test library, and the tests' own.

**Places the count did not have.**

- The four helpers and the block of `main`, above. Cut.
- `running_executable_path`, called from the start-up and from the shared
  `:4570`. It is portable and is a header's now.
- `main` gives one more answer by itself: `--program-batch-capabilities`
  prints `program-headless-v1`. It is left where it is. The word names the
  application's own batch capability and nothing of NVIDIA's. The AMD
  launcher does not know the option, and the workflow's setup asks an
  installed CLI for it (`scripts/hstream_workflow/setup_runtime.py`), which
  on AMD is the one application from the cutover on, when `--encode-job`
  runs there.
- `hm::gpu_preview::initialize_process()`, which `main` calls after
  diagnostics and the query modes. It is a call through `HmGpuPreview.h`
  already, a call an AMD side answers, and moving it into `StartUp` would
  change when it runs.

**Where the lines of `PipelineApp.cpp` stand.** The file is 10,881 lines,
354 fewer. A line that master `6994a8a76` has at L stands at:

| L | Stands at |
| --- | --- |
| 1 to 677 | L, but for the `#include` lines 52 to 60, one off |
| 709 to 891 | L - 31 |
| 1191 to 1685 | L - 330 |
| 1690 to 4224 | L - 332 |
| 4232 to 4361 | L - 338 |
| 4362 to 4423 | L - 337 |
| 4426 to 9999 | L - 334 |
| 10002 to 11111 | L - 335 |
| 11133 to 11235 | L - 354 |

A line number this document gives for the file, which is of `a565d5625`, is
24 lower than L up to its line 812 and 26 lower after. So the key handler's
`:5537-5541` and `:9669` stand at `:5229-5233` and `:9361`, and `main`'s
answer at `:11062-11064` stands at `:10753-10755`.

**The tests.** Three targets of `src/apps/hstream-cli` are new, and a fourth
that the application had, `pipeline_seek_admission_test`, has a new case.
All four are NVIDIA-only and in the ordinary suite. None needs a GPU, a
pipeline or a game. Where a host has an NVIDIA device, the first launch of
`application_launch_test` that reaches GStreamer opens it for a moment,
because the plugin scanner loads DeepStream's plugins: 386 MiB were seen on
the RTX 4090 for a fraction of a second, which a memory peak measured beside
it can show.

- `application_startup_test` is NVIDIA's side and the helpers it calls,
  linked without the application. It copies itself into a made-up tree and
  starts the copy as a launch, with a script for `argv[0]` that writes down
  what it is executed with. The trees are the three a launch can start from:
  a Bazel output tree with its source root, an installation, and a program
  in neither. It holds what the start-up exports, the order of the entries
  on its two paths and what it stages; the exit and its words for each of
  the six artifacts, for a tree without its shared-library tree, without
  ONNX Runtime and without one of its providers; the order of the candidates
  for the runtime cache, the cache of last resort and the launch that finds
  none; where the registry goes when the cache cannot hold it; what is
  staged over what an earlier process left; what stays of the launch's own
  variables; that a process which finds its own number prepares nothing and
  that one which finds the mark is not executed again; what a command that
  cannot be executed leaves; the forms of the time limit that are read and
  refused; and that a key is taken at its byte. Since a second list of edits
  found them unheld it also holds: a staged library, and ONNX Runtime, name
  the file itself where the tree links it, and the providers are the ones
  beside that file; of two missing artifacts the launch names the one the
  list has first; a file where the shared-library tree should be is a
  missing tree; the walk of that tree takes the file of ONNX Runtime's name
  and no other, the first of two, and ends the launch at one it cannot
  examine; ONNX Runtime without a parser library is staged, and so are the
  plugins of a `bazel-bin` beside a program in no tree; the directory of a
  library that is no plugin goes on the loader's path; a registry, a parser
  directory and a process number that the launch was given are replaced by
  the launch's own; a mark set to nothing is a mark, and a process that
  finds its own number without the mark prepares nothing and is executed
  again; a tree below a directory named `testutils` or `X.runfiles` stages
  no plugin, which is what this code did before it moved; a rejected subtree
  that cannot be read does not end the walk; a name with a directory is
  executed as it is and not handed to a shell; a temporary directory in
  which nothing can be made ends the launch. Every launch has a temporary
  directory of its own under its case's tree, so that a start-up whose
  candidates for the cache all fail leaves nothing in the host's. And the
  test holds: the cache of last resort is made under sixteen lengths of the
  temporary directory in a row; an entry of a rejected name is passed over
  before anything is asked about it, a link to itself among them; and a
  start-up that is given no arguments at all, a count without a name or a
  name without a count prepares, marks the environment and executes nothing,
  which the test's copy asks of `StartUp` itself, since Linux 5.18 gives a
  program that is started with no arguments an empty name. A launch that
  does not end in 30 s is a failed expectation and the test's end.
- `application_launch_test` launches the built `hstream-cli`, the two sides
  of the seam together, in trees it makes under its temporary directory: a
  hard link to one copy of the program where a Bazel output tree or an
  installation has it, and links to the build's own plugins and libraries.
  Every launch gets an environment made from nothing, and none starts a
  pipeline or opens a game: a launch ends at an answer, at a refusal, at the
  option table, in the recorder that stands for the process executed again,
  or, for the detection benchmark with a limit, at the configuration its
  tree does not have. It holds `main`'s order around the seam (the backend's
  name before anything is prepared, and in a tree that is refused); status
  78 and the words for a tree without each of the six artifacts, without its
  shared-library tree and without ONNX Runtime; the forms of `-t` that are
  read, and the ones GLib refuses with status 13; what a limit comes to
  under the player scan, the INT8 sampler and the detection benchmark; what
  the process that is executed again is handed; and an installation, whose
  parser library is named where it is installed. Since that list, too:
  `main` answers its batch capability in a tree that is refused and has
  started no diagnostics there, and a launch that goes on has one
  diagnostics session; the detection benchmark and the INT8 sampler refuse
  what stands beside the limit on the two lines of their tests. A launch
  that did not reach its recorder is a failed expectation with what the
  launch said, and a case that ends in an error leaves the other cases to
  run.
- `application_limit_length_test` is the application's own file with another
  side of the seam: the test defines the five functions itself, and its
  `--time-limit` reads seconds with a fraction. It calls
  `PipelineApplication::run` with a player scan's command line and holds
  that 1 and 300 s are taken, that 1.000000001, 1.5, 299.999999999,
  300.000000001 and 300.5 s are refused, and that a sampler's limit of a
  nanosecond is a limit. The application's test library holds NVIDIA's side
  too, in an object nothing else of it needs; the test's definitions are the
  program's own and are the ones called: after its five cases of whole
  seconds, which pass with either side, the test checks that its own side
  was asked five times and what it last gave, and fails there without.
- `pipeline_seek_admission_test` is the application's object with a test's
  access to it. Its new case asks the functions that keep a timed run's
  books what the limit comes to there, with no pipeline that plays: when the
  watchdog is armed, which is for a limited run that neither calibrates nor
  is the detection benchmark before its first frame
  (`reset_playback_timing_state`), and that progress is a position later
  than the last, for a limited run alone (`record_timed_run_progress`); that
  a minute without progress stops a limited run and no other, and that the
  minute starts over while the cropper waits for an operator, with an
  element of the test's own for the cropper (`check_for_interrupt`); that
  the horizon of a limited run whose sources give no duration is the limit
  (`playback_horizon_ns`); that a limited run and a playlist report the
  position their outputs completed and any other run asks its pipeline
  (`collect_progress_metrics`); and what the outputs' observer makes of a
  picture: counted for a limited run or a playlist, with its batch; a
  limited run's progress; and the stop asked for at the limit, or at a
  clip's end before it (`observe_processed_output`).

**What the tests hold: one sweep.** Two lists of single edits made by hand,
162 by the tests' author and then 24 by another hand, each found branches
that no test held, and a third list would find more: a list shows what its
maker thought of. So the list was made by a script, once, before anything
was run, and the claim is what it leaves: the branches the sweep's mutants
fail at are held, and the ones under the next heading are not. The script
makes every edit of fourteen kinds at every place of
`DeepStreamApplicationStartup.cpp`, and on the lines of `PipelineApp.cpp`
that the unit touched, the 40 places above. The kinds: the condition of each
`if` and of each `?:` made true and made false, with the condition still
evaluated; each operand of each `&&` and `||` dropped; each `!` dropped;
each comparison turned; each `return` in a branch removed; each statement
that is a call, that streams or that assigns deleted; one character of each
string literal changed; each `continue` and each `break` removed. In the
moved file each integer and each character literal is changed too, because
the second list found branches by changing a `1`. That is 544 mutants, 441
of the moved file and 103 of the 40 places, listed on December 26 at 05:44
PST, before the first was built. The script makes no edit of a declaration's
initializer, of the value a function returns last, of an argument of a call,
of the order of two statements or of arithmetic, so eight of the lines the
unit touched in `PipelineApp.cpp` have no mutant: the two `#include` lines,
the option table's entry, three arguments, the horizon's copy of the limit
and what `read_stdin_char` returns (`:52`, `:60`, `:3893`, `:1357`, `:4089`,
`:4236`, `:4711`, `:5232`). Each mutant was built at `ad28db09f`, which is
the tests as they are with master `f62785010` merged in, and run four at a
time, each test under a time limit of 300 s and a memory cap of 4 GB, in a
process namespace of its own where it can write the sweep's directory, a
`/tmp` of its own and nothing else; the unedited tests passed there first.
The moved file's mutants were run against `application_startup_test`, and
the 40 places' against `pipeline_seek_admission_test` and
`application_limit_length_test`, on `monster`. Every mutant those tests left
standing was then run again on `ripper`, which builds NVIDIA's configuration
and has no NVIDIA device, against the same tests,
`application_limit_length_test` and `application_launch_test`, which opens
such a device for a moment where a host has one.

| | The moved file | The 40 places |
| --- | --- | --- |
| Mutants | 441 | 103 |
| Do not build | 0 | 0 |
| Fail a test | 392, each at `application_startup_test` | 69: 42 at `pipeline_seek_admission_test`, 10 at `application_limit_length_test` and 17 at `application_launch_test` |
| Pass every test, with the bytes of the unedited build: the same program | 3 | 0 |
| Pass every test | 46 | 34 |

In all 461 fail a test, 83 pass every test and 0 do not build. A mutant that
fails is one that some test tells from the code: the first test that fails
ends it. One that passes every test is told from the unedited build by the
bytes of the application, of the test that compiles the moved file and of
the test library; where those are the same the mutant is the same program.

An outcome of a single edit can follow the length of a path, and the sweep
met that at one place: with the terminator of the pattern that `mkdtemp` is
given taken out (`:134`), what the call reads behind the pattern follows the
pattern's length, and the mutant passed at 4 of every 16 lengths of the
test's directory, until the case made the cache of last resort under sixteen
lengths in a row, at one of which the allocator's block ends where the
pattern does: at 32 lengths of that directory in a row the mutant now fails
at each.

**What no check holds.** The sweep's 83 mutants that pass every test, by the
line each edit begins on: lines of `DeepStreamApplicationStartup.cpp` where
no file is named, and of `PipelineApp.cpp` as it stands since this unit.
Each entry says what the lines are and what it would take to tell a mutant
there from the code. None is called the same as the code, but the ones that
have the unedited build's bytes.

- `:50`, `:52`, `:60`, 3 mutants, the same bytes: the other architecture's
  names (`aarch64`, `_solib_aarch64`) and the name of neither, which x86-64
  does not compile. It would take the Jetson's build: its run of the tests
  reads the two names, and no mutant is run on the Jetson.
- `:69`, 1 mutant: `g_free(digest)`, the 65 bytes of the host key's digest,
  once in a launch. It would take a leak checker.
- `:78`, 1 mutant: `dir.empty() ||` before `!fs::is_directory(dir)`: an
  empty name is no directory, so the second test answers for the first. It
  would take a file system on which the empty name is a directory.
- `:110-111`, 2 mutants: an empty candidate for the runtime cache is passed
  over; nothing makes one, since a variable set to nothing adds no candidate
  and the root's candidate has a name. It would take another source of
  candidates.
- `:113`, `:115`, 2 mutants: a candidate that could not be made is passed
  over at once; without that it is passed over two lines on, where no probe
  can be made in it. It would take a directory that cannot be made and can
  hold a new directory.
- `:114`, `:119`, `:121`, `:127`, `:266`, `:329`, `:358`, 7 mutants:
  `ec.clear()` before a call of the library that sets or clears the code
  itself. It would take a call that leaves the code as it found it.
- `:120`, `:214`, `:237`, `:290`, `:355`, `:359`, 6 mutants: the error code
  tested once more, after `||` or `&&`, beside a call of the library that
  returns false when it sets the code. It would take a call that succeeds
  and sets the code.
- `:125`, 1 mutant: the probe that was just made cannot be removed, and the
  candidate is taken all the same. It would take another process that
  changes the candidate between two calls.
- `:149`, 2 mutants: `unknown-output`, the name for a `bazel-bin` whose
  parent has no name. It would take a `bazel-bin` directly in `/`, which a
  test cannot make.
- `:157`, 1 mutant: `!ec` before a stale link is removed: after one removal
  has failed no later link is removed. It would take two links in one
  directory of which one can be removed and one cannot: entries of two
  owners.
- `:163`, 1 mutant: `!ec` in the walk's condition: a walk that fails is at
  its end by the library's rule. It would take an iterator that fails and is
  not at its end.
- `:174`, 1 mutant: `ec ||` before the test for a regular file: the walk's
  condition has just found the code clear. It would take a statement between
  the two that sets it.
- `:186`, 2 mutants: the position from which `rfind` looks for a plugin's
  prefix, 0 or 1: a prefix cannot stand at both, so both answer whether the
  name begins with it. It would take a name that holds the prefix at 0 and
  at 1.
- `:189-190`, 2 mutants: a plugin that is a regular file and cannot be
  resolved is passed over. It would take the file going between two calls.
- `:224-225`, 2 mutants: a `bazel-bin` that is no directory: nothing is
  staged; without the test the next one answers the same, since a tree whose
  program is in its `bazel-bin` has one. It would take a Bazel tree's
  program outside its `bazel-bin`.
- `:268`, 1 mutant: the block for a link that could not be made, entered for
  one that was made: the link resolves to the file it was made for. It would
  take a link that does not resolve to its target right after it was made.
- `:271`, 1 mutant: `!existing_ec &&` before the comparison: a link that
  does not resolve compares unequal by itself. It would take a failed
  resolution that leaves a path equal to the target.
- `:300-301`, 3 mutants: the mux's choice fails, and its message: it fails
  only when the environment cannot be added to. It would take a process
  without memory for one more variable.
- `:305`, `:381`, 6 mutants: the launch's own name as the program's path,
  where the kernel does not name the program's file: its absence, and which
  argument it is. A start-up that is given no name is held; these six need
  the kernel's name gone. It would take a launch without `/proc`.
- `:307`, 2 mutants: the working directory that cannot be read is given as
  none, and `select_runtime_paths` asks for it itself when it is given none.
  It would take a launch whose working directory is gone, in which both give
  none.
- `:321`, `:388`, 2 mutants: the overwrite flag of a `setenv` that is
  reached only when the variable is not set. It would take a variable that
  is set between the test and the call.
- `PipelineApp.cpp:1360`, `:1361`, `:1621`, `:1622`, `:1841`, `:2004`, 10
  mutants: the limit where a game's configuration is resolved and the
  pipelines are made (`configureInstances`, `createPipelines`): the clip
  end's watchdog, the end of a bounded source, the player scan's plan and
  its duration. It would take a game with its calibration, and a GPU for the
  run: `clip_length_test` and the sessions run these lines, and no mutant
  was run under them.
- `PipelineApp.cpp:4579`, `:9666`, 2 mutants: `!player_frame_scan_ &&`: a
  player scan arms no watchdog before its first observation, and the
  outputs' observer leaves a scan's pictures to the scan. It would take a
  player scan's object, which is made for a calibrated game from its saved
  mask.
- `PipelineApp.cpp:4618`, `:4632`, 10 mutants: which frames a bounded run
  holds (`bound_playback_frames`): the count of pairs its cameras are given,
  of the clip's length or else the limit's. It would take an application
  context with its configurator, which is made by resolving a game's
  configuration, and paired sources: the function asks the configurator
  whether the run calibrates. `clip_length_test` and the sessions run these
  lines, and no mutant was run under them.
- `PipelineApp.cpp:7533`, `:7534`, 4 mutants: the seek's target clamped to
  the limit (`seek_runtime_impl`). The two mutants that take the clamp away
  leave a target that the clamp to the horizon bounds a few lines on, and a
  limited run's horizon is its limit or less; the two that clamp a run
  without a limit put its target at zero. It would take a seek that is
  admitted in a pipeline that plays: `pipeline_runtime_control_test`, a
  manual GPU test, seeks, and no mutant was run under it.
- `PipelineApp.cpp:8934`, `:8935`, 4 mutants: the watchdog armed again when
  a calibration that needs no restart completes (`handle_element_message`).
  It would take the stitcher's completion message for a calibration whose
  saved artifacts validate: a calibrated game.
- `PipelineApp.cpp:9250`, `:9251`, 4 mutants: the watchdog armed again when
  playback restarts after a calibration
  (`rewind_after_stitching_calibration`). It would take pipelines that
  calibrated and are restarted: a game and a GPU.

And beside the sweep, which only makes the edits of its kinds:

- The order in which the two marks are set. Nothing reads it, and the test
  says so where it reads them.
- The whole text of `--help` and `--help-all`. The probe compared it at base
  and head; of it a test holds the limit's entry, field by field.
- A launch under all the variables a desktop gives its runner at once. The
  probe compared what such a launch hands on; the tests hold the stale
  parent, the named cache and the named registry one at a time.
- The limit under a GPU, by a test of the ordinary suite.
  `clip_length_test`, a manual GPU test, passes at base and code commit, and
  no edit of the unit was run under it. One edit, the clip end's watchdog in
  nanoseconds, was shown on the RTX 4090 by a run that a clip end bounds: it
  ended with status 1 and a horizon of 8 ns.

**Measure.** Master `6994a8a76` against the code commit `4b0095fbf`, and the
tests of `f65e5f6e1`, of `14ceb5ab9` and then of `78b3eb9c3` on it. Three
hosts built: `ripper` (x86-64, for the comparisons of outputs and objects,
the probe, the single edits and the sweep), `monster` (x86-64, the RTX 4090:
the suite, the reference run and the sessions ran its own build of the same
commits, and the sweep's first pass ran there) and `stubby` (the Jetson,
natively); `rocky` built for ROCm. What shows that the application does the
same is the unoptimised comparison, the suite, the sessions, the probe and
the tests; what shows that it is as fast is the reference run and the
start-up's times.

- *Built.* `//...` and one more target, at the base from nothing with no
  cache and then at the code commit, in one clone and one output root, every
  output hashed. On x86-64, with `configurator_guard`, 8,942 of the base's
  8,965 outputs are the same bytes; natively on the Jetson, with the same
  target, 8,954 of 8,977; under ROCm, with `hstream-cli-streaming`, 8,457 of
  8,458. The 23 that differ on NVIDIA are the same on both hosts: seven
  objects (`PipelineApp` in `hstream-cli`, in `configurator_guard` and twice
  in the application's test library, and the three tests that include
  `PipelineApp.h`), their four dependency files, the test library's two
  archives and two shared objects, five programs (`hstream-cli`,
  `configurator_guard` and the three tests), the two lists of files of
  `no_python_runtime_test`, which names the runtime sources, and the build's
  copy of `LoadSnapshotScratch.h`. That copy is the one output that differs
  under ROCm. The desktop, every plugin and every other program are the same
  bytes. Three files that an AMD build reads changed: a comment in
  `LoadSnapshotScratch.h`, a comment in `LoadSnapshotScratch.cpp`, whose
  objects are the same bytes, and the application's build file, which gained
  NVIDIA-only tests.
- *By symbol, unoptimised.* The objects are compared, the base's
  `PipelineApp.o` against the head's and `DeepStreamApplicationStartup.o`,
  with every place the assembler left to the linker named by its relocation.
  Compiled without optimisation and with `__LINE__` fixed, 12,731 of the
  base's 12,750 functions have the same instructions at the head, on x86-64
  and on the Jetson alike. The 18 that differ are
  `configure_pipeline_runtime_environment`, in its one call to
  `running_executable_path` under the new name, the twelve functions that
  name the limit, `run`, the constructor's two symbols, `read_stdin_char`
  and `main`. That is the proof that the statements moved unchanged.
- *By symbol, optimised*, which is what is built for use. On x86-64, 73 of
  1,100 functions differ, 12 are only at the base and 19 only at the head;
  on the Jetson 61 of 969, 4 and 17. Of the 73 symbols, 21 are of the
  sixteen functions the unit edited (three cold parts, `main`'s and the
  constructor's second symbol among them), 5 are of functions it moved, 18
  are the application's own and unedited, and 29 are inline functions of
  headers; of the Jetson's 61, 17, 5, 16 and 23. The unedited ones differ
  because GCC decides for a whole file what it inlines, clones and splits,
  and the file is 354 lines shorter: `parse_time_option`,
  `parse_nearest_time_option`, `resolve_asset_config_path`,
  `commit_runtime_property`, `reapply_runtime_properties`,
  `remember_scoreboard_selection`, `inspect_pipeline_graph_runtime`,
  `inspect_element_properties_runtime`, `make_terminal_progress_snapshot`,
  `configure_rink_mask_preparation_pipeline`, `SnapshotTelemetryConfigFiles`
  and a lambda of `configure_source_preview_sinks` on x86-64, with their
  cold parts; the Jetson's are those without `commit_runtime_property` and
  with `perf_cb`, `seed_runtime_playtracker`, `is_preview_overlay_command`
  and `selected_benchmark_detector`. None of them runs per frame. Two
  functions that run for every output buffer differ, and both are edited,
  since they name the limit: `observe_processed_output`, 1,577 bytes at the
  base and 1,553 at the head on x86-64, 1,416 and 1,384 on the Jetson; and
  `record_timed_run_progress`, 160 and 164, and 132 and 132. In the linked
  x86-64 program 18 weak functions, which are inline functions of headers
  and instances of templates, have another size than at the base, and 3 are
  only at the head. Whose copy the linker kept is read from `nm -S` of the
  two programs and of the objects. Of the 18, 3 are the new object's copy,
  for every caller: `std::filesystem::path`'s copy constructor under its two
  symbols, 183 bytes where it was 81, and `operator/`, 242 where it was 138.
  14 are `PipelineApp.o`'s own copies, compiled otherwise, and the new
  object defines none of them: two of YAML's `operator[]`, 2,091 to 2,037;
  three destructors of `TempFile` and the disposal of a shared one; four
  destructors of `StatusOrData`; two functions of `std::vector`;
  `configure_rink_mask_preparation_pipeline`; and a lambda of
  `SnapshotTelemetryConfigFiles`. One, `operator<<` of a path, 1,005 to 896,
  is a third object's, since `PipelineApp.o` emits none at the head. The 3
  at the head alone are `running_executable_path`, of which the new object's
  copy of 1,791 bytes is kept where `PipelineApp.o` has one of 934, and a
  move constructor of `RuntimePropertyOverride` under its two symbols, which
  `PipelineApp.o` emits at the head and inlined at the base. `hstream-cli`'s
  code is 1,520 bytes smaller on x86-64 and 264 bytes larger on the Jetson.
  The reference run and the start-up's times are what says that none of this
  is slower.
- *Tests.* The CUDA suite on `monster`: 428 pass and 8 are skipped at the
  base, 429 and 8 at the code commit, the one more being
  `application_startup_test`. With the three tests the suite is 431 and 8:
  against the code commit's run the ids differ in `application_launch_test`
  and `application_limit_length_test`, new. That run was made before the two
  launching tests printed their count of launches, which is all that
  `f65e5f6e1` adds to it. At `f65e5f6e1` the three tests pass three times
  each on `monster` and once natively on the Jetson, with 45 launches in
  `application_startup_test` and 51 in `application_launch_test` by their
  own count on both hosts. At `14ceb5ab9`, which adds cases to two of the
  three tests and no test, the three pass three times each on `monster`,
  with 66 launches in `application_startup_test` and 58 in
  `application_launch_test` by their own count, and once natively on the
  Jetson. The suite has the 439 ids of the run before it: 429 pass, 8 are
  skipped, and 2 fail in that run and pass alone five times of five,
  `dsfieldmask_load_existing_mask_test` and `runtime_worker_test`, neither a
  test of this unit, in a run beside other tasks' builds. At `ad28db09f`,
  the merge that holds the tests of `78b3eb9c3`, which adds cases to
  `application_startup_test` and to `pipeline_seek_admission_test` and
  changes no source of the application, the four tests pass ten times each
  on `monster`, with 85 launches in `application_startup_test` and 58 in
  `application_launch_test` by their own count each time, and three times
  each natively on the Jetson, with the same counts. The suite at it on
  `monster` has 443 ids: 435 pass and 8 are skipped. At master `f62785010`,
  in the same place, it has the other 440: 431 pass, 8 are skipped, and one
  fails in that run, `ui_diagnostics_test`, a test of the desktop that
  passes at the merge and, alone, at master five times of five. The target
  kinds hold at it in both configurations: of 1,352 rules a CUDA build has
  1,194 and leaves out 157 as AMD-only and one by a constraint of its own,
  and a ROCm build has 1,048 and leaves out 304 as NVIDIA-only.
  `hstream_ui_test`, which holds the desktop's launch, passes at each.
  `clip_length_test`, the manual GPU test of which frames a bounded run
  publishes, passes at base and code commit, and its ten cases print the
  same counts. Under ROCm 374 pass and 63 are skipped at the code commit,
  and the target kinds hold in both configurations.
- *The reference run*, `monster`, RTX 4090, three runs a side. Standard
  profile: 77.293 fps at the base and 77.318 at the head, with 7,347 MiB of
  device memory at both. Low profile: 69.007 and 69.111, with 5,007 MiB at
  both. Every run delivers 3,597 pairs with a horizon of 60 s.
- *Start-up*, `monster`. The step the moved code is in is `process`, from
  the kernel's start of the process to the first stage: the preparation, the
  execution again and the loader twice. Ten recordings a side, medians at
  the base and at the head: `bounded-run` 278.4 ms and 272.6 ms, and 4,997
  ms and 4,970 ms from the process's start to the first batch; `keys` 257.1
  and 258.5, 4,884 and 4,841; `low-memory` 253.2 and 255.3, 4,925 and 4,957;
  `clean`, which starts no pipeline, 269.5 and 274.8.
  `scripts/calibration_timeline.py` gives the same steps. The ten `archive`
  recordings do not agree: 259.4 and 275.1, 5,238 and 5,548. They were ten
  of the base and then ten of the head, on a host that other builds share.
  So base and head were launched in turn, seven rounds. By round, head less
  base: `process` is longer in 6 of the 7 rounds of `bounded-run`, by 12.5
  ms in the median, and shorter in 6 of the 7 of `archive`, by 2.6 ms; the
  time to the first batch is longer in 3 of 7 and shorter in 4 for
  `bounded-run`, median -13.5 ms, and shorter in 6 of 7 for `archive`,
  median -219.6 ms. Without the GPU, on `ripper`, 150 rounds in turn of
  `--version`, which goes through the whole start-up and ends at the option
  table: 460.0 ms and 461.4 ms from fork to exit; by round the head is 1.83
  ms shorter on average with a standard error of 1.69 ms, longer in 71
  rounds and shorter in 79. No difference stands above what the host does
  from one launch to the next.
- *Sessions*, `monster`, with the session comparison of
  https://github.com/cjolivier01/HockeyMONStream/pull/722 at its commit
  `f4101e257`, which was in review. Once that tool is on master the sessions
  are recorded once more with it, master at this unit's merge against the
  commit before it, as a check after the merge. Ten recordings a side of
  `bounded-run`, `keys`, `clean`, `version`, `backend`, `runtime-info`,
  `low-memory` and `archive`: the base's ten are equal in every session and
  the head's ten are equal to them, with no recording set aside. `version`
  is counted from a second set: the first launch in a new scratch directory
  builds the GStreamer registry and prints the plugin scanner's two
  warnings, at base and head alike, and those two first recordings are equal
  to each other once the scanner's process number and time are replaced. On
  the Jetson, three a side of the seven without `archive`: the same. What
  the tool reads as any value was read in the raw output: 300 pairs, 300
  pictures and a horizon of 5 s in each of the 40 recordings of
  `bounded-run` and `archive`, 180, 180 and 3 s in the 20 of `low-memory`;
  in `keys`, 6 to 7 pictures between the last progress record and the end
  that `q` makes, at base and head, and on the Jetson 9 to 10 at the base
  and 10 at the head. The whole output of every recording was compared too,
  by the lines only one side prints, with numbers and paths replaced; that
  compares which lines are printed, not their order or their count. On
  `monster` `backend`, `bounded-run`, `clean`, `runtime-info` and `version`
  have no such line; `archive` has three, `keys` two and `low-memory` four:
  a GStreamer complaint the tool's page knows to come and go, and progress
  lines that differ in their bar or their speed's second decimal. On the
  Jetson `bounded-run` has five and `low-memory` one, all progress lines,
  and the five other sessions none.
- *What no session does* was first shown by a probe of the built application
  at base and head, 58 launches a side with no pipeline started (9 answers
  and refusals, 15 forms of `-t`, 16 limits under the player scan, the
  sampler and the detection benchmark, 10 executions again, 8 trees), whose
  256 files a side are the same on x86-64 and on the Jetson but for the line
  number in the application's own error prefix. A probe is run once. The two
  launching tests hold in the repository what it showed, in launches of
  their own, but for two things: the whole text of `--help` and
  `--help-all`, of which `application_startup_test` holds the limit's entry
  field by field; and a launch under all the variables a desktop gives its
  runner at once, of which the tests hold the stale parent, the named cache
  and the named registry one at a time.
- *The sweep*, at `ad28db09f`, on `monster` and then `ripper`, each test in
  a process namespace of its own. 544 mutants made by a script and listed
  before any was built: 461 fail a test, 0 do not build and 83 pass every
  test, which are named by line under "What no check holds". The list was
  run whole once before, on `ripper` at `14ceb5ab9`: 414 failed a test and
  130 passed every test, and the cases of `78b3eb9c3` are for what a case
  could reach of those. Before it there were two lists made by hand, and the
  cases they led to are in the tests. The author's 162 edits ran at
  `37ab8a880`, a state of the tests before `f65e5f6e1`, which adds one
  launch, the end for a launch that does not end and the counts to it (22
  lines added, 3 removed, tests only): 144 failed the test named for them,
  which stands since the tests only gained checks; 17 passed the two tests
  of the start-up, the only ones they were run against; one needs the GPU.
  The 24 by another hand ran at `e993b64b9`: 14 passed every test. With the
  cases of `14ceb5ab9` six of the 17 fail a test, and so does each of the
  14: the twelve of the moved file were run again at that commit, and the
  two of `main`'s order at an earlier state of its launch test, to which the
  commit only adds launches. The sweep's counts take the place of both
  lists.
- *After taking master.* Master was taken three times, each time by a merge
  commit. The first is `a4b965551`, of master `b36954439`: documents, a
  skill and the pin's scripts. What a merge asks to be made again was made
  at `7ba2e52c5`, a state of that merge that differs from it in one
  paragraph of this section and nothing else: the provenance report by its
  script is the committed document, the residue rows of the three new files
  are the ones above by the script as master had it then, and the tests of
  `//scripts/...` and `//third_party/...` pass in the CUDA configuration and
  under ROCm, 44 with 1 skipped in each. The second is `71754a2a1`, of
  master `f2235f946`: the desktop's files and their documents. At it the
  report is again the committed document, the rows are the same, and the
  same tests pass with the same counts in both configurations. The tables of
  every action's digest for `//...` at master, at the tests' commit and at
  the merge, made in one clone a configuration, say which actions of the
  merge are neither master's nor the tests' commit's. Under ROCm none: each
  of the merge's 10,753 outputs has master's digest. Under the CUDA
  configuration 10,917 of 11,193 have master's, 268 the tests' commit's, and
  8 are new, all of them of one test, `no_python_runtime_test`, whose list
  of runtime sources holds files of both sides; it was built and run at the
  merge, and passes. The third is `ad28db09f`, of master `f62785010`: unit 9
  of the one application and six other pull requests, 76 paths, with sources
  and a build file of the application among them. Nothing conflicts: git
  merges by itself the three files that both sides changed, the
  application's build file, where master's `application_header_test` stands
  beside the unit's tests, this document and `docs/game-storage.md`, and the
  other 73 paths are master's files. At it the report is the committed
  document, the rows are the same, and the same tests pass with the same
  counts in both configurations. Under ROCm each of the merge's 10,997
  outputs has master's action digest. Under the CUDA configuration 11,018 of
  11,294 have master's and 48 that of the head before the merge; 228 are
  new: outputs of the application's targets that are made of both sides'
  files, and of `no_python_runtime_test`, which lists the runtime sources
  and passes in the suite at the merge. The application's targets among them
  were built at master, at the head before the merge and at the merge, in
  one clone: each of their 78 objects at the merge is the bytes master has
  for it or the bytes the head before has for it, the objects of
  `PipelineApp.cpp`, of `DeepStreamApplicationStartup.cpp` and of the tests
  among the latter, and `hstream-cli` and the application's test library,
  which link both, are new. The command line of each of the 1,884 compile
  actions that master has is master's at the merge, and those of the 18
  compile actions of the unit's sources and tests are the head before's.
  Compiled without optimisation, the objects of `PipelineApp.cpp` and of the
  start-up are the same bytes at the merge as at the head before it, and
  against master's they differ in the functions in which the code commit
  differed from its base, the comparison's text line for line: 18 differ, 1
  is only at master and 32 are only at the merge.

Not done here: the desktop's own copy of the staging in `HStreamWindow.cpp`
and the installed `run.sh` are as they were, and so is everything an AMD
build compiles. No AMD side is written: [unit 22](#the-order) writes the one
that refuses, and unit 23 puts the launcher's cleans behind `StartUp`.
`--time-limit` still reads whole seconds on NVIDIA and nothing but a test
reads another form.

### Unit 12: version and device identity

Built. It is the second of the eleven cuts. Files: `BackendIdentity.h` and
`DeepStreamBackendIdentity.cpp`, new, beside `PipelineApp.cpp` in
`src/apps/hstream-cli`; `PipelineApp.cpp`, `PipelineApp.h` and
`configurator.cpp`; `BackendIdentityTest.cpp`,
`BackendIdentityLaunchTest.cpp`, `BackendIdentityMainLoopTest.cpp`,
`BackendIdentityDeviceTest.cpp` and `BackendIdentityNoRuntimeTest.cpp` with
their targets; in `src/libs/common` the header target
`tensorrt_gpu_identity_headers` and `TensorRtGpuIdentityHeadersTest.cpp`; a
`rebuilt` line of the manifest for NVIDIA's side, with the pin's list of
such files; and that source's line in `scripts/application_files.txt`.

**The seam** is one header, `BackendIdentity.h`, with five functions of
`hm::application`. It names `absl::StatusOr` and `std::string` and nothing
of CUDA or of the SDK. Its three callers are in `PipelineApp.cpp`: `run`,
`createMainLoop` and `main`.

| Function | What the application's file asks | NVIDIA's side, which is the base's code but for one initialiser |
| --- | --- | --- |
| `PrintVersion(with_dependencies)` | To print the version text. Without dependencies it is what `--version` answers, with them what `--version-all` answers | `deepstream-app version` from the sample's version header, then the SDK's `nvds_version_print`, and with dependencies its `nvds_dependencies_version_print` |
| `PrintInferenceRuntime()` | To print what `--tensorrt-runtime-info` answers, and the status the launch ends with | The block of `main`: the version of the TensorRT library that DeepStream's `libnvds_infer.so` loads, with device 0's unique id and name, and 0; or `Cannot inspect DeepStream TensorRT runtime and GPU 0` and 1 |
| `DeviceName(device)` | A device's name in the form an engine file's name carries | `hm::inference::TensorRtGpuName(device)` |
| `EnginePath(path, device_name)` | The path with every `{gpu}` replaced by that name | `hm::inference::ResolveGpuEnginePath(path, device_name)` |
| `DeviceIsIntegrated()` | Whether the device this thread uses is an integrated one. `createMainLoop` asks before it pauses a pipeline for the models to initialise, off aarch64 only | `cudaGetDevice`, `cudaGetDeviceProperties` and the property `integrated`; false where CUDA has no device |

**The row's 16 names and 4 calls**, found by their content at `9abdec612`.
The count holds. One place is in both: the name `TensorRtGpuName` in `main`
is also one of the four calls.

| Place at `9abdec612` | Names or call | Where it is now |
| --- | --- | --- |
| `PipelineApp.cpp:3251-3253`, `createMainLoop` | `cudaGetDevice`, `cudaDeviceProp`, `cudaGetDeviceProperties` | `DeviceIsIntegrated` |
| `:4157-4158`, `run`, `--version` | `NVDS_APP_VERSION_MAJOR`, `_MINOR`, `_MICRO`, `nvds_version_print` | `PrintVersion(false)` |
| `:4164-4166`, `run`, `--version-all` | the three macros, `nvds_version_print`, `nvds_dependencies_version_print` | `PrintVersion(true)` |
| `:10827-10828`, `main`, `--tensorrt-runtime-info` | `cudaDeviceProp`, `cudaGetDeviceProperties`, `cudaSuccess` | `PrintInferenceRuntime` |
| `:10841`, the same block | the call `SanitizeGpuName(device.name)` | went with the block |
| `:10846`, `main`, `--resolve-engine-path` | the name and the call `TensorRtGpuName(0)` | `DeviceName(0)` |
| `:10851`, the same block | the call `ResolveGpuEnginePath(argv[2], *gpu)` | `EnginePath(argv[2], *gpu)` |
| `configurator.cpp:4834`, `apply_gpu_memory_profile` | the call `CudaGpuTotalMemoryBytes(gpu_id)` | `hm::inference::GpuTotalMemoryBytes(gpu_id)`, which is not the seam's |
| `PipelineApp.cpp:80` and `PipelineApp.h:11` | the two includes of `cuda_runtime_api.h` | gone |

**Where the plan was wrong.** The table under [the order](#the-order) and
the list of the seams' interfaces are kept as the plan had them. Row 12's
count holds. Item 10 of the interfaces has four answers for this seam: the
version text, the device's name, its memory, the path of an engine for it.
Three of the four were built as the seam's, and two more had to be.

- *The device's memory is not the seam's.* `CudaGpuTotalMemoryBytes` was one
  line that returned `GpuTotalMemoryBytes` of `common/GpuMemoryProfile`,
  which both backends build from one source and which the AMD launcher and
  the desktop already ask. The configurator asks that function and includes
  its header in place of `TensorRtGpuIdentity.h`. NVIDIA makes the same
  query and words a failure as before, no AMD side has to be written, and
  the tests that compile `configurator.cpp` without the application's other
  sources need nothing new. `CudaGpuTotalMemoryBytes` stays in
  `common:tensorrt_gpu_identity` and has no caller in the application.
- *What `--tensorrt-runtime-info` answers is a fifth function.* It prints
  the inference runtime's version and the device's unique id beside its
  name, and none of the four answers gives the first two. The block of
  `main` is NVIDIA's side whole.
- *Whether the device is integrated is a sixth question*, and none of the
  four answers it. The `#if !defined(__aarch64__)` around it stays in
  `createMainLoop`: it tests the architecture and not the backend, and the
  Jetson's `createMainLoop` compiles neither the question nor the pause it
  decides.

**What moved**, by line of `PipelineApp.cpp` at `9abdec612`:

| Lines | What | Where it is |
| --- | --- | --- |
| `:3250-3253`, 4 | The device query of `createMainLoop` | The body of `DeviceIsIntegrated`, which returns `prop.integrated`, with the properties initialised to zeros (below) |
| `:4156-4158` and `:4163-4166`, 7 | The statements of `--version` and of `--version-all` | The body of `PrintVersion`: the two that both had, and the third behind `if (with_dependencies)` |
| `:10823-10843`, 21 | The block of `--tensorrt-runtime-info` | The body of `PrintInferenceRuntime`, with `return 1` and `return 0` where the block had `return finish(1)` and `return finish(0)`: `main` hands the status to `finish` |
| `:80`, `:81`, `:126`, `:149` | `<cuda_runtime_api.h>`, `<dlfcn.h>`, `deepstream_app_version.h`, `nvds_version.h` | NVIDIA's side includes them; nothing left in the file names what they declare |

By tokens, with comments left out and strings kept, each piece stands in its
function of NVIDIA's side but for the tokens this table names and the two
braces of that initialiser (4 pieces, 256 tokens). `DeviceName` and
`EnginePath` are one new statement each. `PipelineApp.cpp` differs from its
base in 17 places, `PipelineApp.h` in 1 and `configurator.cpp` in 3, which
are the lines this section names and `#include` lines.

Four of the five functions are marked cold: each runs once in a process, in
a launch that asks one of the four questions and ends. `DeviceIsIntegrated`
is not marked. It runs once for each pipeline `createMainLoop` creates, and
no function of the seam runs for a frame or a buffer.

**NVIDIA's side is a source, not a library.** The application compiles
`DeepStreamBackendIdentity.cpp` from its directory, as it compiles
`DeepStreamApplicationStartup.cpp`: `hstream-cli`, `configurator_guard` and
the application's test library take it from the sources' list, and no ROCm
target compiles it. One target that a ROCm build has names it: the pin's
file group, which holds every file with a `rebuilt` line for the pin's tests
to read. The build file gains the tests' targets and one exported file.

**No state lives behind this seam.** `print_version_` and
`print_dependencies_version_` stay the application object's members, set by
the option table. Four of the five functions ask CUDA or the SDK when they
are called; `EnginePath` only puts a name into a string. None keeps
anything. `main` and `run` ask once in a process that then ends, and
`createMainLoop` asks once for each pipeline it creates.
`PrintInferenceRuntime` loads the SDK's library and closes it again, as the
block did: `backend_identity_device_test` counts one closing on each way
out.

**No shared statement is one that only another backend reaches.** One branch
of the shared file is reached by no host the project has: off aarch64, a
device that is integrated gets no pause for the models. It is the sample's
and stands as it stood. The x86 hosts have discrete devices and the Jetson
compiles the block out. `backend_identity_main_loop_test` reaches it all the
same, with a side of the seam whose answer the test chooses.

**One statement of NVIDIA's side is not the base's.** In `createMainLoop`
the device's properties were declared and then filled by
`cudaGetDeviceProperties`. Where CUDA has no device the query fails and
writes nothing, and `integrated` was read all the same: from
`createMainLoop`'s frame at the base, and after the move from
`DeviceIsIntegrated`'s. A value that nothing wrote cannot be said to be the
same in another frame, so the function is given a defined one: the
properties start as zeros, `struct cudaDeviceProp prop{};`
(`DeepStreamBackendIdentity.cpp:95`), and the answer without a device is
false. False is the answer every device of an x86-64 host gives, where alone
the function is asked and no device is integrated, so a launch without a
device goes the way every launch there goes until the first change of state
that needs the device. That is the one consequence a launch can see. A
launch that creates its pipeline with no CUDA device (`CUDA_VISIBLE_DEVICES`
empty, launched 3 times a side on the RTX 4090's host; a value that names a
device that is not there leaves CUDA without one in the same way) asks for
`PAUSED` first and fails there, with `Failed to set pipeline to PAUSED`. The
base read the unwritten value as true in each of those launches, asked for
`PLAYING` at once and failed with `can't set pipeline to playing state`. The
status is 13, as it was, and of the lines 5 are the base's alone and 3 the
head's, named where the round is measured below. What the base read there is
not something it did: it is what stood in that memory. No launch with a
device differs: there the query writes the properties as it did,
`backend_identity_test` holds the function's answer to CUDA's own on every
host it runs on, and the 4 instructions that set the properties to zero are
all that the statement changes in the application's objects; the launches,
the suite, the sessions and the reference run of the measure were made with
a device and stand.

**Whose text moved.** `PipelineApp.cpp` is built on the sample's
`deepstream_app_main.c` ([unit 6](#unit-6-the-three-application-sources)),
and two of the passages that moved are that file's: the version statements
and the device query. The pinned commit has them at its lines 638 to 648 and
627 to 630, and the provenance report's measure lists their lines among
those of `PipelineApp.cpp` that share a run of ten tokens with the sample.
So NVIDIA's side takes the notice with it: `DeepStreamBackendIdentity.cpp`
opens with `PipelineApp.cpp`'s two comments, the manifest records it with a
`rebuilt` line on the same file and hash, and `LICENSING.md`, the pin's
`README.md` and `AGENTS.md` count one more file built on NVIDIA's.
`scripts/application_residue.py` at this unit's last commit of sources, with
the header and the tests named beside its list, gives the source 98 lines: 8
in its base, which are lines of those two passages and `#include` lines; 7
that another file of the pinned commit has, which are `#include` lines and a
statement that prints a string; 0 that only an earlier release has; 27 of
its first commit, which is this unit's, in no release; and 8 that the commit
carried in from `PipelineApp.cpp` and later commits of this repository
wrote. `BackendIdentity.h`, 40 lines, has no base in the sample. The measure
finds 3 of its lines in the SDK header nearest to it, a Prometheus header:
`#pragma once` and its two `#include` lines. It finds 0 elsewhere in the
pinned commit, 0 in an earlier release alone and 0 of a later commit, and
the other 7 that it measures are the file's own. It carries no notice. Nor
do the 6 test sources, of 429, 426, 198, 314, 5, 20 lines: the measure finds
8, 7, 13, 4, 0, 2 of their lines in the SDK file nearest to each and 31, 33,
11, 11, 0, 1 elsewhere in the pinned commit, by lines such as an `#include`
or the first line of a `main`, and none of them has a base in the sample.
The source is listed in `scripts/application_files.txt`, which
`application_residue_test` holds to the manifest: the list had 73 files with
it, the 70 the plan measured, the two structural files and this one. With
every listed file measured at master `1f0578aa7` and at this unit's last
commit of sources, the rows of 71 of the 72 files both list are the same
text; the one that differs is `PipelineApp.cpp`'s.
`docs/gpu-backend-provenance.md` is the script's output at this tree: the
row of `PipelineApp.cpp` reads 10,953 lines where master's reads 10,986, no
share moves, and the new file makes no row, since it shares fewer than 40
runs with any file of the SDK.

**The header's target.** `TensorRtGpuIdentity.h` is in
`//src/libs/common:tensorrt_gpu_identity_headers`, which carries no kind,
and the NVIDIA-only library depends on it first and no longer lists the
header. Unit 9's four header targets are made otherwise: each of its
libraries keeps the header among its own, so that what compiles against the
library is compiled by the command it was. Here the header left the library,
and every compile action that took the library's directory for it takes the
target's at the same place: those are the command lines that differ in the
measure below. `PipelineApp.cpp` still reached the header through
`TensorRtModelCache.h`, and named `hm::inference::TensorRtGpuName` once,
where it handed model preparation its name provider: both were unit 16's,
and that unit took them out.
`tensorrt_gpu_identity_headers_test` includes the header with that target
alone and runs on both backends.

**Places the count did not have.**

- The strings `libnvds_infer.so` and `getInferLibVersion`, and the members
  `uuid`, `name` and `integrated` of CUDA's properties. They went with their
  blocks.
- The help texts of the two options, `Print DeepStreamSDK version` and
  `Print DeepStreamSDK and dependencies version`. Left. The option table is
  the application's, and its wording is a change of what NVIDIA's `--help`
  prints.
- `hm::inference::TensorRtGpuName` in `configureInstances`, with
  `TensorRtModelCache.h`. They were unit 16's, which took both out.

**Where the lines of the two files stand.** `PipelineApp.cpp` is 10,953
lines, 33 fewer than master's. A line that master `3ef00cd88` has at L
stands at:

| L | Stands at |
| --- | --- |
| 1 to 54 | L |
| 55 to 81 | L + 1 |
| 84 to 127 | L - 1 |
| 129 to 150 | L - 2 |
| 152 to 3292 | L - 3 |
| 3298 to 4198 | L - 7 |
| 4202 to 4205 | L - 9 |
| 4210 to 10925 | L - 12 |
| 10949 to 10949 | L - 33 |
| 10951 to 10954 | L - 33 |
| 10956 to 10986 | L - 33 |

`configurator.cpp` keeps its length, and its lines stand where they stood
but for five `#include` lines, 80 to 84, which stand at 81 to 85.

**The tests.** `backend_identity_test` is NVIDIA's side linked without the
application. It holds the two version texts, a device's name against the
identity library's for device 0 and for a device that does not exist, the
engine path's four cases, and the integrated answer: against CUDA's own, in
its own process and in a child of itself, and with CUDA told to use no
device, where the answer is false whatever the child's stack holds. It holds
the runtime's identity, which it asks in a child of itself: as the host is,
where the record's version is the number the runtime's library answers when
the test asks it, with CUDA told to use no device, with a library that lacks
the runtime's function, and with a file that is no library.
`backend_identity_launch_test` launches the built `hstream-cli` for
`--version`, `-v`, `--version-all` and the two together in both orders; for
the runtime's identity and an engine's path, as the host is and with CUDA
told to use no device, where each launch's session of the application's
diagnostics has to hold the status the launch ended with; for each of those
two with one argument more, which is the option table's to refuse; and for a
launch that configures as far as the device's memory: a device that does not
exist under the automatic and under a forced profile, and device 0.
`backend_identity_main_loop_test` is `createMainLoop` linked with a side of
the seam that the test defines, on pipelines with no element in them: a
pipeline is paused for the models exactly when the device is not integrated
and `HM_TEST_CONCURRENT_STITCHING_CALIBRATION` is not set, the device is
asked once for each pipeline, and built for aarch64 it is not asked and
every pipeline is paused. `backend_identity_device_test` is NVIDIA's side
linked with a CUDA and a loader of the test's: `cudaGetDevice`,
`cudaGetDeviceProperties`, `dladdr` and `dlclose` are the program's own
functions, and the last two hand each question on to the C library, but
where a case has `dladdr` answer by itself. It holds what
`DeviceIsIntegrated` asks and answers for an integrated device, a discrete
one, a thread without a device and a device whose properties cannot be read;
the name of the device that was asked for, and the refusal of one CUDA does
not have; and the runtime's record to the byte, with the line that names the
library's file, without that line where `dladdr` fails or names no file,
refused without device 0, and with the library closed once on each way out.
None starts the application's pipeline. The three that start CUDA give
themselves and what they start a home and a CUDA cache under the test's own
directory: under `strace`, the four name 0 paths under the account's home
with the intent to write, in 3,098 such calls. They ran on the RTX 4090's
host, on a host with an RTX 3060 Ti of 8 GiB, where the automatic profile is
the low one, and natively on the Jetson, whose device is integrated: there
`backend_identity_test` holds the function's other answer. No host without a
CUDA device builds NVIDIA's configuration, so the tests make that case
themselves, by telling CUDA to use no device, and the first two were also
run with CUDA told so for the tests themselves, which is how such a host
looks to them.

**Measure.** `9abdec612`, which was unit 11's head, against the code commit
`16fcd5eae`. Three hosts built: `ripper` (x86-64, an RTX 3060 Ti of 8 GiB:
the comparisons of outputs and objects, the command lines, the probes and
the timed launches), `monster` (x86-64, the RTX 4090: the suite, the
reference run, the sessions and the single edits, on its own build of the
same commits) and `stubby` (the Jetson, natively); `rocky` built for ROCm.
The comparisons of outputs and objects are of one clone and one output root
a host, built with no cache. What was launched or run as a test on `ripper`
and on the Jetson is a second build of the same commits there, with the
host's cache, as on `monster`. What shows that the application does the same
is the unoptimised comparison, the suite, the sessions, the probes and the
tests; what shows that it is as fast is the reference run and the start-up's
times.

- *Built.* `//...` and the six targets tagged `manual` that depend on a
  changed file, three that compile one and three that take the built
  `hstream-cli` as data, at the base from nothing with no cache and then at
  the head, in one clone and one output root, every output hashed. On x86-64
  8,948 of the base's 9,018 outputs are the same bytes at the head; natively
  on the Jetson 8,960 of 9,030; under ROCm 8,448 of 8,458. The 69 that
  differ on NVIDIA are the same files on both hosts: 14 objects of
  `configurator.cpp` and 4 of `PipelineApp.cpp`, in the 13 targets that
  compile them; 25 dependency files, 11 of which name the header under its
  new directory, while the 14 of `configurator.cpp` no longer name it; the
  application's test library, as 2 archives and 2 shared objects; 14
  programs, which are `hstream-cli`, `configurator_guard` and 12 tests; and
  8 lists of files of 4 tests that are given the pin's file group or the
  runtime's sources. No plugin and nothing of the desktop is among them. One
  of the six manual targets, `configurator_scoreboard_uri_test`, does not
  link at the base or at the head, for want of an NPP function, and its
  program is in neither set. Under ROCm the 10 are four stamps of the
  licence check and six lists of files, of the pin's file group and its
  three tests, because the group names the new source; no object, library or
  program differs there.
- *The compile command lines.* The command line of every compile action of
  those targets and of what they depend on is compared between base and
  head, 2,520 actions on x86-64. 2,330 are the same text. The other 190, in
  22 targets, differ in one thing: the build's directory for the identity
  header, `_virtual_includes/tensorrt_gpu_identity`, is
  `_virtual_includes/tensorrt_gpu_identity_headers`, and it stands at the
  place among the `-I` directories where the other stood. No directory both
  have changes its place. 16 actions are new: the new source in the three
  targets that compile the application's sources, each with the command line
  of `DeepStreamApplicationStartup.cpp` beside it, and the new tests'
  sources. Of the 190, 116 made an object in both builds: 18 of those
  differ, which are the objects above, and 98 are the same bytes. The other
  74 are compilations with `-fPIC` whose object nothing in either build
  asked for. The Jetson's 2,518 actions give the same account: 2,328 the
  same text, 190 with the one directory renamed at its place, 16 new. Under
  ROCm 2,110 of 2,110 are the same text and the 2 new ones are the portable
  test's.
- *By symbol.* The objects of `PipelineApp.cpp` and `configurator.cpp` at
  the base against those and `DeepStreamBackendIdentity.o` at the head, with
  every place the assembler left to the linker named by its relocation.
  Compiled without optimisation and with `__LINE__` fixed, 19,611 of the
  base's 19,615 functions have the same instructions at the head on x86-64.
  The 4 that differ are `createMainLoop`, `run`, `main` and
  `apply_gpu_memory_profile`, and the 5 new ones are the seam's. On the
  Jetson 19,612 of 19,615 are the same and 3 differ, the same without
  `createMainLoop`, which compiles neither the question nor the pause there.
  Optimised as the build optimises, with `__LINE__` fixed, 17 of 1,948
  functions differ on x86-64 and 12 of 1,636 on the Jetson. 6 of the symbols
  on x86-64 and 3 on the Jetson are the edited functions. The other 11 and 9
  are symbols of functions nobody edited, where GCC, compiling a file 33
  lines shorter, inlined a lock, took other registers or laid out a cold
  part otherwise. None of them runs for a frame or a buffer: by the
  relocations of the objects, what refers to them is
  `check_for_interrupt_static`, `perf_cb_static`,
  `event_thread_func_static`, `handle_runtime_command_line`,
  `initializeInstances`, `configureInstances`, `prepare_web_preview`,
  `createPipelines`, `recreate_pipeline_impl`, `seek_runtime_sources`,
  `run`, `build_progress_graph_snapshot`, `prepare_runtime_property`,
  `split_uri_list` and, for the random-number generator's function, the C++
  library's `uniform_int_distribution`, with which one temporary file's name
  is made. The first three are timers' callbacks; the others run where the
  instances are initialised and configured, where the pipelines are created,
  recreated or sought in, and for a runtime command. Those that run on a
  timer of the main loop are named with their sizes: on x86-64
  `check_for_interrupt` 1415 to 1422 bytes, `perf_cb` 4028 to 4023 bytes; on
  the Jetson `event_thread_func` 2932 to 2940 bytes. The others run at
  configuration, once for a preview sink, at a seek or a recreation of the
  graph, or for a runtime command of the desktop. Where a function that
  differs is a header's, the linker keeps one object's copy of it, and which
  one was asked of the linked programs: of the 3 such functions on x86-64
  the program holds `PipelineApp.o`'s copy at base and head, compiled
  otherwise at the head (3 of 3); of the 4 on the Jetson that is so for 3,
  and for the other, `mark_defined`, the program holds a copy that is the
  same at base and head and is not `PipelineApp.o`'s at the head: that
  difference is not in the Jetson's program, which makes 11 of the 12 there.
  In that line-fixed variant `hstream-cli`'s code is 416 bytes smaller on
  x86-64, of 8,048,482, and 504 bytes larger on the Jetson, of 6,613,380. By
  symbol of the linked program: on x86-64 the seam's 5 functions are 1,071
  bytes, `main` with its cold part is 613 smaller, and 20 names differ in
  size in all, by 1,130 bytes up and 1,568 down; on the Jetson the 4 of the
  seam's that are linked are 1,020 bytes and `main` is 480 smaller, of 14
  names, 1,072 up and 664 down, with 96 of alignment between functions. So
  the Jetson's program is larger because `main`, which is compiled as code
  that runs once, gave up fewer bytes there than the block needs as a
  function of its own; none of what grew runs for a frame. As shipped, with
  its line numbers, the x86-64 program's code is 8,048,098 bytes at the code
  commit, in a file of 27,520,752, and the Jetson's 6,613,884 in a file of
  18,895,168.
- *Tests.* The CUDA suite on the RTX 4090's host: 437 tests at the base, 440
  at the head. By test id, the 3 that only the head has are the new ones,
  which pass; 436 have the status they had; and 1 has another:
  `process_diagnostics_test` passed in the base's run and failed in the
  head's. It and `scoreboard_selector_test`, which failed in both runs, are
  the same program bytes at base and head. Run five times by themselves,
  `process_diagnostics_test` failed 1 time of 5 at the base and passed five
  times of five at the head, and `scoreboard_selector_test` passed five
  times of five at both. `hstream_ui_test`, which holds the desktop's
  launch, passes at both. The new tests, the identity library's own and the
  pin's pass on the RTX 3060 Ti's host and on the Jetson too.
  `pipeline_stitching_calibration_lifecycle_test`, the manual test that
  launches the application through calibration and the pause for the models,
  passed in 140 s at the base and passed in 152 s at the head on the
  RTX 4090. Under ROCm 375 pass and 65 are skipped at the head and none fails;
  unit 11's head had 374 and 63, and the ids differ in the three new tests,
  of which the portable one passes and the two of NVIDIA's are skipped. The
  target kinds hold in both configurations.
- *The reference run*, RTX 4090, three runs a side back to back. Standard
  profile: 77.268 fps at the base and 77.350 at the head, within the budget,
  with 7,216 MiB of device memory above what the device held before the run
  at both. Low profile: the three runs a side have a noise of 16.19% at the
  base, and the device held another process's memory before some of them, so
  base and head were launched in turn, 5 rounds: 68.530 fps and 68.786 fps
  at the median, and the head less the base +0.16% by round at the median.
  In 4 of those ten runs the device's peak stood more than 512 MiB above the
  lowest peak of the ten, which is how the script marks a run that another
  process's memory came into; nothing else names such a process. In the 2
  rounds without such a run the head less the base is +0.16%, +0.28%; the
  device held 136 to 142 MiB before each of those four runs, where it holds
  15 when idle. Every run delivers 3,597 pairs.
- *Start-up.* The device's memory is asked once, where the configurator
  completes the configuration, and whether it is integrated once for each
  pipeline that is created, before the first frame; `main` and `run` ask in
  launches that answer and end. Nothing of the seam runs after that. With
  base and head launched in turn on the RTX 4090, from two trees that hold
  the same, 7 rounds, medians at the base and at the head: `bounded-run`
  1344 ms and 1304 ms in `stitching`, the stage in which the memory is
  asked, 1628 ms and 1627 ms in `video`, in which the pipeline is created,
  and 4994 ms and 4827 ms from the start of the process to the first batch;
  `low-memory` 1324 ms and 1275 ms, 1565 ms and 1515 ms, and 4981 ms and
  4725 ms. By round the head is the longer in 4 of the 7 of `bounded-run`
  and in 1 of `low-memory`. Without a pipeline, on the RTX 3060 Ti's host,
  150 rounds in turn of the launches whose code moved, from two scratch
  trees that are equal but for the program, by round the head less the base:
  `--tensorrt-runtime-info` +0.55 ms with a standard error of 0.84,
  `--resolve-engine-path` -0.18 ms and 0.56, `--version` -0.51 ms and 1.44,
  `--version-all` -0.45 ms and 1.37. Launched from each build's own tree
  there, the head's were 1.3 to 3.1 ms longer: the start-up stages what its
  tree holds, and of the shared-library tree the head's tree held 259
  entries and the base's 17, where on the RTX 4090's host the two hold 402
  and 402.
- *Sessions*, with the session comparison of
  https://github.com/cjolivier01/HockeyMONStream/pull/722 at its commit
  `0717213b7`, which was in review. On the RTX 4090, ten recordings a side
  of `backend`, `bounded-run`, `low-memory`, `runtime-info`, `version`: the
  base's 50 are equal, and base and head together 100 of 100 are equal, with
  0 set aside. `archive`, `clean`, `keys`, of which the first and the last
  print an engine's path, were recorded ten times at the head and compared
  with the ten that unit 11 recorded of its head, which is this base's
  program by its SHA-256: 60 of 60 equal, 0 set aside. On the Jetson, three
  a side of `low-memory`, `runtime-info`, `version`: 18 of 18 equal. What
  the tool reads as any value or takes out was read in the raw output and is
  the same at base and head: the memory profile's line with the device and
  its memory (`GPU memory profile: low (GPU 0, 24082 MiB)` on the RTX 4090,
  `GPU memory profile: low (GPU 0, 62817 MiB)` on the Jetson), the directory
  and the name of each engine, the runtime's version with the device's name,
  300 pairs and pictures in every bounded run and 180 in every low-memory
  one. The whole output of every recording was compared too: the 4 lines
  that only one side prints on the RTX 4090, and the 3 on the Jetson, are
  progress lines that differ in their bar or their speed's second decimal.
  Over `archive`, `clean` and `keys` there are 2: a progress line, and in
  two of the head's ten recordings of `keys` the pipeline graph's answer
  with the two cameras' decoders numbered the other way round, in the order
  two threads made them, which master's program does too: 20 of 297
  recordings of it on that host have it.
- *What no session does.* 47 launches of the built application a side, each
  with an environment made from nothing and no pipeline: the forms of
  `--version` and `--version-all` that the option table takes, those of
  `--tensorrt-runtime-info` and `--resolve-engine-path`, and each of the
  four with CUDA told to use no device, a device that does not exist, device
  0, and a word. Standard output, standard error, the status and the names
  of what each launch left are the same at base and head once numbers are
  replaced: 0 of 235 files differ on the RTX 4090's host, 0 of 235 on the
  RTX 3060 Ti's and 0 of 235 on the Jetson. 12 launches a side that
  configure as far as the device's memory, on the RTX 3060 Ti's host, where
  the automatic profile is the low one: 0 of 60 files differ, both print
  `GPU memory profile: low (GPU 0, 7861 MiB)`, and the head's launch test
  passes against the base's program. One number is not the same and the
  replacement hides it: 19 statements of `PipelineApp.cpp` print the line
  they stand on, as `** ERROR: <run:4021>:` does for a command line the
  option table refuses, and each stands lower at the head, 7 by 3, 2 by 7,
  10 by 12 lines, so that message reads `<run:4014>`. 13 launches a side
  that open a game on the RTX 4090, with the profile automatic, forced and
  misspelled, a device that does not exist named by `--gpu-id` and by its
  key, and CUDA told to use no device or one that does not exist: the
  statuses are the same at base and head in each, and so are the lines, with
  what differs from run to run replaced, in 12 of them; in the other, one
  line of the base's that two threads printed into each other counts as two.
  That is the code commit: the initialiser of the review's first round
  changes what the one that creates its pipeline with no device prints, as
  said above and measured below. A launch with an empty TensorRT cache
  builds the engine
  `hm_hockey_roles_original_refs2x_yolov8_m_1984_736_iter412500-094091b5e6568e39_NVIDIA_GeForce_RTX_4090.onnx_b2_gpu0_fp32.engine`
  in the directory
  `094091b5e6568e39-93ca4bea13c41bf7-NVIDIA_GeForce_RTX_4090` at base and
  head.
- *Single edits*, at the code commit `16fcd5eae` on the RTX 4090's host: a
  list written by hand before the first ran, which the sweep below replaces.
  26 edits. 24 fail a test of the repository: 16 of NVIDIA's side fail
  `backend_identity_test`, and 8 of the two shared files fail
  `backend_identity_launch_test`. 1 does not build, the header's target
  without the library its header includes. 1 is reached by no test of the
  ordinary suite, `createMainLoop` taking the device's answer the other way
  round: on the RTX 4090 the session `bounded-run`, recorded twice with the
  edited application, differs from the head's 10 in both, the records of the
  pause's end coming earlier, and the manual lifecycle test passes with the
  edit.
- *After the first merge.* Unit 11's head moved to `e993b64b9` while this
  was measured: 30 files, which are 14 of a skill under `skills/`, 7
  documents, 5 under `scripts/` with the pin's tools, and unit 11's three
  test sources with the build file. No source of the application changed
  with it. The branch took it by a merge with one conflict, in the build
  file, where both units add test targets at one place. The new base and the
  merge were then built in the output roots of the comparisons, on top of
  the measured head's state. On x86-64 9,047 of the measured head's 9,052
  outputs are the same bytes at the merge; the 5 that differ are unit 11's
  rewritten test and two lists of files of a script's test, and the same 5
  differ between the measured base and the new one. Between the new base and
  the merge 70 outputs differ: the 69 that differed as measured, each with
  the bytes it had at the measured base and at the measured head, and the
  program of unit 11's new `application_limit_length_test`, which links the
  application's test library. Under ROCm 8,464 of 8,467 are the same bytes
  at the merge and this unit's 10 are the measured ones. On the Jetson
  nothing had to be built again: the merge changes no input of a compile or
  link action of the application. The compile command lines of the new base
  and the merge differ as the measured ones do, in 192 lines on x86-64 with
  the two of unit 11's new test that take the header's directory. One test
  of master's failed at the merge, `application_residue_test`, which holds
  the list of the files measured together to the manifest: the new source
  has a `rebuilt` line and was not listed. With its line in the list the
  tests pass: on x86-64 this unit's tests, unit 11's three and the scripts'
  tests, 52 in all: 51 pass and 1 is skipped, which is AMD's
  (`deepstream_mux_copies_test`); under ROCm the whole test set, 442 tests:
  375 pass, 67 are skipped and none fails. The suite, the reference run, the
  sessions and the single edits were not run again, since the application
  they ran is the same bytes. Two jobs that were queued for more were taken
  out of their queues before either got its lock, and nothing of them ran:
  the merge's snapshot and command lines on the Jetson, and a second
  reference run of the low profile, three a side.

**After the review's first round.** The review found branches that no test
of the repository held, two tests that wrote into the caller's home, the
read of the unwritten value above, and sentences of this section that were
wrong. The code commit of the round is `b1c6cac40`, on the branch as it
stood, before the two merges that follow. It changes one statement of the
application, the initialiser above; the header's comment; the two tests, and
adds the third. A fourth came after the merges, for what the sweep left.

- *What the round changes in the build*, in the output roots of the
  comparisons, the measured head's state against `b1c6cac40`. On x86-64
  9,053 of 9,068 outputs are the same bytes and 15 differ: the object of
  `DeepStreamBackendIdentity.cpp` in the 5 places that compile it, the 2
  objects of the two tests with one dependency file, the test library's 4
  files, and 3 programs, `backend_identity_launch_test`,
  `backend_identity_test`, `hstream-cli`; 6 more are the new test's. The 4
  objects of `PipelineApp.cpp`, which includes the header whose comment
  changed, are the same bytes (4 of 4). In the changed object 4 of 5
  functions have the same instructions; `DeviceIsIntegrated` is 120 bytes
  where it was 103, by the 4 instructions that set the properties to zero.
  The program's code is 8,048,114 bytes, +16, in a file of the same
  27,520,752. The command lines of the 2,538 compile actions both commits
  have are the same text, and 2 are the new test's. On the Jetson, natively,
  `DeviceIsIntegrated` is 132 bytes where it was 116 in its object, and
  `hstream-cli` is the same bytes as at the measured head: the function is
  not linked there. Under ROCm 8,467 of 8,467 outputs are the same bytes.
- *Without a CUDA device.* `CUDA_VISIBLE_DEVICES=` and
  `--stitching-calibration-only`, 3 launches a side in turn on the RTX 4090,
  each on a private game made new for it: status 13 and 13. With what
  differs from run to run replaced, 5 lines of the base's 82 are not the
  head's and 3 of the head's 80 are not the base's, the same ones in every
  round: the base prints two timing records of the start-up's later stages,
  `can't set pipeline to playing state` twice, once as its status, and that
  a display-only pipeline posted no end of stream; the head prints `Failed
  to set pipeline to PAUSED` twice, once as its status, and that the
  pipeline could not resume to finalise the end of stream. What each launch
  leaves has the same 36 names. One more launch a side with GStreamer's log
  of state changes: the first state asked of the pipeline is `PLAYING` at
  the base and `PAUSED` at the head. The measured head, which still read the
  unwritten value, printed the base's lines; what both read there is what
  stood in that memory, which is why the answer is false now and stays
  false.
- *Tests at that commit.* This unit's four on the RTX 4090's host, 10 times
  each; with unit 11's and the scripts', 52 of 53 on the RTX 3060 Ti's host,
  where the one skipped is AMD's; natively on the Jetson 8 of 8, 3 times
  each. The CUDA suite by test id against the measured head's: 443 tests
  where there were 440, the 3 more being `application_launch_test`,
  `application_limit_length_test`, `backend_identity_main_loop_test`, which
  pass; 437 have the status they had and 3 have another:
  `dsfieldmask_load_existing_mask_test` passed in the first run and failed
  in the second; `process_diagnostics_test` failed in the first run and
  passed in the second; `scoreboard_selector_test` failed in the first run
  and passed in the second. `dsfieldmask_load_existing_mask_test` compiles
  no file of this unit: run by itself 10 times at the measured base,
  `9abdec612`, and 10 at the merged head, it passes every time at both; in
  the suite it stopped at `Transaction recovery root changed while
  synchronizing its protocol marker`, which is of its own three writers.
  Under ROCm 375 pass, 68 are skipped and none fails. The target kinds hold
  in both configurations.

**After the second merge of unit 11's head and the merge of master.** Unit
11's head moved again, to `8c8d15ddc`: 31 files, of which 3 are in
`src/apps/hstream-cli`, two of its tests and the build file, 18 are the
desktop's, which master `f2235f946` brought with 9 documents and the web
contract's script; no source of the application is among them (0 of the
files measured together). Master moved to `de8b5d316` after that: 31 files
more, the browser preview's reset at a seek, the Jetson's converter for
8-bit archives, the experiments' recordings and the desktop. Of the files
measured together it changes 1, `deepstream_sink_bin.cpp`, and it adds 17
lines to `configurator.cpp`, in `configure_archive_codecs`, which only a
Jetson build compiles. Both were merged without a conflict, as `4aa3b0c6d`
and `402b31072`. The token comparison of this unit, made again from unit
11's head with master to the merged head, gives the pieces and the places it
gave before, and `PipelineApp.cpp`'s lines stand where the table above has
them. The base for what follows is unit 11's head with master and without
this unit, `4e4f9ef74`, a commit kept beside the branch and not pushed.
Against it the merged head changes 70 of 9,046 outputs on x86-64 and adds
41; natively on the Jetson 70 of 9,058 and 41; under ROCm 10 of 8,459 and 9.
By path those are the outputs that differed as measured with the round, 69
on x86-64 and 69 on the Jetson, and one more on each, the program of unit
11's `application_limit_length_test`, which links the application's test
library. Where master did not reach what an output is made of, its bytes are
the measured ones: on x86-64 51 of the 69 have at the head the bytes of the
round's commit and 51 at the base those of the measured base, every object
among them; the other 18 are 4 library files, 2 lists of files and 12
programs, which hold objects of other sources that master changed; on the
Jetson 35 of the 69 at the head and 35 at the base, the other 34 being the
objects of `configurator.cpp`, which master changes for the Jetson, and what
holds them. In the Jetson's object of `configurator.cpp`, as shipped, 942 of
943 functions have the same instructions with this unit and without, and the
one that differs is `apply_gpu_memory_profile`, which the unit edits. The
command lines of the compile actions both have differ as they did, by the
one directory at its place: 192 of 2,526 on x86-64, 192 of 2,524 on the
Jetson, and under ROCm 2,110 of 2,110 are the same text. Under ROCm the
head's first snapshot had 11 that differed, one program besides the ten
measured, `frame_meta_test`, of a library this unit does not reach; it is
the same program, its code and data the same bytes, with 6 more names in its
table of exported symbols, type information and a tag of the C++ library's
`shared_ptr`, and the tables that index them and the build's id with it:
2,410 of 29,008 bytes. The head's first snapshot was started from a shell
whose `LD_LIBRARY_PATH` names a second ROCm's library directory. `.bazelrc`
hands actions the shell's `LD_LIBRARY_PATH`, the linker searches it for what
a linked shared library needs, and with that directory on it the linker
reads a library of the second ROCm which refers to those names, so the
program exports its copies. Linked by hand in that root from the same
inputs, the program has the earlier bytes with the variable unset and the
later bytes with it as that shell has it. The first build from that shell
ran 3,319 actions again, the ones that take the shell's environment, and
every other output came out the same bytes. So the new base and the merged
head were built once more in that root without the variable, as the measure
was made. Every output of the new base has the bytes of its first snapshot,
that program among them (8,459 of 8,459), and against it the head changes 10
and adds 9: 4 stamps of the licence check and 6 lists of files, the ten that
differed as measured, and no object, library or program. Tests at the merged
head: this unit's 4 on the RTX 4090's host, 10 times each; with unit 11's
and the scripts', 52 of 53 on the RTX 3060 Ti's host, the one skipped being
AMD's; natively on the Jetson 8 of 8, 3 times each. The CUDA suite by test
id against the round's commit: 445 tests where there were 443, the 2 more
being master's `archive_converter_compute_test` and
`web_preview_target_reset_test`, which pass; 440 have the status they had
and 3 have another: `workflow_controller_test` passed in the first run and
failed in the second; `dsfieldmask_load_existing_mask_test` failed in the
first run and passed in the second; `scoreboard_selector_test` passed in the
first run and failed in the second. `workflow_controller_test` and
`scoreboard_selector_test` compile no file of this unit: run by themselves
10 times each at the measured base, `9abdec612`, and 10 at the merged head,
they pass every time at both; in the suite the first stopped in
`test_cancel_waits_for_orphaned_adoption_and_retains_committed_result` and
the second at its selector's `POST`. `scoreboard_selector_test` had failed
in the measured head's suite run as well and passed in the round's. The
provenance report (`scripts/sdk_provenance_report.py`) at the new base and
at the merged head is the committed document of each, byte for byte: the
merges change no row of it.

**One more test.** `backend_identity_device_test` came after the merges,
`7754f5967`, for what the sweep below left. It compiles NVIDIA's side into a
program that defines CUDA's two questions about a device, `dladdr` and
`dlclose` itself, so that what the side makes of their answers is held on a
host of any kind: the device asked about and each answer of
`DeviceIsIntegrated`, false where a question fails; the record to the byte,
with the line that names the library's file and without it; the runtime's
library closed once on each way out. The commit also makes
`backend_identity_test` read standard error as one whole line. It changes no
source of the application. Against the merged head, on x86-64 9,084 of 9,086
outputs are the same bytes, the 2 that differ are `backend_identity_test`'s
and the 8 new ones the new test's; natively on the Jetson 9,096 of 9,098, 2
and 8; under ROCm, which leaves the test out, all 8,468 are the same bytes
at `36224b3b2`, the documents' commit after it, built as the merged head
was, without `LD_LIBRARY_PATH`. The kept objects of this unit's sources and
`hstream-cli` are the merged head's bytes on both. The command lines of the
compile actions both commits have are the same text (2,544 on x86-64, 2,542
on the Jetson, 2,112 under ROCm), and 4 are the new test's. Tests at that
commit: this unit's 5 on the RTX 4090's host, 10 times each; with unit 11's
and the scripts', 53 of 54 on the RTX 3060 Ti's host, the one skipped being
AMD's; natively on the Jetson 9 of 9, 3 times each; under ROCm 374 pass, 71
are skipped and one fails, `workflow_controller_test`, in
`test_cancel_uncommitted_adoption_intent_without_output_artifacts`. It is a
test of the workflow's scripts, of which this unit changes none, and its
program and its list of files are the same bytes with this unit and without,
on x86-64 and under ROCm. It fails now and then as master has it: in another
of its cases it failed in the CUDA suite at the merged head, where it then
passed ten times by itself, and under ROCm it passed in the test set at the
round's commit and passes 10 times by itself, one at a time, at `36224b3b2`,
the documents' commit after this one, where the ROCm test set has 375
passing, 71 skipped and none failing. The CUDA suite by test id against the
merged head's: 446 tests where there were 445, the 1 more being
`backend_identity_device_test`, which passes; 443 have the status they had
and 2 have another: `workflow_controller_test` failed in the first run and
passed in the second; `scoreboard_selector_test` failed in the first run and
passed in the second. The target kinds hold: cuda 1,352 rules, 1,194 built,
157 amd-only, 1 by its own constraint; rocm 1,039 built, 313 nvidia-only.
One comment line of the new test was corrected after these runs,
`e57bfbfdc`: it said that nothing in the test starts CUDA, and the refusal
of a device's name asks CUDA for the error's text.

**The sweep.** The list was made by the shared tool at the merged head,
`402b31072`, before anything ran: 97 single edits, which are every place of
`DeepStreamBackendIdentity.cpp` under the tool's operators and its two for
literals (46), and the tool's operators on the lines of `PipelineApp.cpp`
(37) and of `configurator.cpp` (14) that this unit's change touches, a
condition that reaches one of them taken whole. Every one builds. Against
the three tests at that commit, on the RTX 3060 Ti's host, 87 fail a test
and 10 pass every one, each with other bytes in the program than the
unedited build's: 9 of NVIDIA's side and 1 of `configurator.cpp`. One of
those that fail does so by that host's device: the table of hexadecimal
digits with its first digit changed (`DeepStreamBackendIdentity.cpp:74`),
which the three tests meet only in the device's unique id, and that host's
holds the digit. The 9 are of the two questions to CUDA in
`DeviceIsIntegrated` and the device asked about where the thread has none,
of the line that names the library's file with its condition and its line
end, and of the three places that close the library: a host's own CUDA and
loader answer the tests the same way with each edit.
`backend_identity_device_test` was written for them. The 10 were run again
at its commit, `7754f5967`, on the RTX 4090's host, each test inside the
tool's container and the unedited control inside it first: the 9 of NVIDIA's
side fail the new test, and so does the edit of the digits' table there, by
the id of the test's own device, which holds every digit. The one of
`configurator.cpp` is line 4833, the base's condition around the call this
unit renames, made true. This unit's tests give `apply_gpu_memory_profile`
no memory, as the application's one call gives none, so the condition is
true in each; `configurator_persistence_test`, which gives one, is the test
it was run against, and it fails with the edit there, where the device's
memory is not the one the test's cases give. So 97 of the 97 fail a test of
the repository and none is left.

**The merge of master with unit 11 in it.** Unit 11 is on master,
`1f0578aa7`, and the branch took that master in one merge, `dd4d34ff1`, with
no conflict: git merged the three files that both sides change, `AGENTS.md`,
this document and `src/apps/hstream-cli/BUILD.bazel`. Against what the
branch held, unit 11's `8c8d15ddc` with master `de8b5d316`, that master
differs in 67 files: 5 in `src/apps/hstream-cli`, which are unit 11's last
cases, in `ApplicationStartupTest.cpp` and `PipelineSeekAdmissionTest.cpp`,
unit 9's `ApplicationHeaderTest.cpp` with its target in the build file, and
one statement of `AmdPipelineApp.cpp`; 4 of unit 9's split of
`deepstream_apps_common`, which are that library's build file, its new test,
`bazel/source_partition.bzl` and the build file of the INT8 builder; 30 of
the desktop; 19 of the scoreboard and stitching libraries, the cropper and
two libraries beside them; the web contract's script; and 8 documents. None
is a file measured together and none is a source of this unit. From here the
base is master, `1f0578aa7`. The token comparison of this unit, made again
from master to the merge, prints what it printed from the earlier base to
the earlier merged head, line for line: the pieces, the places, and where
`PipelineApp.cpp`'s lines stand. Against master the merge changes 70 of
9,099 outputs on x86-64 and adds 49; natively on the Jetson 70 of 9,111 and
49; under ROCm, in one root and without `LD_LIBRARY_PATH`, 10 of 8,673
and 9. One output only master has, on x86-64 and on the Jetson: the header's
copy under the library's old target. The unit before the merge, `7754f5967`
against `4e4f9ef74`, stands in the same output roots (under ROCm what stands
there is `36224b3b2`, the documents' commit after it), and by path the
outputs are the ones that differed and were new there: on x86-64 and on the
Jetson all 70 and all 49; under ROCm all 10 and all 9, which are 4 stamps of
the licence check and 6 lists of files among the ten, and no object, library
or program. By bytes, on x86-64 and on the Jetson alike: 35 of the 70 have
at the merge the bytes they had there and 35 at master, and 46 of the 49 new
ones, every object of `DeepStreamBackendIdentity.cpp` among them. Master
changes three headers of the scoreboard and stitching libraries that
`configurator.cpp` reads, and one of them, `ConfigureStitchingCore.h`,
`PipelineApp.cpp` reads too, through `stitching/ConfigureStitching.h`: the
four objects of `PipelineApp.cpp` are the same bytes all the same, and the
other 35 are the 14 objects of `configurator.cpp` and what holds them, 4
library files, 15 programs and 2 lists of files; the 3 new ones with other
bytes are the program of `backend_identity_main_loop_test`, which links the
application's test library, and its two lists of files; under ROCm every
one, at both sides. On x86-64 the five commits were also built in a second
root, made new on the RTX 4090's host with the unit before the merge first:
every count above is the same there. In the object of `configurator.cpp` in
`hstream-cli`, as shipped, 1,135 of 1,136 functions on x86-64 and 942 of 943
on the Jetson have the same instructions with this unit and without, and the
one that differs is `apply_gpu_memory_profile`, which the unit edits. The
command lines of the compile actions both have, against a base that holds
unit 9's split: 192 of 2,530 differ on x86-64 and 192 of 2,528 on the
Jetson, each by the one directory at its place, as measured; under ROCm
2,186 of 2,186 are the same text and the 2 new ones are the portable test's.

**A limit on the tests' waits.** `backend_identity_launch_test` waited for
each launch of the application, and `backend_identity_test` for each child
it asks one question, with no limit, so one that hung ended the test at
Bazel's timeout with nothing of what it had printed. `5c94502c3` gives each
wait a limit, 60 s for a launch and 30 s for a child, well under the tests'
own timeouts of 300 s and 60 s: one that has not ended by then is killed,
and the test ends there with a failed expectation that shows what was asked
and the standard output and standard error so far. It changes the two tests
and no source of the application. Against the merge, on x86-64 9,141 of
9,147 outputs are the same bytes and the 6 that differ are the two tests'
objects, dependency files and programs; natively on the Jetson 9,153 of
9,159 and the same 6; under ROCm, which leaves both tests out, all 8,682.
The kept objects of this unit's sources and `hstream-cli` are the merge's
bytes on both, and the command lines of the compile actions are the same
text (2,552 on x86-64, 2,550 on the Jetson, 2,188 under ROCm). Three edits
by hand that make a function of NVIDIA's side never return were run against
the two tests at that commit, on the RTX 4090's host, inside the sweep
tool's container, the unedited control first, each test under its own
timeout. With `PrintVersion` not returning after its first line
(`DeepStreamBackendIdentity.cpp:53`), `backend_identity_launch_test` fails
after 60 s with `FAILED: a launch ends within 60 s`, the launch's arguments,
`--version`, its one line of standard output and its standard error. With
`PrintInferenceRuntime` not returning after its record (`:78`),
`backend_identity_test` fails after 31 s with `FAILED: the child asked
--inference-runtime ends within 30 s` and the child's one line on standard
error; the record, which was still in the child's buffer, is not shown. With
`DeviceIsIntegrated` not returning (`:97`), it fails after 30 s with the
same expectation for `--device-integrated`, the child the test asks before
it calls the function itself. None of the three ends at Bazel's timeout. The
first edit was also run against `backend_identity_test`, which calls
`PrintVersion` in its own process: there the test ends at Bazel's timeout,
after 60 s. The limits are on a launch and on a child, and a call in the
test's own process has none (below). Tests at `5c94502c3`: this unit's 5 on
the RTX 4090's host, 10 times each; with unit 11's, unit 9's header test and
the scripts', 54 of 55 on the RTX 3060 Ti's host, the one skipped being
AMD's; natively on the Jetson, with the identity library's test, unit 11's
three and unit 9's header test, 10 of 10, 3 times each; under ROCm 378 pass,
70 are skipped and none fails. The CUDA suite by test id, master against the
head: 448 tests where master has 443, the 5 more being this unit's
(`backend_identity_device_test`, `backend_identity_launch_test`,
`backend_identity_main_loop_test`, `backend_identity_test`,
`tensorrt_gpu_identity_headers_test`), which pass; 441 have the status they
had and 2 have another. `web_preview_signaling_test` failed in master's run,
where the port it listens on was in use (`Address already in use`), and
passed in the head's; `scoreboard_selector_test` passed in master's run and
failed in the head's at its selector's `POST`, as in three earlier suite
runs. The program of each is the same bytes in the two builds. Run by
themselves, one at a time, ten times each at master and ten at the head, the
first passes every time at both; the second fails once at master, at the
same `POST`, and passes every time at the head: a test of master's that
fails now and then. The four tests that start processes, ask CUDA or define
its questions, run once more under `strace` on the RTX 4090's host, make
3,098 calls that name a file to write, and no name is under the account's
home. The target kinds hold: cuda 1,359 rules, 1,201 built, 157 amd-only, 1
by its own constraint; rocm 1,050 built, 309 nvidia-only. The provenance
report at master and at the head is the committed document of each, byte for
byte. The residue script's rows of every listed file are the text they were
before the merge, at master and at the head; of this unit's own files the
two tests' rows alone moved, by the lines of the limit.

**The merge of master `5329c3495`.** Master moved again before the pull
request could be merged, to `5329c3495`: the scoreboard's timeline and a
change of the desktop's, 62 files against the master the branch held, 11 of
them in `src/apps/hstream-cli`. It changes three sources of this unit,
`PipelineApp.cpp`, `PipelineApp.h` and `configurator.cpp`, and the build
file, and of the files measured together `PipelineApp.cpp`,
`deepstream_app.cpp` and `deepstream_app.h`; no line of it is one this unit
took out or put in. The branch took it in one merge, `38e0bd2d9`. One file
conflicted, `docs/gpu-backend-provenance.md`, in the row of
`PipelineApp.cpp`: the document is the script's output and was made again by
the script at the merged tree, where it is master's document with that row
at 10,919 lines for master's 10,952. Git merged the seven other files both
sides change. The token comparison from that master to the merge gives the
pieces and the places it gave, at the lines master moved them to, and the 19
statements that print their line stood lower than master's as they did, so
`<run:4030>` read `<run:4023>` there. It was measured as a later merge is,
on x86-64 and under ROCm. Against master the merge changes 71 of 9,150
outputs on x86-64 and adds 49, and one only master has, the header's copy
under the library's old target; under ROCm, in one root and without
`LD_LIBRARY_PATH`, 10 of 8,724 and 9. By path they are the outputs that
differed and were new before this merge, `5c94502c3` against `1f0578aa7` in
the same roots, and one more on x86-64, the program of master's new
`pipeline_scoreboard_timeline_test`, which links the application's test
library. Under ROCm each of the 10 and of the 9 has the bytes it had. On
x86-64 27 of the 70 have the bytes they had, at the merge and at master, and
44 of the 49 new ones, every object of `DeepStreamBackendIdentity.cpp` among
them. Master reaches the other 43: the 14 objects of `configurator.cpp` and
the 4 of `PipelineApp.cpp`, both of which it edits, with the 4 dependency
files of the second, and what holds them, 4 library files, 15 programs and 2
lists of files; and of the new ones the object, the dependency file, the
program and the two lists of `backend_identity_main_loop_test`, which reads
`PipelineApp.h`. By symbol, as shipped, 1,135 of 1,136 functions of
`configurator.o` have the same instructions with this unit and without, and
the one that differs is `apply_gpu_memory_profile`, as before.
`PipelineApp.o` as shipped is optimised code that prints its lines: 1,052 of
1,071 functions are the same and 19 differ, 12 of them the ones that
differed before this merge; the rest are the optimiser's, and move with
master's edit of the file. So `PipelineApp.cpp` and `configurator.cpp` were
compiled once more without optimisation and with `__LINE__` fixed, as in the
measure, at master and at the merge, the new source with them there: 19,682
of 19,686 functions have the same instructions, the 4 that differ are the
measure's four, `createMainLoop`, `run`, `main` and
`apply_gpu_memory_profile`, and the 5 new ones are the seam's. The command
lines of the compile actions both have: 194 of 2,542 differ on x86-64, each
by the one directory at its place; under ROCm all 2,196 are the same text.
Tests at the merge: this unit's 5 on the RTX 4090's host, 10 times each;
under ROCm 381 pass, 71 are skipped and none fails. The CUDA suite by test
id against that master's: 452 tests where master has 447, this unit's 5 more
passing, 446 with the status they had and 1 with another:
`runtime_worker_test` failed in master's run, in
`test_batch_cancel_is_bound_to_current_epoch_and_retires_detached_child`,
and passed in the merge's. It is a test of the runtime worker, of which this
unit touches nothing: every output whose path names it is the same bytes in
the two builds, and run by itself ten times at each it passes every time.
The target kinds hold: cuda 1,366 rules, 1,208 built, 157 amd-only, 1 by its
own constraint; rocm 1,056 built, 310 nvidia-only. The Jetson's gate is of
the earlier merged head, `5c94502c3`: master's change touches none of this
unit's new files.

**The merge of master `3ef00cd88`.** Master moved once more while that merge
was measured, to `3ef00cd88`: the look-ahead camera, 47 files, 2 of them in
`src/apps/hstream-cli`. Of this unit's sources, and of the files measured
together, it changes `PipelineApp.cpp`, with the build files of
`src/apps/hstream-cli` and `src/libs/common`; no line of it is one this unit
took out or put in. The branch took it in one merge, `b3b2c35ac`, with the
same one conflict, resolved the same way: the provenance document, made
again by its script at the merged tree, is master's with the row of
`PipelineApp.cpp` at 10,953 lines for master's 10,986. Git merged the six
other files both sides change. The token comparison gives the pieces and the
places it gave; the table of lines above is of this tree, and `<run:4064>`
reads `<run:4057>`. Against master the merge changes 71 of 9,192 outputs on
x86-64 and adds 49, with the one only master has; under ROCm, in one root
and without `LD_LIBRARY_PATH`, 10 of 8,772 and 9, each with the bytes it
had. By path they are the outputs of the merge before, `38e0bd2d9` against
`5329c3495` in the same roots, every one. On x86-64 29 of the 71 have the
bytes they had, at the merge and at master, and 45 of the 49 new ones, every
object of `configurator.cpp` and of `DeepStreamBackendIdentity.cpp` among
them. Master reaches the other 42: the 4 objects of `PipelineApp.cpp`, which
it edits, the 18 dependency files of `PipelineApp.cpp` and
`configurator.cpp`, and what holds the four, 4 library files and 16
programs; and of the new ones the dependency file, the program and the two
lists of `backend_identity_main_loop_test`. By symbol, as shipped, 1,135 of
1,136 functions of `configurator.o` are the same with this unit and without,
the one being `apply_gpu_memory_profile`, and 1,051 of 1,072 of
`PipelineApp.o`, where 13 of the 21 that differ are the ones before this
merge and the rest the optimiser's. Without optimisation and with `__LINE__`
fixed, 19,691 of 19,695 functions have the same instructions, the 4 that
differ are the measure's four and the 5 new ones the seam's. The command
lines of the compile actions both have: 194 of 2,554 differ on x86-64, each
by the one directory at its place; under ROCm all 2,208 are the same text.
Tests at the merge: this unit's 5 on the RTX 4090's host, 10 times each;
under ROCm 383 pass, 71 are skipped and 1 fails, `hstream_ui_test`, in
`test_pipeline_buttons`, at a double-click that has to focus a preview. It
is the desktop's test, of which this unit touches nothing: every output
under the desktop's directory is the same bytes at master and at the merge,
and run by itself it passes at both. The CUDA suite at the merge: 455 tests,
446 pass, 8 are skipped and 1 fails: `runtime_worker_test`, in
`test_batch_rotates_noisy_output_and_preserves_final_diagnostic`. It is the
test of the runtime worker that failed in master's own run at the merge
before, in another of its cases; this unit touches nothing of it: every
output whose path names it is the same bytes at master and at the merge, and
run by itself ten times at each it passes every time. Master's own suite was
not run again for this merge. The target kinds hold: cuda 1,373 rules, 1,215
built, 157 amd-only, 1 by its own constraint; rocm 1,062 built, 311
nvidia-only. The Jetson's gate stays that of `5c94502c3`.

**What no check holds.** Of the sweep's 97 edits none is left. The list is
what the tool's operators make of the lines it was given. It exchanges no
name for another, so it has no edit of the two flags the runtime's library
is opened with (`DeepStreamBackendIdentity.cpp:61`), and no test looks at
them: it would take a look at the loader's scope after the call. It has no
edit of the build file or of the header's declarations either; what they
change is measured above, in the outputs and the command lines.
`[[gnu::cold]]` on four of NVIDIA's functions changes where the compiler
puts them and nothing a test can read; the program's size above is its
measure. The record's `dlclose` moved above the record's call of the
runtime's function (`DeepStreamBackendIdentity.cpp:78` above `:73`) passes
the four tests: they count that the library is closed once on each way out,
not when. The function is the TensorRT library's, which `hstream-cli` is
linked with itself: closing DeepStream's library, through which it was
found, takes nothing away that the call needs, and no launch tells the two
orders. It would take a runtime that this close unloads. What a launch
prints without a CUDA device is held by no test: `backend_identity_test` and
`backend_identity_device_test` hold the function's answer, and the launches
above, which need a recording to play, were run by hand.
`backend_identity_main_loop_test` expects the Jetson's branch of
`createMainLoop` only where it is built for the Jetson: an x86-64 suite does
not run it. A function of NVIDIA's side that does not return when a test
calls it in its own process ends that test at Bazel's timeout and not as an
expectation: `backend_identity_test` calls `PrintVersion`, `DeviceName`,
`EnginePath` and `DeviceIsIntegrated` so, and `backend_identity_device_test`
the three it asks. The limits are on a launch of the application and on a
child of `backend_identity_test`: the edit that makes `PrintVersion` hang is
an expectation in the launch test and the timeout in
`backend_identity_test`. It would take a watchdog in each test, or every
call in a child.

Not done here: no AMD side is written. [Unit 22](#the-order) writes the one
that refuses. The help texts of the two options still name the SDK.
`PipelineApp.cpp` still takes CUDA's headers through `PreviewGpuSurface.h`,
which the browser session's header brings (unit 14), and through
`common/Surface.h` and `gpu/Runtime.h`, which name the build's own runtime
on either backend.

### Unit 13: sample features

Built. Files: `SampleFeatureHooks.h` and `DeepStreamSampleFeatures.cpp`,
new, beside `deepstream_app.cpp` in `src/apps/hstream-cli`;
`deepstream_app.cpp`; four tests' sources with their targets,
`SampleFeatureHooksTest.cpp`, `DeepStreamSampleFeaturesTest.cpp`,
`SampleFeaturesInProgramTest.py` and `SampleFeaturesInLibraryTest.cpp`, and
the stand-in adaptor the second loads, `StandInMessageAdaptorTest.cpp`; and,
for the new source's notice, a
line of `third_party/deepstream/MANIFEST`, an entry of the pin's
`BUILD.bazel` and a line of `scripts/application_files.txt`.

**The seam** is one header, `SampleFeatureHooks.h`. It holds a struct of
eight function pointers, `hm::application::SampleFeatureHooks`, the two
functions that register a table of them and read it, and eight inline
functions that `deepstream_app.cpp` calls, one where each feature's work
was. It names the application's own structs (`AppCtx`, `NvDsConfig`,
`NvDsPipeline`) and GStreamer's, and nothing only NVIDIA's build has.

| Hook | `deepstream_app.cpp` asks, from | NVIDIA's side, which is the code that was there |
| --- | --- | --- |
| `reset_generation(AppCtx*)` | `reset_pipeline_generation_state`, which `create_pipeline` runs first and `destroy_pipeline` last: after the pipeline's record is cleared, before the context's tables are | Every `c2d_ctx[]` of the context is set to null |
| `configure_multi_uri_source(NvDsConfig*, NvDsPipeline*)` | `create_pipeline`, for a configuration with `use-nvmultiurisrcbin`, whether it lists its sources or has the one group for all of them: after `create_nvmultiurisrcbin_bin` has made the source and, with the one group, the count of sources is set to one, before the source is added to the pipeline | The nine values set on `multi_src_bin.nvmultiurisrcbin` |
| `add_message_converter(NvDsConfig*, NvDsPipeline*, GstElement** src_elem)` | `create_common_elements`, where a common element was made: after the analytics probe is on its source pad, before the analytics tee is made. FALSE ends the creation | Where the converter is enabled: `nvmsgconv` is made, set, added and linked behind `*src_elem`, and becomes `*src_elem` |
| `add_and_link_broker_sink(AppCtx*)` | `create_pipeline`, after the common elements, before they are linked to what follows them. FALSE ends the creation | The function of that name, whole |
| `start_cloud_messages(AppCtx*)` | `create_pipeline`, its last step that can fail: after performance measurement is on, before the pipeline's synchronous bus handler is installed. FALSE ends the creation with the bus left without that handler, and `destroy_pipeline` then stops what was started | `start_cloud_to_device_messaging` for each consumer, and its failure's message |
| `destroy_smart_record(AppCtx*)` | `destroy_pipeline`, under the application's lock and the teardown's watchdog, which ends the process when the hook stalls: after the graceful stop, before `destroy_pipeline`'s own request for NULL. The pipeline is in NULL by then, unless the graceful stop could not take it there | `destroy_smart_record_bin(&multi_src_bin)`, which also sets the bin's count of sources to zero, in every teardown |
| `stop_cloud_messages(AppCtx*)` | `destroy_pipeline`, after the pipeline is gone, before the generation's state is reset | `stop_cloud_to_device_messaging` for each context, which is then null |
| `element_message(AppCtx*, GstMessage*)` | `bus_callback`, for an element message that the application's own handler did not take and that is not a forced end of the stream. FALSE ends the bus watch | The SDK's three custom messages: a stream added, a stream removed, a reconnect given up |

There are eight because the flow has eight such places and no two are next
to each other: merging two would move an operation past its neighbours.

The seven hooks of `create_pipeline` and `destroy_pipeline` run on the
thread that makes or destroys the pipeline: the main thread, or the worker
of a seek that makes the whole pipeline again, while the bus watch is
detached. `element_message` runs where the bus is dispatched: the main
loop's watch, or `dispatch_pending_pipeline_bus_messages` on the main
thread. A hook may touch what it is handed and nothing else of the
application: the context, or the configuration and the pipeline's record.
No private state of `deepstream_app.cpp` is handed over, and none of its
static functions is called from NVIDIA's side.

**Where the plan was wrong.** In nothing its row or the interface of seam 9
says: 39 places, hooks that an NVIDIA-only source registers, no AMD gate.
"The shared files" of the row are one file, `deepstream_app.cpp`. What the
plan did not have is under the two headings on places and on what the
features do today.

**The one statement no NVIDIA launch reaches** is the empty path of the
header's eight functions. With no table registered, or with a member that
is null, a function does nothing and says that the step went well: no
converter, no broker sink, no consumer, a source that gets none of the nine
values, and an element message nobody takes. That is not another backend's
behaviour in a shared file: it is the seam, a table that may hold nothing,
and a build that registers nothing has to turn such a configuration down
before `create_pipeline`, which is [unit 22](#the-order)'s. NVIDIA's build
registers its table in every program that makes a pipeline, so no NVIDIA
launch takes the empty path. `sample_feature_hooks_test` does, in a program
that compiles `deepstream_app.cpp` without NVIDIA's side. For seven of the
eight hooks the empty path is what an NVIDIA launch without the feature
does. Smart record's is the exception: NVIDIA's hook sets the source bin's
count of sources to zero in every teardown, and the header says so where a
side's author reads it.

**State behind the seam.** One piece: the pointer to the registered table.
It is an inline variable of the header, null in the program's image.
NVIDIA's side stores the address of its constant table into it from a
static object's constructor, before `main`, on the thread that starts the
process, and nothing of the application writes it after that. A second
registration replaces the first, and null registers none, which is how the
tests change tables. Everything the features keep stays where it was: the
cloud-to-device contexts in the context's `c2d_ctx[]`, the converter in the
pipeline's `common_elements.msg_conv`, the source in `multi_src_bin`, and
the two tables of sensor records in the context and its performance record,
which `deepstream_app.cpp` still makes and destroys with the pipeline.

**The 39 places** are all in `deepstream_app.cpp`, by the count's script
with one line a place: the eight calls of the SDK's custom messages in
`bus_callback`; four fields of the sink bin in `add_and_link_broker_sink`;
ten in `create_common_elements`, the converter's factory and nine of the
broker's names; two in `reset_pipeline_generation_state`; eleven in
`create_pipeline`, the nine uses of `multi_src_bin.nvmultiurisrcbin` and
two of the cloud-to-device contexts; and four in `destroy_pipeline`,
`destroy_smart_record_bin` and three more of the contexts. Each lies in one
of the runs below. At the unit's first commit the script finds none of
the unit's left, and 283 in all where it found 322. Of the calls an AMD
side has to answer,
three left the shared file with the runs: `destroy_smart_record_bin` of
`deepstream_sources.h`, which the count also has as a place, and the two of
`deepstream_c2d_msg.h`. Four sentences of this document counted the 322
and the 106 calls in the present tense, and say since this unit that they
are the plan's counts when it was written.

**What moved**, by line of `deepstream_app.cpp` at unit 11's head, into
`DeepStreamSampleFeatures.cpp`:

| Lines | What | Where it is |
| --- | --- | --- |
| `:55-56`, 2 | The includes of `gst-nvdscommonconfig.h` and `gst-nvdscustommessage.h` | `:49-50` |
| `:108-120`, 13 | The declaration of `add_and_link_broker_sink`, with its comment | `:52-64` |
| `:134-135`, 2 | The declarations of `s_sensor_info_create` and `s_sensor_info_destroy` | `:66-67` |
| `:156-249`, 94 | The ten functions of the sensor records | `:69-162` |
| `:1464-1502`, 39 | `add_and_link_broker_sink` | `:164-202` |
| `:613-684`, 72 | The three custom messages of `bus_callback` | `:212-283`, in `from_deepstream_app::bus_callback` |
| `:2009-2042`, 34 | The converter of `create_common_elements` | `:298-330`, in `from_deepstream_app::create_common_elements` |
| `:2640-2649`, 10 | The consumers' start in `create_pipeline` | `:343-352`, in `from_deepstream_app::create_pipeline` |
| `:2094-2096`, 3 | The contexts' reset | `:363-365`, in `reset_generation` |
| `:2232-2254`, 23 | The source's nine values | `:371-392`, in `configure_multi_uri_source` |
| `:2859` | `destroy_smart_record_bin(&appCtx->pipeline.multi_src_bin)` | `:398`, in `destroy_smart_record` |
| `:2949-2954`, 6 | The contexts' stop | `:405-410`, in `stop_cloud_messages` |

Both files are made by a script from those ranges, so a moved line is the
base's line, but for two leading spaces that the 58 lines of three runs
lost with the block they stood in (`:2009-2042`, `:2232-2254`, `:2859`).
By tokens, with comments left out and strings kept, the
twelve runs, 299 lines and 1,839 tokens, stand whole in NVIDIA's side. What
that file holds beyond them is 226 tokens on 56 lines, which is what it
took to make functions of the runs:

- four `#include` lines, for the header, `deepstream_app.h`,
  `deepstream_common.h` and GStreamer;
- `from_deepstream_app::bus_callback(appCtx, message)`: the three messages
  stand in a `switch` on the message's type with the one `case` they had,
  so that their `return FALSE` and their `break` mean what they meant, and
  the function ends with `return TRUE`;
- `from_deepstream_app::create_common_elements(config, pipeline, src_elem)`:
  `gboolean ret = FALSE` at its head and `ret = TRUE; done: return ret;` at
  its end, so that the converter's `goto done` has its label; the three
  parameters have the names the moved lines use;
- `from_deepstream_app::create_pipeline(appCtx)`: the same frame, and the
  two locals the moved lines use, `config` and `i`;
- `reset_generation`, `configure_multi_uri_source`, `destroy_smart_record`
  and `stop_cloud_messages`: a signature and a closing brace each, and `i`
  in the last;
- the table of the eight and the static object that registers it.

`deepstream_app.cpp` has this in the runs' places:

| At unit 11's head | Was | At the head | Is |
| --- | --- | --- | --- |
| before `:27` | nothing | `:27` | `#include "SampleFeatureHooks.h"` |
| `:613-684` | the three messages | `:504-506` | `if (!hm::application::SampleFeatureElementMessage(appCtx, message)) { return FALSE; }` |
| `:2009-2042` | the converter | `:1791-1793` | `if (!hm::application::AddMessageConverter(config, pipeline, src_elem)) { goto done; }` |
| `:2094-2096` | the contexts' reset | `:1845` | `hm::application::ResetSampleFeatureGeneration(appCtx);` |
| `:2232-2254` | the nine values | `:1981` | `hm::application::ConfigureMultiUriSource(config, pipeline);` |
| `:2598` | `add_and_link_broker_sink` | `:2325` | `hm::application::AddAndLinkBrokerSink` |
| `:2640-2649` | the consumers' start | `:2367-2369` | `if (!hm::application::StartCloudMessages(appCtx)) { goto done; }` |
| `:2855` | a comment's line that named `destroy_smart_record_bin()` | `:2575` | the line, naming smart record |
| `:2859` | the call | `:2579` | `hm::application::DestroySmartRecord(appCtx);` |
| `:2949-2954` | the contexts' stop | `:2669` | `hm::application::StopCloudMessages(appCtx);` |

**A message keeps its words.** The sample's message macros print the
function they are in. Three of the pieces left a function and print through
those macros, so on NVIDIA's side they are functions of the same names,
`bus_callback`, `create_common_elements` and `create_pipeline`, in a
namespace `from_deepstream_app`; `add_and_link_broker_sink` moved whole.
Every message reads as it did but for its line number. The ten functions of
the sensor records and `add_and_link_broker_sink` stand at file scope with
the linkage they had, so their symbols are the same in the new object.

**NVIDIA's side is a source, not a library**, as unit 11's is:
`DeepStreamSampleFeatures.cpp` is among the sources the NVIDIA application
compiles from its directory, and no ROCm target compiles it.
`deepstream_app.cpp` names nothing of it, so a program links without it and
its hooks then do nothing in silence; a library would make that easy, since
a linker drops an archive's member that nothing names.
Each program of NVIDIA's that compiles `deepstream_app.cpp` and is to have
the side is held to it. `sample_features_in_program_test` reads the symbols
of the built `hstream-cli` and of `pipeline_graceful_stop_test`, which takes
the two sources from one list of the build file with
`deepstream_sample_features_test`, a test that fails without the side.
`sample_features_in_guard_test`, manual as its program is, reads
`configurator_guard`'s. The application's test library is the one place
where the side is an archive's member: it is linked whole (`alwayslink`),
and `sample_features_in_library_test` and
`sample_features_in_static_library_test` ask a program linked from it for
the registered table, once against the library's shared object and once
statically. `sample_feature_hooks_test` alone compiles `deepstream_app.cpp`
without the side, which is its subject.

**What stays in `deepstream_app.cpp`.**

- The two calls of `create_nvmultiurisrcbin_bin` and the message between
  them. The function is NVIDIA's source bin's, declared in
  `deepstream_sources.h`: the count has it among the calls an AMD side
  answers ([seam 1](#the-seams)), and only the nine uses of the element as
  places.
- What belongs to the features and names nothing of NVIDIA's:
  `use_nvmultiurisrcbin` of the configuration, which `deepstream_app.cpp`
  tests in six places and `PipelineApp.cpp` in two, and the two tables of
  sensor records, which `deepstream_app.cpp` makes and destroys with the
  pipeline and of which the shared `deepstream_perf.cpp` reads one.
- The sink bin and the source bin make the broker's sink and the
  smart-record contexts. They are NVIDIA's files, which an AMD side
  answers.

**Places the count did not have.**

- The two calls into `deepstream_c2d_msg.cpp`,
  `start_cloud_to_device_messaging` and `stop_cloud_to_device_messaging`.
  The count's pattern for the broker does not match their names. They are
  in the two runs of the consumers, and moved.
- The ten functions of the sensor records, which only the custom messages'
  handling called. Moved with it.
- `destroy_smart_record_bin` is not smart record's alone: after the record
  contexts it sets the source bin's count of sources to zero, in every
  teardown of every launch. The hook does that on NVIDIA as before; a side
  that registers none has a source bin of its own to count.
- `#include <gst-nvdscustommessage.h>`, a header the pin holds, used by the
  moved code alone. It left with it.

**Whose text moved.** `deepstream_app.cpp` is built on the sample's
`deepstream_app.c` ([unit 6](#unit-6-the-three-application-sources)). By
the provenance report's measure 1,714 of its 3,079 lines hold part of a run
of ten tokens that the sample has, and of the 299 lines that moved 230 do.
So `DeepStreamSampleFeatures.cpp` opens with `deepstream_app.cpp`'s two
comments, the notice and what was changed, has a `rebuilt` line of its own
on the same base in the manifest, as `deepstream_dsexample.cpp` and
`deepstream_dsfieldmask.cpp` already share one, and is among the pin's
`APPLICATION_FILES`. The header and the tests are new text and carry no
notice. `scripts/application_residue.py` at the head gives the new source
this row: 432 lines; 80% of its runs in its base and 14% of the base's in
it; and by column:

- *In the base, 249*: lines the sample's file has at the pinned commit.
- *Elsewhere in 9.2, 3*: lines some other file of that commit has: a
  `break;`, a `gboolean ret = FALSE;` and the closing brace of a function.
- *Earlier only, 2*: the headers of `create_common_elements` and
  `create_pipeline`, which begin as 7.1's and 8.0's do.
- *First commit, 38*: lines that are new with this file, the frame.
- *Later commits, 3*: two `break;` lines and one `if` that later commits
  of this repository wrote into `deepstream_app.cpp` and this unit carried
  over.

For `deepstream_app.cpp` it gave 2,790 lines, 47% and 54%, and 1,350, 62,
8, 0 and 724 where unit 11's head had 3,079, 53% and 67%, and 1,558, 63, 9,
0 and 739. At the merge of master `f8aa9b789` it gives 2,794 lines, 47%
and 54%, and 1,350, 65, 8, 0 and 725 where master has 3,083, 53% and 67%,
and 1,558, 66, 9, 0 and 740, and the new source's row is the one above. No
other file's row moves. Its second list has 4 code lines and 25
comment lines for the new source, one of the four the line that
`deepstream_app.cpp` had there. The list of the files measured together
names the new source, as the script asks of a file with a line of the
manifest, so it holds 74 files with unit 12's source; the corrections to
`third_party/deepstream/README.md` say what that makes of its totals,
which are measured over the 74.
`docs/gpu-backend-provenance.md` is the report script's output at this
tree: 94 files listed where 93 were, a row for the new source, and the row
of `deepstream_app.cpp` at 2,794 lines and 47% where master's reads 3,083
and 53%.

**What the features do in this application today.** Shown at base and
head, they turned out to be further from the sample than the plan knew:

- A configuration with a `message-converter` group, even one switched off,
  with a `message-consumer` group, with `nvds-analytics`, or with a
  broker's sink whose group has one of the nine keys it hands to the
  converter's reader (`msg-conv-config` and its neighbours) ends in an
  abort while it is parsed: the YAML parser hands those readers the
  configuration's directory where they want its file.
- A broker's sink without such a key is taken, and `create_pipeline` then
  runs `add_and_link_broker_sink`, which links the sink to the analytics
  tee. With the sink's own converter on, which is its default, `nvmsgconv`
  has no file to read and the pipeline does not reach PAUSED. With it off
  (`disable-msgconv: 1`) and a protocol library that answers, the SDK's
  sample stream plays to its end, with one such sink or with two. With a
  broker that refuses the connection the pipeline does not reach PAUSED,
  and with no common element, so no analytics tee, the function refuses
  the pipeline with its own message.
- A key-file configuration, the form the sample's own files have, is
  refused before it is parsed: the asset stage reads every `-c` file as
  YAML, and the launch ends with status 3.
- `use-nvmultiurisrcbin: 1` starts, in the branch of a listed source: the
  YAML form reads `source0` and has no group for all sources. The element
  is given its nine values there. The YAML form has no list of streams for
  it, its REST server does not start in this application, and it idles
  until it is interrupted, so no stream is added and no custom message
  comes.
- An RTSP source, which smart record needs, faults at its first decoded
  pad.

So two of the five run moved lines of their own in the built application:
a broker's sink, as far as `add_and_link_broker_sink` and the elements it
links, and `nvmultiurisrcbin`, as far as its nine values. The measure below
has launches of both, base beside head. Each of the other three ends the
same way at base and head before its own lines are reached. What every
launch that makes a pipeline runs of the moved code is each hook's lines
for no feature: the contexts' reset, the converter's and the consumers'
tests of the configuration, the loop over the sinks,
`destroy_smart_record_bin`, the loop over the contexts at the stop, and the
three predicates for an element message nobody took. The RTSP launch
reaches `Pipeline ready`, past `create_pipeline`'s hooks, before it faults.
The rest only `deepstream_sample_features_test` runs, below, on the SDK's
own elements and messages: the three custom messages, the converter, and
the consumers' start and stop.

**Where the lines of `deepstream_app.cpp` stand.** Before the last merge
of master the file was 2,790 lines, 289 fewer, and a line that unit 11's
head has at L stood at:

| L | Stands at |
| --- | --- |
| 1 to 26 | L |
| 27 to 54 | L + 1 |
| 57 to 107 | L - 1 |
| 122 to 133 | L - 15 |
| 137 to 155 | L - 18 |
| 251 to 612 | L - 113 |
| 684 to 1463 | L - 182 |
| 1504 to 2008 | L - 222 |
| 2042 to 2093 | L - 253 |
| 2097 to 2231 | L - 255 |
| 2255 to 2639 | L - 277, but for 2598, the broker sink's call |
| 2649 to 2948 | L - 284, but for 2855 and 2859 |
| 2955 to 3079 | L - 289 |

A line number this document gives for the file, which is of `a565d5625`,
is 24 lower than L: the notice came after it. Master has since put four
lines into the bus's synchronous handler, after `:225` of the file as this
table has it: at the head a line from `:226` on stands four further, as
it does in master's file. The head's file is 2,794 lines and master's
3,083, 289 more.

**The tests.** Six targets of `src/apps/hstream-cli`, NVIDIA-only, five in
the ordinary suite and one manual. None needs a GPU. A failed expectation
ends its case with its message, and the cases after it still run.

- `sample_feature_hooks_test` compiles `deepstream_app.cpp` without NVIDIA's
  side, which is what a build without the features is. With nothing
  registered it runs the bus handler on an element message, a teardown of a
  pipeline that ran, and `create_pipeline` and `destroy_pipeline` of four
  configurations: the application's own source bin and `nvmultiurisrcbin`,
  the second with the one group for all sources and with a listed source,
  with performance measured and not. It holds that each goes through. With a
  table that records its calls it holds which hooks are asked and in which
  order, and where each stands among the application's own steps, by what
  the hook finds at its moment: the pipeline's record cleared and the
  context's tables not yet; the source made, not yet in the pipeline, with
  one source counted; the analytics probe on and no tee; the tee made and
  the demuxer unlinked; everything linked, performance measurement enabled
  where the configuration asks for it, and the pipeline's synchronous bus
  handler not yet installed; the pipeline in NULL under the application's
  lock; the pipeline gone and the generation's state not yet reset. The
  teardown of a pipeline that ran is run in a pipeline that counts its
  requests for NULL: one when smart record's hook is asked, the graceful
  stop's, and one more after it. A hook that fails ends the creation and
  leaves the bus without the handler. A hook of smart record that stalls is
  ended by the teardown's watchdog, with its status and its words: that case
  runs in a child process. A table with one member asks that member at its
  place and no other, for each of the eight. A recording hook that is handed
  another context than the one under test writes that down and reads nothing
  of it.
- `deepstream_sample_features_test` links NVIDIA's side. It holds that the
  table is registered before `main`; the three custom messages, made by
  the SDK's own constructors, with the sensor records they add and remove,
  which hold copies of the message's strings and are freed with them when
  the stream is removed, the graph the application dumps for each, and the
  performance display's lock left free; what a message that lacks its
  source's number or its answer is taken for; the configuration's first
  source among the RTSP sources that still try; the converter on the real
  `nvmsgconv`, by reading its properties back, and its message when it
  cannot be made and when the link fails; the broker's sink; the nine
  values on the real `nvmultiurisrcbin`, with each list the configuration
  lacks left as the element had it; the consumers' start and stop through
  a stand-in adaptor library that writes down what it is called with,
  where the SDK would load a broker's, and that only a consumer that was
  started is handed to the stop; and the count of sources after the
  smart-record hook. What the code frees is seen by its own calls of
  `g_free`: the test's link hands those of the sources the test compiles
  to the test (`--wrap`), and the sources are compiled as the application
  compiles them. Before it stops a consumer it waits until the other
  threads of the process sleep. The SDK's broker library joins a
  connection's worker with a lock held that the worker takes once as it
  starts (`src/utils/nvmsgbroker/nvmsgbroker.cpp` of NVIDIA's published
  sources), so a stop that follows a start at once can stand still: 9 runs
  of the test in 120 did, until it waited. The application has that at
  base and head alike, where a `create_pipeline` fails after its consumers
  started.
- `sample_features_in_program_test` reads the symbols of the built
  `hstream-cli` and of `pipeline_graceful_stop_test`, and fails unless each
  defines the table, the static initialiser that registers it and two
  functions of the moved code. `sample_features_in_guard_test`, the manual
  one, is the same test of `configurator_guard`.
- `sample_features_in_library_test` and
  `sample_features_in_static_library_test` are one source linked from the
  application's test library in the two ways. Each fails unless a table with
  all eight hooks is registered in it.

**Single edits.** The list is made by rule, and was made before one was
run: 268 edits, by the script the cut units share, at `299443ea3`. Every
place of NVIDIA's side (206 edits) and of the header (45) is edited by each
of the script's sixteen operators that applies there: the condition of an
`if` or of a `?:` made true and made false, an operand of `&&` or `||`
dropped, a `!` dropped, a comparison turned, a `return` in a branch
removed, a statement that is a call or an assignment deleted, a string
changed, a `break` removed, a number changed. The lines of
`deepstream_app.cpp` that this unit touched (17 edits) are edited by the
fourteen operators the script applies by default. Each edit is built in a
clone and the three tests are run against it, each under a time limit and
a memory limit, four at a time at most.

At `299443ea3`, 4 do not build, 204 fail a test, 2 do not end, 51 pass the
three tests, and 7 pass them with the unedited build's bytes in
`hstream-cli` and in both test programs. Every edit of the header that
builds, 41, and every edit of `deepstream_app.cpp` fails
`sample_feature_hooks_test`. The 60 that no test failed are of NVIDIA's
side. `deepstream_sample_features_test` gained its cases for them at
`b65141e84`, and the 53 that had passed or not ended were run again there:
40 fail, the two that had not ended among them with a failed expectation,
and 13 pass.

So of the 264 that build, 244 fail a test: 211 with a failed expectation,
and 33 in the edited code's own fault, which is 31 times a call through a
null pointer or a use of an element that was not made, and twice the
unlocking of a mutex that is not locked. The 20 that pass leave what the
program does as it was, and no check holds them. By line of
`DeepStreamSampleFeatures.cpp`:

- `:79`, `:80`, `:128`, `:129`, `:282`, `:285`, `:288`: the compiler
  writes the same program, the same bytes. They are the two destroy
  functions' own tests for a null record, made false or left without
  their `return`, which the one caller of each has made already, and
  three `break`s that fall through to another.
- `:81`, `:84`, `:130`, `:133`, `:136`: a record's string is freed if it
  is not null. Made always true, `g_free` is handed a null pointer, which
  it takes and does nothing with.
- `:105`, `:158`: a record is taken out and destroyed if the table had it.
  Made always true, the table is asked to remove a key it does not have,
  and the destroy function returns at its own test.
- `:121`: the source's number is stored into the performance display's
  record a second time, after the whole record was copied.
- `:238`, `:254`: the `break` after a stream added and after a stream
  removed. Without it the message is asked whether it is one of the other
  two, and a message has one name.
- `:256`, `:259`: whether a message is a reconnect's, and whether the
  SDK's parser took it. Either made always true leaves the other, and each
  is true wherever the other is: the parser answers FALSE for a message
  that is not a reconnect's and for no other
  (`src/gst-utils/gstnvdscustomhelper/gst-nvdscustommessage.c` of
  NVIDIA's published sources).
- `:343`: the count of consumers is tested before the loop over them.
  Made always true, a count of zero does not enter the loop.

What the script's operators do not make is the order of two statements, a
call moved into a branch, a member taken for its neighbour, and an argument.
A reviewer's edits of those kinds, by hand, found seven that passed every
test: five moves of a hook's call in `deepstream_app.cpp` (smart record's
hook after `destroy_pipeline`'s own request for NULL, and before the
watchdog; the cloud start before the performance block, and after the bus
handler; the source's hook only where no source is listed), a place of the
header that looked at another member's presence, and the value handed to
`batch-size`. An eighth, a null context handed on, failed only by a fault
of the test's own recorder, where an expectation belonged.
`sample_feature_hooks_test` gained the marks
and cases its paragraph above tells, and a list of 34 such edits, written
before one was run, was run by the shared runner at `9abd489eb`, each test
inside the runner's container: 13 orders and branches of
`deepstream_app.cpp`, 15 members and arguments of the header, 5 lines of the
build file that take NVIDIA's side from a program that is to have it, and
the value. 33 fail, each with a failed expectation that names its case. The
one that passes is the value handed to `batch-size`,
`DeepStreamSampleFeatures.cpp:386`: the installed SDK's `nvmultiurisrcbin`
has no property of that name, so the sample's line sets nothing and GLib
says so, at base and head; the test holds that the property is named, and
the value only with an SDK whose element has it. At the same commit the
header's 45 by rule were made and run again, since its comments changed,
with the outcome they had, 4 that do not build and 41 that fail, and the
twenty above pass as they did. `9abd489eb` is the branch's code with master
`731ce30ce`; the head differs from it in the plan and in two test sources of
unit 11's that master brought, and the three files that are edited, the
build file and the unit's tests are the same blobs.

Before the shared script was there, a list of 142 written by hand was run:
141 edits of the three files at `c4cd67452` and `563904799`, and one of
the build file at `363f37d73`. Each fails a test. Two of the 141 had passed
when first run, and each got a case: the run ending when every RTSP source
gave up although the stream had not ended, and the bus watch left in place
when every source gave up. The one of the build file leaves NVIDIA's side
out of the application's target: the two function-level tests pass under
it and `sample_features_in_program_test` fails.

**Measure.** The base against the head, by the gate every cut shows. The
base was unit 11's head while that unit was open, and is master since it
landed.
The application was measured with the base at `9abdec612` and the head at
`fbd1f95d9`, which is not in the branch: it is the unit's first commit,
`6fc4102ed`, less thirty lines of one test's source, with the application's
three sources the same blobs. The base was `e993b64b9` after that, which
added unit 11's tests, the pin's hardened tools and this document's new
layout, and changed no source the application compiles: on the RTX 4090's
host and on the Jetson `hstream-cli` built at `e993b64b9` and at the
unit's commits up to `b65141e84` is the same bytes as the two programs
that the reference run, the sessions and the feature launches ran. Of what
is below, the hashes are of `e993b64b9` and `363f37d73`. The compile
command lines are of `e993b64b9` against `d01b09eb5` and against
`b65141e84` on x86-64, and against `363f37d73` under ROCm. The target
kinds are of `e993b64b9` and `363f37d73`, in both configurations. The
commits after `363f37d73` change the two function-level tests' sources,
comments of the build file and one test's link, and the unit's tests pass
at the last of them, `b65141e84`, on both architectures.

Two merges came after those measures. Unit 11's head moved to `8c8d15ddc`,
with more cases of its tests and master's changes of the desktop. Master
`de8b5d316` then brought changes of sources the application compiles: the
browser session's reset at a seek, the Jetson's conversion for its 8-bit
archives, and the game's storage. The unit's change against unit 11's head
with master is the change it was, by its patch id, and on x86-64 the
objects of its two sources are the same bytes as before the merges, at the
merged base and at the merged head alike. Measured again there:

- the outputs, in the same roots: on x86-64 9,039 of the merged base's
  9,068 are the same bytes at the merged head, and the 29 that differ and
  the 52 only the head has are the files they were; the 1,894 compile
  command lines both have are identical; under ROCm 8,449 of 8,459 are the
  same bytes, the ten that differ are the ten below, and the 1,554 compile
  command lines are identical;
- the tests: the CUDA suite, 436 pass, 8 are skipped and none fails; the
  ROCm test set, 374 pass, 70 are skipped and none fails; the target
  kinds, with 1,037 of the rules in a ROCm build at the merged base and
  head alike, and 1,187 and 1,193 in a CUDA build, the six more; the
  unit's three tests and `pipeline_graceful_stop_test` natively on the
  Jetson;
- the reference run, with the merged base and head launched in turn, six
  rounds, beside other jobs on the host and on the device: the median of a
  side's six runs is 77.24 fps at the base and 77.30 at the head in the
  standard profile, and 67.87 and 68.82 in the low one. A side's best run
  is 77.465 and 77.399, and 68.893 and 68.895. Eight of the 24 runs, five
  of the base and three of the head, are more than 0.5 fps under their
  side's best, by 0.7 to 12.7, and the other sixteen within 0.32 of it;
  that line was drawn after the runs, and no run is left out of a median.
  Three runs a side back to back, as the run's own comparison takes them,
  give 68.671 fps and 68.658 in the low profile, within its budget of 2%.
  In the standard one they give 70.790 and 75.169: another program held
  8,466 MiB of the device as the first run began, the budget there is the
  base's own noise floor, 15.2%, and "within the budget" shows nothing;
  the runs in turn bear the claim.

The Jetson's tables, the sessions and the feature launches were not made
again: master's changes are in base and head alike there.

The first round of review and a third merge came after that. `73cc21eaf` and
`ed71e2819` give the tests their marks and cases and the build file its
rule, and change nothing of the application's sources but comments of the
header. The gate was started with master at `731ce30ce`, where it held unit
9's four parts of `src/apps/apps-common` and the scoreboard's fit for one
game: at `27fad710e`, which is the merged base above with that master, and
`9abd489eb`, the branch with it. Neither is in the branch, because unit 11
then landed on master and the branch holds master `1f0578aa7` by one merge,
`6f8ae55b5`: the base is master itself. Base and head each differ from the
earlier pair in two test sources of unit 11's and this document, and
`hstream-cli` is the same bytes at `27fad710e` and at master, and at
`9abd489eb` and at the head, on x86-64 and on the Jetson. So what was made
at the earlier pair is of the same programs: the comparison by symbol on
both architectures, the unit's tests on the Jetson, and the single edits. At
master `1f0578aa7` and at `6f8ae55b5`:

- the outputs, in the same roots: on x86-64 9,092 of master's 9,121 are the
  same bytes at the head; 27 differ, which are the files they were less the
  test library's two archives; those two are only master's, because the
  library is linked whole now and its archives have another name; and 76 are
  only the head's, the new source's objects, the tests with their files and
  the stand-in adaptor. Under ROCm 8,663 of 8,673 are the same bytes and the
  ten that differ are the ten. The compile command lines both have are
  identical, 1,898 on x86-64 and 1,630 under ROCm. Of the 1,461 link and
  archive command lines both have on x86-64, 1,457 are identical and four
  gain the new object and nothing else, which are `hstream-cli`,
  `configurator_guard`, `pipeline_graceful_stop_test` and the test library's
  shared object, and under ROCm the 1,445 are identical;
- the tests: the CUDA suite, 440 pass, 8 are skipped and none fails, at
  `9abd489eb` and again at the head; the manual test of
  `configurator_guard`; the ROCm test set, 377 pass, 71 are skipped and none
  fails; the target kinds, with 1,048 of the rules in a ROCm build at master
  and at the head, which leaves out nine of the unit's rules as NVIDIA's
  where it left out six, and 1,194 at master and 1,203 at the head in a
  CUDA build, the nine more;
- the reference run in turn, with the device's compute programs read at the
  start and at the end of every run, and a pair set aside where another
  program held 300 MiB or more at any of its four readings. In the standard
  profile 17 pairs were made in four holds of the device and 16 count: nine
  of the ten in which each program stood in its own clone, one being set
  aside for another work's test that held 386 MiB as the head's run ended,
  and the seven from one place, where the program file is swapped for each
  launch as for the start-up below. The head less the base, in fps: in the
  clones -0.044, -0.184, -0.220, -0.242, -2.548, +3.646, -0.098, +0.020 and
  +0.027; from one place -0.019, -0.043, -0.499, +1.318, -0.254, -0.048 and
  -0.079. In the low profile four pairs were made and three count, the
  first having another unit's application on the device, 4,869 MiB, as the
  base's run began: +0.057, +0.497 and +1.143. A set made before the device
  was read at a run's ends, from 14:31 to 14:44 PST at `27fad710e` and
  `9abd489eb` beside this unit's own suite, is not counted.

  The claim rests on what was stated before the runs: the run's own
  comparison over the pairs that count is within its budget in each of
  the five sets. That budget is the larger of 2% and the two sides' noise
  floors. It is 2% in four of the sets. In the first standard set in the
  clones, six pairs with the base's runs from 73.822 to 77.388 fps, it is
  the base's own floor, 4.61%, where the head's floor is 3.43%. The head's
  median rate is -0.24%, -0.05%, -0.12% and +0.03% of the base's in the
  four standard sets (that one, the two from one place and the second in
  the clones) and +0.95% in the low one, and its median peak memory is at
  most 0.20% above the base's (`budgets2.py` of this unit's evidence,
  which runs the script's own summary and comparison over the kept
  runs). The size, said plainly: the head is the slower one
  in 12 of the 16 standard pairs and lower by 0.064 fps at their median,
  0.08%, and it is the faster one in the 3 low pairs. No cause is claimed.

  What sets the size of a pair's difference, and not its sign, is a short
  interval. The application prints a progress record every five seconds, a
  run's rate is the video between its first record and its last over the
  time between them, and an interval delivers 385 frames, give or take
  one, unless something holds the run up. An interval counts as short when
  it delivers 2.5 frames or more under the run's median interval, the
  first interval left out, which holds the start's burst; two scripts of
  this unit's evidence find them, `progress_intervals.py` and
  `pairs_intervals.py`. That rule was written after the pairs were run, so
  what it picks is a selection made afterwards. The 7 standard pairs in
  which neither run has a short interval bear one thing, the rate where
  nothing holds a run up: there the head less the base is -0.098, -0.079,
  -0.044, -0.043, -0.019, +0.020 and +0.027 fps, the head the slower one
  in 5 and lower by 0.043 fps at the median. In the 9 with a short
  interval in either run the difference is 0.048 to 3.646 fps and the head
  is the slower one in 7. The 12 standard runs of master without a short
  interval have a median of 77.352 fps, from 77.284 to 77.481, and the 9
  of the head 77.306, from 77.292 to 77.468.

  That the head is not held up more often is a matter of counts. Of these
  42 runs, 9 of master's 21 and 10 of the head's 21 have a short interval,
  of 4 to 143 frames, at any place of the run: 5 and 8 of the 17 standard
  runs a side, 4 and 2 of the 4 low ones. A second set of runs, made
  independently, has seven standard runs a side and six low ones
  (`intervals_r2.py`, `allsets_r2.py`, `r2-analysis.txt`). Three standard
  and three low runs a side of it were made at the pair before,
  `ce96e5e68` and `462e583c1`, each program in its own clone; four
  standard pairs and three low ones at master `1f0578aa7` and at
  `ce8410b5e`, from one place. `462e583c1` differs from `d0a1cdbdd`, and
  `ce8410b5e` from `6f8ae55b5`, in this document alone, and the runs of
  the earlier pair stand beside the others because the moved code is the
  same: `deepstream_app.cpp` is the same file at both bases, and it and
  `DeepStreamSampleFeatures.cpp` are the same files at both heads. Over
  both sets a short interval is in 5 of 24 standard runs of the base and
  in 9 of 24 of the head, and from one place in 3 of 11 each; without the
  runs of the earlier pair, in 5 and 8 of 21. With no rule at all, over
  every run of a clean pair of both sets, the sides' medians are 77.324
  and 77.304 fps in the standard profile, the head lower by 0.03%, and
  68.331 and 68.358 in the low one; without the runs of the earlier pair
  they are 77.326 and 77.299, the head again lower by 0.03%, and 68.053
  and 68.203;
- the launches that reach two of the features, with no game, base beside
  head, two rounds with the side that goes first changing, 28 launches, no
  compute program on the device before or after any. A broker's sink
  without a key of the converter, with the unit's stand-in adaptor as its
  protocol library: with the sink's converter on, status 13 at both, where
  `nvmsgconv` has no file and the pipeline does not reach PAUSED, after the
  adaptor was asked to connect and to disconnect; with the converter off,
  and with two such sinks, the SDK's sample stream plays to its end with
  status 0 at both, and the adaptor is asked to connect and to disconnect
  once for each sink; with a broker that is not there, status 13 at both,
  `Could not configure supporting library`, after two refused connections;
  with no common element, status 13 at both and the function's own message,
  `broker added without analytics`, printed by `add_and_link_broker_sink`
  at line 1486 of `deepstream_app.cpp` at master and at line 186 of the new
  source at the head. `nvmultiurisrcbin` with a listed source idles to the
  time limit at both, after GLib's complaint that the element has no
  property `batch-size`, which is one of the nine the hook sets. Each launch
  prints the same lines at base and head, and the adaptor's log is the same
  bytes. In the three configurations that play, the one with no feature
  among them, lines that different threads print change places from one
  launch to the next, between a side's two launches as between the sides,
  and in one launch of master with no feature another thread's lines stand
  between the words of one line. By elements and links the graphs are the
  same in all 28 comparisons, 24 of them of launches that left dumps;
- how often the bus handler reaches the hook's place, by a preloaded
  counter in front of the SDK's `gst_nvmessage_is_stream_add`, which is the
  first call at that place at both commits: 8 times in a run of the
  reference command cut to ten seconds, at master and at the head, two runs
  of each, every time on the process's first thread.

Master moved again while that round was answered, and through this unit's
files: the scoreboard's timeline (`5329c3495`), which puts four lines into
the bus's synchronous handler of `deepstream_app.cpp` and names it
`pipeline_bus_sync_handler`, the camera's look-ahead (`3ef00cd88`) and
unit 12 (`f8aa9b789`). The branch took master `f8aa9b789` by one more
merge, `c85b2b80c`, and `e62459110` after it corrects a comment of
`sample_feature_hooks_test`. Eight files conflicted. Where unit 12 and this
unit each add a line for a new source, both lines stay, master's first:
the list of the files measured together, the manifest and the pin's build
file, the bullet and the table's row of `LICENSING.md`, the bullet of
`AGENTS.md` and two sentences of the pin's README. In the application's
build file the one `exports_files` names both sources, and master's new
test stands before this unit's comment at the test library. The provenance
report is its script's output at the merged tree. The counts that a second
new source moves are measured there, not added: 74 files in the list; 70
lines of the manifest for the application's files, 56 of them `rebuilt` and
54 of those C++ files; and the README's totals of the second list, from
the residue script over the 74 files. The unit's change under
`src/apps/hstream-cli`, the build file left out, is the diff it was against
`1f0578aa7`, by its patch id. The mark of the synchronous bus handler holds
with master's handler: the test's context has none of the callback that
master put ahead of the scoreboard's message. At master `f8aa9b789` and at
`e62459110`, measured as a later merge of master is:

- the outputs, in the same roots: on x86-64 9,231 of master's 9,262 are the
  same bytes at the head; 29 differ, which are the 27 by their paths and
  two programs that master added and that link the application's test
  library, `backend_identity_main_loop_test` and
  `pipeline_scoreboard_timeline_test`; the library's two archives are only
  master's; and 76 are only the head's. Under ROCm, with no library path in
  the shell, 8,771 of 8,781 are the same bytes and the ten that differ are
  the ten. The compile command lines both have are identical, 1,942 on
  x86-64 and 1,654 under ROCm. Of the 1,487 link and archive command lines
  both have on x86-64, 1,483 are identical and the same four gain the new
  object and nothing else; under ROCm the 1,465 are identical;
- by symbol, master's `deepstream_app.o` against the head's and
  `DeepStreamSampleFeatures.o`. Without optimisation and with `__LINE__`
  fixed, which is the measure where master edits the file as well, 676 of
  681 functions have the same instructions, 5 differ and 21 are only the
  head's: the names of the comparison before the merge, each with the
  sizes it had. Optimised, 49 of 54 with `__LINE__` fixed and 44 of 54 as
  shipped, with those comparisons' names too. The shipped `hstream-cli`
  has 752 bytes more code, 8,147,698 where master has 8,146,946, in a file
  952 bytes larger;
- the tests on the RTX 4090's host: the unit's five tests of the suite and
  `pipeline_graceful_stop_test`, ten runs each; once master's new
  `pipeline_scoreboard_timeline_test`, the four tests that link the
  application's test library and the manual test of `configurator_guard`;
  and the CUDA suite, 460 tests of which 452 pass, 8 are skipped and none
  fails. Master's ids are those less this unit's five, with the same eight
  skipped, by a run of unit 12's at `b3b2c35ac`, which is master but for
  this document: 446 of its 455 pass, and the one that fails there,
  `runtime_worker_test`, passes here. The ROCm test set, which a later
  merge is not asked for, has 384 that pass and 76 skipped, of 460;
- the target kinds: 1,062 of the rules in a ROCm build at master and at the
  head, which leaves out nine more as NVIDIA's at the head, and 1,215 at
  master and 1,224 at the head in a CUDA build.

The Jetson was not asked again for this merge: its tables and tests are of
the commits above, and master's changes touch none of this unit's new
files.

The gate's parts, each with its first measure:

- *Built.* `//...` and `configurator_guard`, a base and then its head in
  one clone and one output root, with no cache, every output hashed. A
  root's first snapshot is built from nothing. A later commit is built in
  the same root, where only the actions whose inputs changed run again,
  and the bases of these tables were built so, after earlier snapshots of
  this work, the head's among them. On x86-64, with NVIDIA's seven manual
  targets that reach the code built too, 9,027 of the base's 9,056 outputs
  are the same bytes at the head; natively on the Jetson 8,984 of 9,013;
  under ROCm 8,448 of 8,458, where the ten that differ are six lists of
  the files of the pin's three tests and four marks of the licence check,
  each of which names the new source. The 29 that differ on NVIDIA are the same
  files on both hosts: the five objects of `deepstream_app.cpp` with their
  dependency files, the two archives and two shared objects of the
  application's test library, seven programs, which are `hstream-cli`,
  `configurator_guard`, `pipeline_graceful_stop_test` and the four tests
  that link the library, and eight lists of files of the pin's tests and
  `no_python_runtime_test`. The desktop, every plugin and every other
  program are the same bytes. The command line of every compile action
  both commits have is the same, options, defines and the order of the
  include directories: 1,890 on x86-64 and 1,554 under ROCm. The new
  source is compiled with its neighbour's command line in each of the four
  targets that compile both.
- *By symbol.* The objects are compared, the base's `deepstream_app.o`
  against the head's and `DeepStreamSampleFeatures.o`, with every place the
  assembler left to the linker named by its relocation. Compiled without
  optimisation and with `__LINE__` fixed, 676 of the base's 681 functions
  have the same instructions at the head, on x86-64 and on the Jetson
  alike, `add_and_link_broker_sink` and the ten of the sensor records among
  them. The five that differ are the five that call a hook:
  `bus_callback`, `create_common_elements`,
  `reset_pipeline_generation_state`, `create_pipeline` and
  `destroy_pipeline`. None is gone. The 21 that are new are the seven that
  hold a moved run, the registration's four symbols and the header's ten
  inline functions. The optimised objects, which are what ships, stand
  beside that: on x86-64 49 of 54 functions are the same, and the five that
  differ are three of the edited ones and two parts the compiler split off
  them, `bus_callback` at 2,679 bytes where it was 4,226, `create_pipeline`
  at 12,406 where it was 13,129, and `destroy_pipeline` at 1,406 where it
  was 1,425; on the Jetson 42 of 45, with `bus_callback` at 2,420 where it
  was 3,756, `create_pipeline` at 12,444 where it was 13,148 and
  `destroy_pipeline` at 1,480 where it was 1,484. The other two edited ones
  are inlined at both commits. Nine are new there: the seven with the moved
  runs, `add_and_link_broker_sink`, which the base's compiler had inlined
  into `create_pipeline`, and the static initialiser. With `__LINE__`
  fixed, no function that nobody edited differs in an object, optimised or
  not, on either architecture. In the linked `hstream-cli` on x86-64 the
  entries that
  differ are those and no others; its code is 816 bytes larger, 8,048,770
  where it was 8,047,954, and the file 960. On the Jetson the code is 960
  bytes larger and the file 1,368, and the linker also writes 35 functions
  of unchanged objects differently, by address alone: calls through its
  linkage table, slots of the offset table that stand eight bytes further
  for the one new exported symbol, the low bits of addresses, and its stub
  for the Cortex-A53's erratum 843419, which follows where an `adrp` lands
  and which six functions have only at the base and five only at the head.
  Those tables are of builds with `__LINE__` fixed. As shipped, five more
  functions of `deepstream_app.o` differ, each only by the immediate of a
  line number that one of its messages prints, with its size unchanged: four
  pad probes, which run once a buffer, `analytics_done_buf_prob` (187 bytes
  on x86-64, 216 on the Jetson), `gie_processing_done_buf_prob` (1,769 and
  1,612), `gie_primary_processing_done_buf_prob` (499 and 448) and
  `no_primary_detection_snapshot_buf_prob` (418 and 428), and
  `create_processing_instance` (2,181 and 2,192). So as shipped 44 of the
  base's 54 functions are the same on x86-64 and 37 of 45 on the Jetson, and
  the edited ones measure: `bus_callback` 2,715 bytes where it was 4,269 on
  x86-64 and 2,420 where it was 3,756 on the Jetson, `create_pipeline`
  12,730 where it was 13,534 and 13,380 where it was 14,080,
  `destroy_pipeline` 1,489 where it was 1,504 and 1,548 where it was 1,552.
  The shipped `hstream-cli` has 752 bytes more code on x86-64, 8,068,130
  where it had 8,067,378, in a file 952 bytes larger; on the Jetson 904
  more, in a file 1,360 larger. The shipped figures and the three
  comparisons made again, without optimisation, line-fixed and as shipped,
  are of the commits that hold master `731ce30ce`, on both architectures;
  the first two give the counts above.
- *What a hook costs.* None of the eight is on a buffer's path: no pad
  probe and no element's function calls one. Seven run once for a pipeline.
  `element_message` runs in the bus handler, for an element message that
  the application's own handler did not take: there the head loads the
  table's pointer, tests it and the member, and calls through it, before
  the three calls into the SDK that the base made at the same place.
  A run of the reference command cut to ten seconds posts 31 element
  messages on all the buses of its bins at base and head alike, among 3,263
  messages, and the handler reaches the hook's place 8 times: the hook is
  asked a handful of times in a run, not once a frame. The reference run
  is the measure.
- *Tests.* The CUDA suite on the RTX 4090's host, whole, seven times as the
  work went up to `299443ea3`, beside other units' builds. At `363f37d73`
  434 pass, 8 are skipped and none fails, the three new tests among the
  passes. At the old base 428 passed, 1 failed and 8 were skipped; at the
  code's first commit 428, 3 and 8; with the next case of a test 429, 2 and
  8; at the merge 431, 2 and 8; at `563904799` 433, 1 and 8; at `299443ea3`
  432, 2 and 8. Of the merge's two, `application_residue_test` failed for
  the list of the files measured together, which the next commit completes.
  The other failures are eight tests: `process_diagnostics_test` in two
  runs; `hstream_ui_test`, in one case at the code's first commit and in
  another at the merge; `stitching_workflow_test` and
  `runtime_worker_test`; `workflow_controller_test` and
  `process_guard_deadline_test`; `scoreboard_selector_test`; and
  `workflow_dispatch_test`. Each is the same program at base and head by
  its hash. Alone, seven of them pass at both commits every time they were
  run; `process_diagnostics_test` fails six times of fourteen at the base
  and three times of fourteen at the head. `b65141e84` changes one test's
  source and its link: the unit's three tests and
  `pipeline_graceful_stop_test` pass there on the RTX 4090's host and
  natively on the Jetson, and
  `deepstream_sample_features_test` 200 times in a row.
  `clip_length_test`, the manual GPU test of which frames a bounded run
  publishes, passes at base and head on the RTX 4090, and its ten cases
  print the same lines at both.
  NVIDIA's seven manual tests that reach the code were built at base and
  head: the programs of six are the same bytes, and the seventh,
  `configurator_scoreboard_uri_test`, does not link at either, with the
  same message.
  Under ROCm, at `363f37d73` and again at `b65141e84`, 374 pass, 68 are
  skipped, the three new tests among them, and none fails, and the target
  kinds hold in both configurations: a ROCm build has 1,036 of the rules
  at `e993b64b9` and at `363f37d73` alike, and leaves out six more at the
  second as NVIDIA's, which are the three tests, two rules of CUDA
  dependencies and the stand-in library; a CUDA build has those six more,
  1,187 rules where it had 1,181. The ROCm checks of the two bases,
  `e993b64b9` and `ce96e5e68`, were made once more in one job with their
  heads', and give the same counts. Every
  output of the ROCm build at `b65141e84` is the same bytes as at
  `299443ea3`.
- *The reference run*, RTX 4090, three runs a side back to back. Standard
  profile: 77.312 fps at the base and 77.253 at the head, with 7,216 MiB of
  device memory at both. Low profile: 68.746 and 68.751, with 5,007 MiB at
  both. Every run delivers 3,597 pairs. With base and head launched in
  turn, three rounds, the head less the base is +0.007, +0.001 and +0.028
  fps in the standard profile and -0.240, +0.739 and -0.493 in the low one.
  The device's peak reading is 5,007 MiB in each of the six low runs, and
  7,347 or 7,738 MiB in the standard ones, each value at both sides: other
  jobs use the GPU beside a run.
- *Start-up*, from the `HSTREAM_TIMING scope=startup` records, as paired
  differences in turn. In the 18 pairs of the reference runs in turn up to
  `ce96e5e68` and `d0a1cdbdd`, a base's run and a head's one after the
  other with the base first in 12, the head less the base: `process`, from
  the kernel's start of the process to the first stage, which is where the
  registration's one store is, is longer at the head in 10 of 18, median
  +3.4 ms; `pipeline`, in which `create_pipeline` asks four of the hooks,
  in 15 of 18, median +15.5 ms; the steps' sum in 11 of 18, median +101 ms,
  from -3,484 to +1,372, the large ones in `stitching` and `configuration`,
  which this unit does not touch. In those runs each program stood in its
  own clone. So at `ce96e5e68` and `d0a1cdbdd` the two programs were
  launched from one place as well, the program file swapped for each
  launch, so that the path, the runfiles, every plugin and every library
  are the same files for both, beside the same two programs in their
  clones: 60 rounds of four launches of the reference command cut to one
  second, the order moving every round, in three holds of the device.
  `pipeline`, head less base, from one place: longer in 30 rounds and
  shorter in 29, median +0.2 ms, with a 95% interval of the median from
  -8.0 to +5.1; in the clones 32 and 28, +1.8 ms, from -5.9 to +10.6. In the
  20 rounds of the one hold with nothing else on the host: from one place
  7 and 13, -11.1 ms, from -23.0 to +1.9; in the clones 14 and 6, +18.3 ms,
  from +0.3 to +22.7. Where a difference shows it has the sign of the
  reference runs in the clones and the other sign from one place: the
  `pipeline` step goes with the place a program stands in, not with the
  program. `process` from one place: +2.3 ms, 34 longer and 25 shorter. In
  the session recordings, 58 a side, the head's `pipeline` median is the
  lower one in each of the five sessions.
- *Sessions*, with the session comparison of
  https://github.com/cjolivier01/HockeyMONStream/pull/722 at its commit
  `0717213b7`, which was in review. Once that tool is on master the
  sessions are recorded once more with it, master at this unit's merge
  against the commit before it, as a check after the merge. No session
  runs a sample feature: they show that the product's own paths are as
  they were with the hooks in place. On the RTX 4090, the five whose graph
  or bus handling the hooks stand in, a
  session's base and head recorded one after the other, after a first
  launch of each side in new scratch that is not counted: `bounded-run`,
  `keys` and `seek`, ten recordings a side, are equal, 20 of 20 each;
  `source-error`, eight a side, 16 of 16, each ending with status 13 and
  826 pictures. Of `archive`'s first ten a side, the head's ten are equal
  to each other and to nine of the base's; the base's seventh differs from
  the base's own nine: its `HSTREAM_ARCHIVE_BITRATE` record, which a
  streaming thread of the sink bin prints, comes after `Pipeline running`,
  and it prints no progress record. A second ten a side are equal, 20 of
  20. The two first launches print the same lines once the plugin
  scanner's process number and time are replaced. What the tool reads as
  any value was read in the raw output: 300 pairs and 300 pictures in the
  60 bounded runs, a horizon of 5 s in the 59 of them that print a progress
  record, and in `keys` 6 to 7 pictures between the last progress record
  and the end that `q` makes, at base and head. The whole output of every
  recording was compared too: the lines only one side prints are `**PERF:`
  progress lines and, once, a GStreamer complaint the tool's page knows to
  come and go.
- *The features, base beside head*, on the RTX 4090: ten configurations
  launched with no game, as the sample runs one, each at the base and at
  the head, the ones that run twice a side; the application's whole
  output, its status, the files it left and its own graph dumps. A message
  converter, the same switched off, a broker's sink and a consumer: status
  134 at both, the abort while the configuration is parsed, with the same
  lines. Two key-file configurations: status 3 at both, the same six
  lines. `nvmultiurisrcbin` with its REST port off, and with a port and a
  client that asks it for a stream: it idles to the time limit at both,
  with the same lines. An RTSP source with smart record, from a stand-in
  camera: status 139 at both, the fault, with the same lines. No feature:
  the SDK's sample stream played to its end, status 0 at both; three of its
  lines, which different threads print, change places from one launch to
  the next of one build. By elements and links the graphs are the same in
  the 13 comparisons whose launches left dumps, base against head and a
  side against itself; the launches of the other 12, the four that abort
  and the key-file ones, leave none. A broker that is there could not
  change those launches, which end before a broker is asked for. The
  launches that do reach a broker's sink and the source's nine values came
  with the first round of review and are above.
- *The Jetson.* The build and the comparison by symbol are above. The
  three new tests and `pipeline_graceful_stop_test` pass there. Three sessions,
  three recordings a side, after a first launch of each side in new scratch
  that is not counted: `bounded-run` and `keys` are equal, six of six
  each, and so are eight more of `keys` a side; `source-error` ends with
  status 13 in the six, and one recording of the base and one of the head
  draw 824 pictures where the other four draw 825. In those six one line
  separates the sides: `**PERF:  0.00 (0.00)` is in the base's three and
  in none of the head's. The application prints it when the first tick of
  its five-second progress timer finds no picture counted yet, and in the
  Jetson's `source-error` recordings it is there exactly where the
  cropper's first line of output comes less than 0.45 s before the
  tick's: a few hundred milliseconds of the start-up move a launch across
  that. The start-up's `video` step took 2,573, 2,450 and 2,431 ms in the
  base's three, which were recorded first, and 2,329, 2,037 and 2,014 ms
  in the head's, less at every launch in the order they were made.
  Recorded again with the sides in turn, twelve recordings in two holds of
  the Jetson, the base first in each round of one hold and the head first
  in the other, each ending with status 13 and 823 to 826 pictures: the
  first launch of a hold has the line and the longest step, 3,403 ms at
  the base and 3,485 ms at the head, the other ten have no such line, and
  the step's median is 2,324 ms in the base's six and 2,280 ms in the
  head's. The line and the step follow the order of the launches, not the
  side. The two launches in new scratch that are not counted print the
  same lines once the plugin scanner's process number and time are
  replaced. One line of the Jetson's decoder,
  `VideoErrorInfo_OutputBufferUnavailable`, comes where `q` stops it in
  one of eleven `keys` recordings of the base and two of eleven of the
  head. No reference run and no 4K archive were made on the Jetson. At
  the commits that hold master `731ce30ce` the application was built there
  again at base and head for the comparison by symbol, and the unit's five
  tests of the suite and `pipeline_graceful_stop_test` pass; the hash table
  and the sessions were not made again.
- *Single edits.* The 268 above: of the 264 that build, 244 fail a test of
  the repository and 20 leave the program's behaviour as it was, each
  named by its line. Of the 34 by hand, 33 fail and one is named.

Not done here: no AMD side is written, and nothing an AMD build compiles
changes. [Unit 22](#the-order) links the application without NVIDIA's side
and refuses by name what the empty path would pass over in silence: an
enabled `message-converter` group, a `message-consumer` group and
`use-nvmultiurisrcbin`. The four ways the features end today, above, are as
they were at the base: the unit moves the code and repairs none of them.

### Unit 14: the browser session

Built. It is the fourth of the eleven cuts. Files: `BrowserSession.h`, new,
beside `PipelineApp.cpp` in `src/apps/hstream-cli`; `PipelineApp.cpp` and
`PipelineApp.h`; `WebPreviewSession.h` and `WebPreviewSession.cpp`, which
are NVIDIA's session; `PipelineSeekAdmissionTest.cpp`, which makes NVIDIA's
session itself; and three tests with their targets,
`BrowserSessionHeaderTest.cpp`, `BrowserSessionTest.cpp` and
`BrowserSessionApplicationTest.cpp`.

The counts in this section are the unit's as it was built. The seam has since
gained two methods, `BeginProcessPause` and `FinishProcessPause`, which
`pause_web_preview_transport` calls around a process pause's change of the
pipelines' state: 24 methods and 49 calls. The stand-ins of the header test
and of the application test define them, and the application test holds what
a process pause asks of a session and in which order.

**The seam** is one header, `BrowserSession.h`: the abstract class
`hm::preview::BrowserSession`, with 22 methods and a virtual destructor, and
one function that makes a session, `hm::preview::PrepareBrowserSession`. It
includes GStreamer, yaml-cpp, abseil's status and five headers of the
repository that a ROCm build compiles (`PreviewRouteOwner.h`,
`PreviewTransportFrames.h`, `RotationFrameFence.h`, `RinkMiniMapOptions.h`
and `PreviewOverlayRuntime.h`), and names nothing of NVIDIA's.

The application holds the session as
`std::unique_ptr<hm::preview::BrowserSession>` where it held a
`std::unique_ptr<hm::preview::WebPreviewSession>`, and `prepare_web_preview`
asks the factory where it asked the class's static `Prepare`. In the
application's own files that is one name in `PipelineApp.cpp`, at `:2131`,
and three places in `PipelineApp.h`: the member's type and one `#include` in
place of another. The 47 calls, the 38 tests of the pointer and the two
`reset()` are the text they were.

NVIDIA's side is the class that was the session. `WebPreviewSession` derives
from the interface and is `final`; its 22 methods and its destructor say
`override`; no statement of the class changed. Its static `Prepare` stays,
and NVIDIA's factory is one statement at the end of `WebPreviewSession.cpp`
that hands `Prepare` its five arguments. The class is `final` because it
calls three of the 22 on itself (`available`, `selection` and
`RetireCallbacks`): a final class's calls on itself stay calls of that
class. `PausedProgramFrame` has no default argument in the interface: a
virtual function's default is taken from the type the call names, and the
application's one call gives the argument. The class's own default, which no
caller was left to use, went in `e748bbcba`, and no object changed by it:
the measure's last part has the comparison.

The 22, by what the application asks, with the lines of `PipelineApp.cpp`
that ask, as they stand at the unit's merge of master. The lines are held to
the file by a script that finds each place the member is named; the thread
is read from the code by hand, and the count under the debugger, below,
bears it out for the 10 methods a run entered:

| Method | What the application asks | Where it asks | Thread, and how often |
| --- | --- | --- | --- |
| `ConfigureRinkMiniMap(map, options, reason)` | To draw the rink's map, or to report why there is none | `prepare_web_preview:2157` | The thread that builds the graph: the main thread, or a seek's worker when a browser's seek rebuilds the whole graph. Once a graph |
| `Attach(reconcile_overlays)` | To install its routes in the graph that now stands and to start signaling | `createPipelines:2099`, `recreate_pipeline_impl:10243` | The same. Once a graph |
| `Stop()` | To retire signaling and close its routes before the graph is taken down | `createPipelines:1861` and `createMainLoop:3101`, the launch's and the stage's cleanup; `stopPipeline:3315`; `recreate_pipeline_impl:10057` | The main thread, or the thread that rebuilds. Once a graph's end |
| `selection()` | The channel that is selected, to keep it across a rebuild and to reconcile overlays | `seek_runtime_impl:7495`, `apply_preview_overlay_state:7998`, `recreate_pipeline_impl:10056` | Main context, or a seek's worker. Once a seek, a rebuild or an overlay selection |
| `identity()` | The run, stage and topology it answers under | 13 places: `web_rotation_block_reason:2171`; `publish_web_preview_capability:2299`, `:2300`, `:2316`, `:2325`, `:2330`, `:2335`; `handle_runtime_command_line:6898`, `:6971`, `:7024`, `:7063`, `:7108`; `handle_element_message:8871` | Main context. Once a command, a published topology or a phase of the scoreboard's selector |
| `available()` | Whether a route is open | `web_rotation_block_reason:2171`, `handle_runtime_command_line:6898` | Main context. Once a command |
| `operation()` | The number of the route operation in force | `initialize_web_rotation_controls:2231`, `publish_web_preview_capability:2320` | Main context. Once a rotation command or a published topology |
| `MutationBlockReason()` | Why a mutation may not run now | `web_rotation_block_reason:2184`; `handle_runtime_command_line:6903`, `:6982`, `:7035`, `:7074` | Main context. Once a command |
| `Capability(overlays, seek)` | The capability record's text | `publish_web_preview_capability:2314` | Main context. Once a published topology |
| `SetPlayerDrawingLayers(layers)` | To draw those layers | `publish_web_preview_capability:2324`, `apply_player_drawing_layers:8154` | Main context, or the thread that rebuilds. Once a drawing selection or a graph |
| `SetOverlays(selection, generation)` | To draw that selection | `apply_preview_overlay_state:8065` | Main context, or a seek's worker when a route is opened there. Once an overlay selection or an opened route |
| `RefreshOverlayStatus(session)` | To publish the overlays' status again once the answer to an overlay query is out, under the identity the query named. A query of another identity than the session's was answered as stale, and the session replays nothing for it | `handle_runtime_command_line:6911` | Main context. Once an overlay query, while a session is held and no graph is being rebuilt |
| `Command(request)` | The reply to a route request | `handle_runtime_command_line:6923` | Main context. Once a request |
| `RearmRotation(fence)` | To admit only frames of a rotation from here on | `apply_web_rotation_controls:2295` | Main context. Once a rotation command that changes an angle |
| `PausedProgramFrame(sequence)` | To hold the selected route's packets for a pause, and the picture a browser named | `publish_paused_layout_frame:9961` | Main context. Once a pause or a presented-frame command |
| `BeginSourceSeek()` | The first of a source seek's four steps | `seek_runtime_impl:7712` | Main context. Once a seek |
| `RetireCallbacks()` | To retire signaling before a seek that rebuilds the whole graph | `seek_runtime_impl:7716` | Main context. Once such a seek |
| `source_seek_pending()` | Which of the two seeks is under way | `runtime_seek_recreation_worker:10672` | A seek's worker. Once a seek |
| `OwnsSourceBridge(pad)` | Whether a source's pad feeds the session itself | `seek_runtime_sources:10453` | A seek's worker. Once a source pad of a seek |
| `DetachSeekSources()` | The second step | `seek_runtime_sources:10503` | A seek's worker. Once a seek |
| `AttachSeekSources(identity)` | The third step, with the new topology's identity | `seek_runtime_sources:10642` | A seek's worker. Once a seek |
| `ResumeSourceSeek()` | The fourth step | `complete_runtime_seek_recreation:10728` | Main context, after the worker has ended. Once a seek |

`PrepareBrowserSession(app, resolved, identity, retained_selection,
game_dir)` is asked at `prepare_web_preview:2131`, before the graph is
built, once a graph: at the launch and in every rebuild of the whole graph.
It takes what `Prepare` took: the application's graph, the configuration the
configurator resolved, the run with the stage and the next topology, the
channel a rebuilt graph opens on and the game's directory. An error is the
launch's own status.

**No call is on a path that runs for a frame.** 18 functions of
`PipelineApp.cpp` hold the 47 calls: the start, the stop, a rebuild, the
seek and the handlers of commands and of one bus message. Three more name
the member and call nothing: `perf_cb`, once a measurement interval,
`configure_preview_overlay_producers`, once a graph, and
`runtime_seek_is_local_render_only`, once a seek command or capability. The
application's functions that run for every batch or output buffer
(`all_bbox_generated`, `overlay_graphics`, `observe_processed_output` and
`record_timed_run_progress`) do not name it. What the session does for every
frame, which is to admit it, paint it and hand it to the encoder, is inside
NVIDIA's class and its target and crosses no call of the interface. So the
calls through the table that this unit adds on the frame path are none.
Counted under a debugger on the RTX 4090 at the head `81a75af65`, and at the
head alone, the reference run's 3,597 pairs with the browser's session and a
browser attached, for which 1,391 frames were encoded, enter the 22 methods
18 times in all, 10 of them at least once: `identity` 6, `Stop` 4, `Attach`
1, `Capability` 1, `ConfigureRinkMiniMap` 1, `RetireCallbacks` 1,
`SetOverlays` 1, `SetPlayerDrawingLayers` 1, `operation` 1, `selection` 1.
Each of the 10 is entered on one thread. The count is of entries, whoever
calls: the run has no seek, so `RetireCallbacks` is entered from the class's
own `Stop`, not from the application.

A call through the table costs a load of the object's table pointer, a load
of the slot and an indirect call. For 18 of the 22 methods that stands where
a direct call stood. Four were defined in the class and could be compiled in
line: `identity`, `operation`, `available` and `source_seek_pending`, which
18 of the 47 calls name. A seek that replaces the sources asks six methods
once (`selection`, `BeginSourceSeek`, `source_seek_pending`,
`DetachSeekSources`, `AttachSeekSources` and `ResumeSourceSeek`) and
`OwnsSourceBridge` once a source pad, before the new topology is published;
a command asks two to four.

**Where the plan was wrong.** The table under [the order](#the-order), the
list of the seams' interfaces and the paragraph about what unit 22 needs are
kept as the plan had them. Of this unit they say two things that are not so,
and one that is.

- *The count is right.* `PipelineApp.cpp` names the member in 88 places: 47
  calls to 22 methods, 38 tests of the pointer, two `reset()` and one
  assignment, which holds the one use of the static `Prepare`. No other of
  the four shared files names the session.
- *"No CUDA type is left in `PipelineApp.h`"* (row 14). The session's chain
  is gone: `PipelineApp.h` included `WebPreviewSession.h`, which includes
  `WebPreviewTarget.h`, which includes `PreviewGpuSurface.h`, whose
  `OwnedSurfaceView` holds a `cudaStream_t`. The header's own `#include
  <cuda_runtime_api.h>` was not this unit's: unit 12 took it out with the
  device's identity, and with both units the header names CUDA nowhere. One
  thing is left that this unit does not own, and it stays: through
  `configurator.h` the header includes `common/Surface.h` and
  `common/Status.h`, which take CUDA's headers in an NVIDIA build and HIP's
  in a ROCm build. Those are the portable headers.
- *"A factory in place of the static `Prepare`"* (item 5 of the seams'
  interfaces). The application asks the factory in place of `Prepare`. The
  static function is still NVIDIA's class's, and NVIDIA's factory calls it:
  the unit moves no code, and a second way to make NVIDIA's session would be
  a second copy.

**State and lifetime.** The seam holds no state of its own. The member
`web_preview_` is where it was in the application's object, with the size it
had. The session is made by `prepare_web_preview` before the graph is built;
attached once the graph stands; stopped before the graph is taken down, in
four places; and destroyed after the pipeline is gone, by the two
`web_preview_.reset()` at `:1864` and `:10094` or with the application's
object. Those lines did not change, so the order did not. What changed is
how the session is destroyed: through the interface's virtual destructor,
where the application's file named the class's destructor and `operator
delete` with the class's size. `Stop` retires signaling and the status
timer, closes each route's gates, deselects the target and prints
`HSTREAM_PREVIEW_TRANSPORT`; the destructor drops the routes, signaling and
the target and clears the sink's two fields. A second `Stop` returns at
once, by a mark the session keeps: `stopPipeline` and the stage's cleanup
both ask.

**Layout.** The application's class is 18,824 bytes with 170 data members on
x86-64 before and after, and 18,848 with 170 on the Jetson: their offsets
and sizes are the same in order, and the class's text as `pahole` prints it
differs in one place, the type of `web_preview_`, 8 bytes at offset 960 on
x86-64 and at 960 on the Jetson. NVIDIA's session's class gains the table's
pointer as its first 8 bytes: it is 504 bytes at the base and 512 at the
head on x86-64, 504 and 512 on the Jetson, and each of its members lies 8
bytes further on. One session is made for a graph.

**NVIDIA's side is a source, not a library.** `WebPreviewSession.cpp` is
among the sources the NVIDIA application compiles from its directory, and it
is where NVIDIA's factory stands; no ROCm target names it. The build file
gains the tests' three targets and nothing else, and no existing target
gains a dependency. The command line of each compile action that both
commits have is the same, by its defines, the order of its include
directories and every other option: 2,530 actions under the CUDA
configuration on x86-64, 2,528 natively on the Jetson and 2,186 under ROCm.
The head has 6 more on x86-64 and on the Jetson, the three tests' own, and 2
more under ROCm, the header's test's.

**Whose text.** No code moved. `BrowserSession.h` is new text of this
repository: 22 declarations that are, by their tokens, the declarations
`WebPreviewSession.h` has, and a factory's declaration that is `Prepare`'s
with the interface's name. The residue script's row for it: 93 lines. 8 are
in the file of the pinned commit the script takes as its closest and 7
elsewhere in 9.2: the header's `#include` lines and its `#pragma once`,
which are any header's once a string is emptied. 0 are in an earlier release
only. 39 are of the header's first commit, its declarations, and 2 are
counted as later commits': two parameters of the factory, which
`WebPreviewSession.h` held before. `WebPreviewSession.h` and `.cpp` are this
repository's files and carry no notice. `PipelineApp.cpp`, which is built on
the sample's `deepstream_app_main.c`, changes in one name of this
repository's own. Its row of the residue script is the row it had (516 lines
in its base, 817 elsewhere in 9.2, 24 in an earlier release only, 12 of its
first commit and 8,636 of later commits), and so is its row of the
provenance report: the report made again at the head is, byte for byte, the
report made at the base and the one that is committed.

**The tests.** Three targets of `src/apps/hstream-cli` in the ordinary
suite. None needs a GPU, a pipeline or recordings, which is said of what a
trace shows and no more. The two NVIDIA-only ones start GStreamer. With
GStreamer's registry as the account has it, which is how `bazel test` runs a
test, neither starts a plugin scanner or names an NVIDIA device file, and
every name either writes is under its own temporary directory (508 for the
application's test, 0 for NVIDIA's side's). Where there is no registry yet,
each starts one plugin scanner, which on a host with the device opens
`/dev/nvidia0` 324 times and `/dev/nvidiactl` 187 times and opens 2 files of
NVIDIA's compute cache under the account's home for writing;
`pipeline_seek_admission_test`, which was there before the unit, does the
same. Until `e56155088` this unit's own jobs gave their tests a cache
directory of their own, so each of those jobs built a registry.

- `browser_session_header_test`, for both backends, compiles a source that
  includes `BrowserSession.h` first. It does not compile if a CUDA header's
  include guard is defined after that include, if the class is not abstract,
  if its destructor is not virtual, if a class that overrides the 22 methods
  is still abstract, or if the factory has another signature. It runs one
  check: an object destroyed through the interface is the derived object.
- `browser_session_test`, NVIDIA-only, is NVIDIA's side. The session's
  target is built on two stand-in elements under the factory names it asks
  for, as `web_preview_target_reset_test` builds it, and nothing is started.
  Through the factory it holds six of `Prepare`'s nine refusals as `Prepare`
  gives them, in its order: a configuration without the preview's settings;
  a run that is none and a topology of zero; the sinks' two (a graph without
  a WEBRTC sink, a sink without a port and a tiled graph; two sinks, another
  source's sink and a sink behind the demux); a capture plan that does not
  read; and an encoder without a property the target asks for, which is what
  the Jetson's encoder gets; and that a refused launch leaves the sink
  without an endpoint. The last two came with `e56155088`. The other three
  have no cause a caller can make: the preview's own elements not
  registering, and the target turning down its frame admission or its first
  drain. Then, for a session that is made: that it is NVIDIA's class; that
  the sink was given the target's bin and endpoint; the identity; the
  channel a rebuilt graph opens on, and the configured one where none was
  retained; what the session answers through the interface before a graph
  stands; that `Stop` prints the transport's record once; and that
  destroying the session through the interface clears the sink's two fields.
  It does not compile if NVIDIA's class does not derive from the interface
  or is not `final`.
- `browser_session_application_test`, NVIDIA-only, is the application with
  another side of the seam: the test defines the factory itself, and its
  session is a stand-in that writes down what it is asked. The application's
  test library holds NVIDIA's factory too, in an object nothing else of the
  test needs; the test's definition is the program's own, and its first
  check fails if it was not the one called. It holds what the application
  hands the factory (its graph, the configuration its configurator resolved,
  the run with the stage and the next topology, the channel it retained, the
  game's directory, and an empty one where the launch names no game or its
  list of games has no first name); that a refusal of the factory's is the
  launch's own status and leaves no session; that a second session replaces
  the first, which is destroyed and asked nothing; when the rink map is
  configured, and with what; that a launch which fails after the session was
  made stops the session and then destroys it; that the capability is the
  session's answer, published under the session's identity and for no other
  topology or stage; what a Program graph's capability publishes beside it,
  which is the drawing layers the session is given and the states of the
  drawing, the camera's controls and the scoreboard under the session's
  identity; what a route request, an overlay selection, a blocked selection,
  an overlay query and a drawing selection ask of the session; that a
  request for the camera's controls, the scoreboard, the drawing or a seek
  is refused as stale without a session and for an identity that is the
  application's stage and topology and not the session's; a drawing request
  that the session blocks, and one it takes; that the unfenced overlay
  command is refused where a session is held; what the application answers a
  rotation's two hooks with, whether a request may run and that none is
  applied without the session and one graph; that the overlay's producer is
  looked for where a session, a Program window or a Stitched window is
  there; when a seek may run, and that it asks the session for the selected
  channel; that the scoreboard selector's phase is published under the
  session's identity; and that a paused picture a browser names is asked of
  the session by its sequence. The cases from the Program graph's capability
  on came with `c5b40c249`, after the sweep's first batch: they are for
  lines that no test reached and that a case without a graph can. Eight more
  came with `e56155088`, after the pull request was opened, 22 in all: what
  the application answers where no session is held (an overlay selection, an
  overlay query, a route request, the drawing's layers, a paused picture and
  a pipeline's stop); that stopping a pipeline stops the session; that an
  overlay state for the producers alone sets no overlays, and that a paused
  picture nobody named is asked for without a sequence; that during a
  reconstruction, and under a session that is not available, an overlay
  request is answered as unavailable and nothing is set; that a request of
  the session's identity is stale at another stage; that a camera change and
  a scoreboard change ask the session whether they may run, the scoreboard's
  on a stand-in for the cropper, whose position an allowed change sets; that
  a local seek without a session goes on to the graph; and that the refresh
  an overlay query asks for comes after its answer and under the query's own
  identity, for a query of another identity than the session's too. It does
  not compile if `PipelineApp.h` defines NVIDIA's session class, the
  preview's target or the surface view that carries the CUDA stream: each is
  declared there by name only, and the check tells a declared class from a
  defined one.

`pipeline_seek_admission_test`, which was there, makes NVIDIA's session
through the class's private constructor. It includes `WebPreviewSession.h`
itself now and keeps the typed pointer it sets the routes through.

No graph is built by any of them. What the application asks of a session
around a graph, which is to attach it, a seek's four steps and a rotation
that is applied, takes a pipeline on the GPU: the browser sessions of the
session comparison and the teardown runs below run the attaching, the stop
and a seek.

**What the tests hold: the sweep.** The single edits were listed before any
was run, on December 26 at 10:23 PST, at the commit `1d13f8683`, in two
lists. The first was made by the script that made unit 11's list, with the
kinds of edit that section names, in three parts: the statement of
`PipelineApp.cpp` that makes the session and NVIDIA's factory, with integers
and characters changed too; the 72 other lines of `PipelineApp.cpp` that
name the session; and what NVIDIA's side's test reaches of
`WebPreviewSession.cpp` on its stand-ins, which is the constructor,
`Prepare`, `Stop` and the destructor. That is 379 mutants. The script's
kinds edit no argument of a call, no value of a function's last `return`, no
include and no keyword of a declaration, and the unit's own lines are a
forwarding `return`, one call's arguments, three includes and a class's
head: the script makes no mutant of NVIDIA's factory. So a second list of 15
was made by hand in the same minute, each with what was expected to fail it
written beside it: the factory's and the application's arguments exchanged,
emptied and changed; a factory that never asks `Prepare`, and one that stops
the session it made; NVIDIA's header included by the application's again; a
CUDA header in the interface's; a destructor that is not virtual; a class
that is not `final`; a twenty-third method. Each mutant was built and run on
`ripper`. The tests it ran are on stand-ins, and none plays a graph. That
host has an NVIDIA device, which a test's plugin scanner opens when it has a
registry to build; the first run's container left the device's files
reachable, and whether a scanner ran there was not recorded. The script's
list ran against 5 tests: `browser_session_test`,
`browser_session_application_test` and the three tests of the application
that were there (`pipeline_seek_admission_test`,
`pipeline_tone_controls_test`, `pipeline_scoreboard_corners_test`). The
header's test is not among them, since it compiles neither of the two files
that list edits; the list by hand, which edits the header too, ran against
those and the header's test, 6 in all. "Passes every test" below is of those
tests. The first test that fails ends a mutant; four mutants ran at a time,
each test under a time limit of 300 s and a memory cap of 4 GB, in a
container that can write below the sweep's own directory alone, the unedited
tree first in the same way.

| | The statement that makes the session | The other lines that name it | NVIDIA's session's own | By hand |
| --- | --- | --- | --- | --- |
| Mutants | 7 | 208 | 164 | 15 |
| Do not build | 0 | 7 | 0 | 5 |
| Fail a test | 7 | 106 | 89 | 9 |
| Pass every test, with the bytes of the unedited build | 0 | 0 | 0 | 0 |
| Pass every test in the first run | 0 | 95 | 75 | 1 |
| Still pass every test after the second run | 0 | 69 | 71 | 1, and 5 of the second list's 7 |

The script's list ran at two commits. Its first 70 mutants ran at
`1d13f8683`: 21 failed a test or did not build, and 49 passed every test, on
lines the tests did not reach. Cases without a graph were then written for
such lines, which is `c5b40c249`; they were not all that such a case can
reach, as the second run below shows. The 49 ran once more at that commit,
where 26 of them fail a test and 23 still pass, and the other 309 ran there
for the first time. So 21 results are of `1d13f8683`, each of a mutant that
fails a test or does not build there, and 358 are of `c5b40c249`, which adds
cases and changes no other. The runner takes its lock in turns, and a mutant
that passed every test in one turn ran again in the next: 163 ran more than
once at one commit, each time with the same outcome. In all 202 of the 379
fail a test, 7 do not build and 170 pass every test. None of them has the
bytes of the unedited build, and none ended in an error or ran out of its
time. Of the list by hand 9 fail a test, 5 do not build and 1 passes every
test, as was written beside it beforehand: the game's directory, below. Four
of the 5 stop at the assertion or the stand-in made for them. The fifth, a
CUDA header named in the interface's header, stops earlier than the header's
test's `#error`: that test's target has no CUDA include path, so the header
is not found. No edit reaches the `#error`, which is for a target that has
such a path. One of the 9 first ended the application's test by an exception
no case caught; `6089818af` made that a failed expectation, and the edit ran
again there. A mutant that fails is one that some test tells from the code.
One that passes every test is told from the unedited build by the bytes of
the application's test library, which holds the objects of both sources and
which the tests load.

The second run. After the pull request was opened the tests gained cases,
which is `e56155088`, and the 170 mutants that had passed every test ran
once more at that commit, this time with no GPU's device file in the
container: 30 fail a test now, 26 in the application's file and 4 in
NVIDIA's session's, and 140 still pass. So of the script's 379, 232 fail a
test, 7 do not build and 140 pass every test, each result of `1d13f8683`, of
`c5b40c249` or of `e56155088`, where each later commit adds cases and
changes no other. A second list by hand ran at the same commit: 7 edits of
kinds the script does not make, a return value, an argument and the order of
two statements. 2 fail the new cases: an overlay query's refresh under the
session's own identity where the query's is due, and the refresh before the
query's answer. The other 5 pass every test and are named below. The sources
the lists edit and the headers they read are at `e56155088` the blobs the
lists were made of; the commit after it changes one of those headers in a
comment and another in a default argument, and no object, as the measure's
last part shows.

At the second merge 18 edits ran once more, in the review's check of those
two commits: at `b703c1317`, whose sources are the second merge's, on
`monster`, contained and with no GPU reachable, against the script's 5
tests. 17 fail a test: 13 of the 30 that the second run made fail; the two
edits of an overlay query's refresh that the second list by hand has, each
at the expectation written for it; and two more, each of which changes only
the status code of one of the two refusals the tests newly give. 1 passes
every test: the comparison of the two identities taken out of NVIDIA's
`RefreshOverlayStatus`, which is named under "What no check holds".

**What no check holds.** The sweep's mutants that still pass every test, by
the lines they edit, as the two files stand at the branch's head; the text
of each of these lines is the text it had before the unit, which changed the
type of the pointer they name. Each entry says what the lines are and what
it would take to tell a mutant there from the code.

In the application's file, 69 on 33 lines:

- *The start and the stop of a graph* (8 mutants; `:1860`, `:2097` to
  `:2098`, `:3098` to `:3101`). The test of the pointer in the cleanup that
  `createPipelines` leaves for a launch that fails part-way, `Attach` once
  the graph stands, and `Stop` in the main loop's cleanup. `Attach` and the
  main loop take a pipeline that is being built or stands, and every
  recording and every teardown with the browser's session goes through them
  at both sides. The first is the cleanup of a launch that fails where no
  session is held: a case could reach it without a graph, and none does.
- *The rotation's transaction and record* (8; `:2222`, `:2231`, `:2316` to
  `:2320`, `:2335`). The transaction that the capability makes for a
  rotation, the operation that its callback asks the session for, and the
  fields of its record, `HSTREAM_WEB_ROTATION_CONTROLS`. The transaction is
  made, and the record printed, only where the stage has a stitcher's
  element: in the capability's case, which has no graph, neither is, and the
  case reads the records of the drawing, the camera controls and the
  scoreboard. To read the rotation's a case would need a stand-in for the
  stitcher's element, as the scoreboard's case has one for the cropper, and
  none has one. One more is a field of the scoreboard's request that its
  record does not hold. Each recording of `browser-preview` holds the
  rotation's record, equal at both sides; a rotation asks the callback in
  none.
- *The progress record* (7; `:5068`). `perf_cb` prints `HSTREAM_PROGRESS`
  for a desktop or a browser's session once a measurement interval of a
  running pipeline. The recordings hold the record at both sides.
- *Commands* (2; `:6906`, `:6982`). The test of the pointer inside the
  callback that applies an overlay selection, which runs only where a
  session is held: with it and without it the program does the same. And the
  session's reason against a camera change, where the session allows the
  change: that goes on to the tracker's element. A case with a stand-in for
  it, as the scoreboard's case has for the cropper, could reach it, and none
  does.
- *Overlays and drawing* (6; `:7940`, `:7967`, `:7998`, `:8064`). What tells
  a session from none where a desktop's channels or sinks stand in its
  place: the two early returns, the channel that is read for the producers
  and the sinks' overlays, each on a path with a desktop preview and no
  session. The tests have no desktop channel and no sink. One of the 6, the
  first return made never to be taken, is the same program: without a
  session and without a channel the second return gives the same answer.
- *A bus message* (2; `:8862`). Two operands of the test that the selector's
  phase comes from the active stage's own graph. The context: no graph's
  context equals one that is null, so the program is the same without the
  test. And the stage's place among the stages, whose removal reads past the
  map's end where the stage has no graph, which the case's run does not
  show.
- *The seek* (23; `:7707`, `:10453`, `:10502`, `:10641`, `:10672`,
  `:10727`). A seek that replaces the sources: the test of the pointer
  before its first step, the session's bridges, the worker's test of a
  pending source seek and the completion. Each recording of `browser-seek`
  and each teardown that stops during a seek goes through that seek at both
  sides.
- *A rebuild* (13; `:7716`, `:10055` to `:10057`, `:10094`, `:10222`,
  `:10241`). `RetireCallbacks` in the branch of a seek that rebuilds the
  whole graph, and `recreate_pipeline_impl`, which keeps the selection,
  stops and destroys the session and attaches the next one. No test rebuilds
  a graph, and no recording or teardown does under a browser's session:
  `browser-seek` replaces the sources and keeps the graph.

In NVIDIA's session's file, 71 on 44 lines of `Prepare`, `Stop` and the
destructor, which the unit does not change:

- *`Prepare`* (52; `:272` to `:273`, `:278` to `:283`, `:287` to `:298`,
  `:316`, `:326` to `:335`, `:339` to `:341`, `:345` to `:346`, `:351`). The
  three refusals that no caller can cause (gates that do not register, a
  frame admission or a disconnected drain that is refused), and a capture
  plan that reads and holds requests, which no test sets. What the painter
  is told (the game's directory, the identity, the invalidation, the
  reference sizes and the analytics' layers), what the target is named and
  its STUN server, which show in a painted frame, in the stream and in a
  peer's connection. The two functions that admit a frame, and the selection
  a session starts with. The recordings with the browser's session admit and
  paint frames at both sides; no test has a frame.
- *`Stop`* (13; `:673`, `:677` to `:686`, `:701`). The callbacks'
  retirement, which the test asks for itself before `Stop`; the operation
  number the gates are closed under; the loop that closes each route's
  gates, where the test's session has no route; the target's deselection;
  and the routes forgotten at its end. A session that was attached to a
  graph has routes to close.
- *The destructor* (6; `:705` to `:711`). The status timer's removal, where
  the test's session never started one, and the order in which the routes,
  signaling and the target go, which members that are destroyed with the
  object do not show. Every recording and every teardown with the browser's
  session stops and destroys a session that has routes, a timer, signaling
  and a target, at both sides.

Beside the sweep's:

- *The game's directory, at the factory.* An edit of NVIDIA's factory that
  hands `Prepare` an empty directory passes every test, as was written
  beside it before it ran. The session reads the directory when its painter
  loads the rink's mask for a frame, which takes a graph on the GPU. Each
  recording of `browser-preview`, at both sides, has the mask's artifact
  `ready`, which an empty directory does not give. The edit itself was not
  run on the GPU: a single edit runs in a container, and the device's files
  were writable from one.
- *Five edits by hand around a graph.* NVIDIA's `operation()` answering 0
  and its `source_seek_pending()` answering no; the launch's cleanup
  destroying the pipeline before it stops the session; a rebuild stopping
  the session before it reads the selection; and a seek handing the session
  the current topology where the next is due. Each passes every test: no
  test has a route operation, a pending source seek, a pipeline at that
  cleanup, a rebuild or a replacement of sources. The recordings and the
  teardowns go through each of them at both sides.
- *NVIDIA's class around a graph.* `Attach`, the four steps of a source seek
  and `RearmRotation` are asked of NVIDIA's class by no test: they take a
  pipeline on the GPU. The two browser sessions and the teardown runs go
  through the start, a route's opening, an overlay selection, a seek and the
  stop at both sides. A rotation and a paused picture under a browser's
  session are in no session of the tool, and were not run. Nor does a test
  hold what the class does with an identity that is not its own:
  `RefreshOverlayStatus` returns before it replays for one
  (`WebPreviewSession.cpp:471`), a line the unit does not change, which
  takes an available session, that is routes in a graph. With the comparison
  of the two identities taken out every test passes: the one edit of the
  review's check that does, above.
- *A browser's receipts.* The driver's page plays the stream and sends no
  presentation receipt: `presented` is 0 in each transport record. The
  receipts go from signaling to the target and cross no call of the
  interface.
- *A seek with a browser attached.* No seek ran with one: `browser-seek`
  connects no browser, and the teardown that stops during a seek has no
  peer.
- *The desktop's sessions.* The tool's three desktop sessions need a
  display. They make no browser session.
- *The Jetson.* No browser session runs there at either side, so of the seam
  its hardware shows the refusal alone; since `e56155088` a test gives that
  refusal on every host, with a stand-in encoder that lacks the property.
  That the Jetson's program is the change the x86-64 one is rests on the
  comparison by symbol, on the layouts and on the tests that run natively.
- *The manual targets.* Of the targets tagged `manual`, 16 depend on the
  unit's files. The 5 in C++ were built and compared with the rest, one of
  which links at neither side, and three of them, hardware tests of the
  application, were started at base and head on the RTX 4090, where one runs
  and passes and two end before the application plays, the same way at both
  sides. The other 11 are Python tests: 8 run the AMD launcher, whose build
  is the same bytes, and the rest (`decode_benchmark_test`,
  `clip_length_test`, `scoreboard_overlay_e2e_test`) run NVIDIA's
  application without a browser's session, as 11 of the tool's sessions do.
  None of the 11 was run.

**Measure.** Three pairs of commits. The gate ran on the branch as it stood
on unit 11's head: the base `75dbcbf68`, which is that head, `8c8d15ddc`,
with master `044779980`, and the head `81a75af65`. Master then took unit 11
as `1f0578aa7`, the branch took master in one merge, `771caddcf`, and what
is compiled was compared once more at that pair, master against the merge:
that is "the pair on master" in what follows. Later the branch gained two
commits and took master a second time, `2e66a00b8`, in the merge
`7477fff47`; what that third pair is measured by is this measure's last
part, and everything before it is of the first two. The commits between are
the unit's: `627d616fd` is the code; `81a75af65` adds the three tests,
`1d13f8683` three compile-time checks to two of them, `6089818af` makes a
case of the application's test that throws a failed expectation, and
`c5b40c249` adds cases to that test. The sources of the application are the
same blobs at each of the five and at the merge, where
`PipelineSeekAdmissionTest.cpp` is master's with the unit's six lines.
Master changed 58 files between the two bases. 1 of them is among the unit's
ten, that test, and none is a source the unit changes. The unit's two
objects read 1 of them, `ConfigureStitchingCore.h`, a header of the
stitching library that gained a structure and a parameter with a default.

What was measured at which pair: the outputs, the objects by symbol, the
linked program, the layouts, the command lines, the target kinds, the ROCm
test set, the CUDA suite and the unit's tests at both, and what follows
gives the pair on master unless it says otherwise; the Jetson's recordings
at the pair on master; the reference run, the sessions, the teardowns, the
count under the debugger and the three manual hardware tests at the pair
before the merge. The single edits ran at commits that change tests alone,
where the two files they edit are the blobs the lists were made of: the
script's list at `1d13f8683` and `c5b40c249` and the list by hand at
`1d13f8683` and `6089818af`, before the first merge; and the 170 of the
script's that had passed every test once more at `e56155088`, after it, with
a second list by hand. The lists did not run at the second merge, where
`PipelineApp.cpp` holds master's change too: the 379 as a whole ran before
the first merge alone. 18 edits did run at the second merge, in the review's
check of the two later commits, and the sweep's account says what they gave.

What carries those to the pair on master: the objects of `PipelineApp.cpp`
and `WebPreviewSession.cpp` in the three targets that compile them are the
same bytes at the two bases and at the two heads, 8 of 8 and 8 of 8 in the
x86-64 snapshots. `hstream-cli` itself is not the same bytes across the
merge: master's 58 files are in it. By symbol the two heads differ in 54
names, 46 with another size and 8 only at the merge, and they are, name for
name and size for size, the 54 in which the two bases differ; 49 are in
neither of the unit's two objects, and the other 5 are names that several
objects define each for itself, of the same size in the unit's two objects
at both. So master's change is the same change with the unit and without it.
That is of `ripper`'s builds; the programs that ran on `monster` are that
host's own build of the same commits, and no hash compares the two hosts'
programs.

Four hosts built. `ripper` built x86-64 for the comparisons of outputs and
objects and ran the single edits; `monster`, with the RTX 4090, ran the
suite, the reference run, the sessions and the teardowns on its own build of
the same commits; `stubby` is the Jetson, natively; `rocky` built for ROCm.
That the application does the same is shown by the unoptimised comparison,
the suite, the sessions, the teardowns and the tests; that it is as fast, by
the reference run with the application's own CPU time beside it.

- *Built.* `//...` and six manual C++ targets of the application, the base
  and then the head in one clone and one output root with no cache, every
  output hashed. On x86-64 9,066 of master's 9,099 outputs are the same
  bytes at the merge, and natively on the Jetson 9,078 of 9,111; under ROCm,
  with `hstream-cli-streaming`, 8,673 of 8,673, which is every one. The 33
  that differ are the same on both NVIDIA hosts: 9 objects (`PipelineApp`
  and `WebPreviewSession` in `hstream-cli`, in `configurator_guard` and
  twice each in the application's test library, and
  `PipelineSeekAdmissionTest`), 12 dependency files (those nine's, and the
  three of `application_limit_length_test`,
  `pipeline_scoreboard_corners_test` and `pipeline_tone_controls_test`,
  which include `PipelineApp.h` and whose objects are the same bytes), the
  test library's 2 archives and 2 shared objects, 6 programs (`hstream-cli`,
  `configurator_guard` and the four tests that load the test library) and
  the 2 lists of files of `no_python_runtime_test`, which names the runtime
  sources. The merge has 18 more, the three tests' own, and 7 more under
  ROCm, the header's test's. The desktop, every plugin and every other
  program are the same bytes. One of the six manual targets,
  `configurator_scoreboard_uri_test`, does not link at the base or at the
  head. The roots were not emptied for this pair. At the pair before the
  merge the x86-64 and the ROCm root were, and the base was built from
  nothing there, 7,724 and 7,360 processes with no cache: 9,066 of 9,099
  outputs were the same bytes on x86-64 with 33 that differ, and 8,673 of
  8,673 under ROCm with 0. The Jetson's root is the one built from nothing
  at the unit's first base, 7,683 processes.
- *By symbol, unoptimised.* `PipelineApp.o` and `WebPreviewSession.o` of the
  base against the head's, compiled without optimisation and with `__LINE__`
  fixed, every place the assembler left to the linker named by its
  relocation. On x86-64 13,978 of the base's 14,058 functions have the same
  instructions at the head and 65 differ; on the Jetson 13,978 of 14,058 and
  65. Of the 65: 19 are of the functions of the application that call the
  session, 4 of them lambdas written in such a function, and differ in the
  names they call: a method of NVIDIA's class at the base, the pointer's own
  accessors for the interface's type at the head; 1 is
  `prepare_web_preview`; 3 name the member and call nothing; 4 are the two
  symbols each of the application's constructor and destructor, which make
  and destroy the member; and 38 are NVIDIA's session's. Of those 38, 32
  have the same instructions once numbers are taken out, and each number
  that differs is 8 higher, the table's pointer before the members; 5 are
  the constructor's and destructor's two symbols each and the deleter, which
  name the table and the interface's own; and 1 is `Prepare`, in one
  instruction that adds 128 at the base by subtracting -128 and adds 136 at
  the head, which on the Jetson is one of 33 that differ in numbers alone.
  15 are only at the base and 92 only at the head: instances of
  `std::unique_ptr` and `absl::StatusOr` for the pointer's type, the
  interface's constructor and destructor, the factory, the session's
  deleting destructor, and 2 instances for `absl::Status` itself, which the
  factory's result is made from. That is the proof that no statement but the
  two the unit names changed.
- *By symbol, optimised*, which is what is built for use. On x86-64, in
  `ripper`'s build, 78 of 1,200 functions differ and 12 are only at the
  head; on the Jetson 63 of 1,059, 1 only at the base and 10 only at the
  head. Of the 78 symbols on x86-64, 2 are `prepare_web_preview` and its
  cold part; 24 are of the functions that call the session, cold parts and
  lambdas among them: they call through the table where they named a method;
  1 is `perf_cb`, which names the member; 3 are of the application's
  constructor and destructor; 37 are NVIDIA's session's, 25 of them the same
  but for numbers 8 higher; 1 is the session's painter; and 10 are unedited.
  On the Jetson the seven classes hold 1, 18, 0, 4, 35, 1 and 4. 21 of the
  78 on x86-64 have the same instructions unoptimised, and 15 of the
  Jetson's 63: there the unit changed no token and GCC, which decides for a
  whole file what it inlines, clones and splits, decided otherwise in a file
  whose class now has a table. The 10 unedited on x86-64 are
  `inspect_element_properties_runtime`, one lambda of
  `configure_source_preview_sinks` with its cold part,
  `is_preview_overlay_command`, `configure_rink_mask_preparation_pipeline`,
  yaml-cpp's `node::mark_defined` and the two symbols each of two
  destructors of `absl::StatusOr`'s data. The Jetson's 4 are among them.
  Each answers a command or runs at a launch, and none runs for a frame.
  Those lists are of `ripper`'s build. The programs that were timed and
  recorded are `monster`'s own build of the same commits, where GCC decided
  otherwise in places: 79 of 1,200 functions differ there and 12 are only at
  the head; `perf_cb` is the same instructions; and 12 unedited ones differ,
  the ones above and two more, `check_for_interrupt`,
  `inspect_pipeline_graph_runtime`: a timer of 400 ms in the main loop, and
  the answer to an inspection of the graph. In that build too none of them
  runs for a frame. One function that runs for every frame differs, and it
  is unedited: the session's painter, `PaintState::Paint`, 4,175 bytes at
  the base and 4,228 at the head on x86-64, in `ripper`'s build and in
  `monster`'s alike, 3,144 and 3,176 on the Jetson. It is a member of a type
  nested in the session's class and names no member of the session; its
  instructions are the same unoptimised. Optimised, on x86-64, it destroys
  two strings of the artifact's report in line where the base calls their
  destructor, and keeps other values in registers. The reference run with a
  browser attached runs it for every picture.
- *The program as linked.* In `hstream-cli` on x86-64 10,539 names have the
  same symbols and sizes at both sides, 47 have another size and 12 are only
  at the head; its `.text` is 512 bytes larger and its sections together
  2,016, of which 224 are the tables in `.data.rel.ro`. On the Jetson 8,117,
  36 and 10, with `.text` 800 bytes larger and the sections 2,188. Only at
  the head are NVIDIA's factory, the session's deleting destructor, the four
  methods the class defines in its body, which are functions of their own
  now that the table names them, and instances of the standard library that
  GCC compiled in line at the base. On the Jetson 1 name is only at the
  base, and it has its like at the head: GCC's copy of one of the
  application's command parsers for a constant argument,
  `parse_runtime_capture_preview_frame`'s at the base and
  `parse_runtime_set_preview_active`'s at the head, two unedited functions
  of `PipelineApp.cpp`. A function that several objects hold is weak, and
  the linker keeps one copy. Of the 583 weak functions of the two objects on
  x86-64, 6 have another copy in an object at the head: for 4 the program
  keeps `PipelineApp.o`'s copy at both sides and for 1, the painter,
  `WebPreviewSession.o`'s, each compiled otherwise at the head, and for 1,
  yaml-cpp's `node::mark_defined`, the program's copy is the same
  instructions at both sides. But for the painter they are among the
  unedited functions named above. On the Jetson 4 of 581: 3 of
  `PipelineApp.o`'s and 1 of `WebPreviewSession.o`'s. No other program's
  copy of a function changed.
- *Tests.* The CUDA suite, `bazelisk test --config=opt --cpu=k8 //...` on
  `monster`, on that host's own build, at both pairs. On master: 443 tests
  at the base, of which 434 pass and 8 are skipped; 446 at the merge, of
  which 438 pass and 8 are skipped. By test: 3 are only at the merge, the
  unit's, and pass; 442 have the same status. 1 has another:
  `process_guard_deadline_test` of `src/libs/common` failed at master, a
  deadline that the suite's own load starved, and passed at the merge. Its
  program is the same bytes at both commits in the x86-64 snapshots, which
  are `ripper`'s build, and on `monster` alone it passes 5 times of 5 at
  each. Before the merge: 443 and 446 tests, 442 with the same status, the
  unit's three more, and 1 with another, `scoreboard_selector_test` of
  `src/libs/stitching`, which passed at the base and failed at the head in a
  request to its own HTTP fixture; no source of it differs between those two
  commits, and alone it passes 5 times of 5 at each. The unit's three tests,
  `pipeline_seek_admission_test` and the three other tests of the
  application that include `PipelineApp.h` pass at the merge in the gate's
  own roots, where the run builds nothing again: 7 on x86-64, 7 natively on
  the Jetson, and the header's under ROCm. Three hardware tests of the
  application, which are manual, were started on the RTX 4090 at the base
  and the head of the pair before the merge.
  `pipeline_stitching_calibration_lifecycle_test` passes at both, in 134.0 s
  and 136.8 s. The other two fail at both, the same way at each, before the
  application plays: `pipeline_chapter_archive_stall_test` at once, for a
  recording in chapters that the host does not hold where the test looks for
  it, and `pipeline_runtime_control_test` with the same 26 failed
  expectations at each side, its launches ending at a detector's
  configuration that the test's own fixture does not hold. Those two tell
  nothing of the unit. The two hardware tests of the preview's target,
  `selected_preview_stream_gpu_test` and
  `web_preview_target_restart_gpu_test`, pass at the head.
- *The reference run*, `monster`, RTX 4090: the document's command, each run
  3,597 pairs. Base and head were launched in turn, three pairs a hold of
  the device, the side that goes first changing every pair: the command as
  it stands in each profile, and the same with the browser's session and a
  headless Chrome on the application's own viewer page. The page's kept
  record says `playing` in each of the 16 runs with a browser, 30 to 35
  pictures decoded 3.6 to 10.5 s into its own time; it is left open until
  the run's processes are stopped, and no record of it is kept at a run's
  end. And the base's program was launched on both sides, as it stands in
  each profile, which shows what the measurement makes of one program. The
  host is shared in two ways. Other tasks build and test on it while this
  unit holds the GPU's lock, so each pair waits up to two minutes for a
  one-minute load under 8, each run writes the load at its start and end,
  and the application runs under GNU `time` for its own CPU seconds. And
  other work starts programs on the device outside the lock, so the device's
  other programs are read at the start and at the end of every run: a run
  that has 300 MiB or more of another program on the device at either
  reading is spoiled, and it and the run it was paired with are in no figure
  below. A pair that was read at both ends is set aside by nothing else. 35
  pairs of the two programs in turn were made and are kept. 2 were spoiled:
  the first pair as it stands in the low profile, the first hold, run from
  12:24 to 12:26 PST: 5,052 MiB of other programs at the start of the base's
  run and 4,028 at its end, 4,028 and 440 at the head's; and the first pair
  with a browser in the standard profile, of the two made under `perf stat`,
  run from 11:15 to 11:17 PST: 0 MiB of other programs at the start of the
  base's run and 0 at its end, 386 and 386 at the head's. 6 were not read,
  the six of the first driver's set, the command as it stands in both
  profiles, made from 10:34 to 10:47 PST: that driver read the device and
  the load once, after each run, and kept no reading at a run's start, so
  the rule can call its pairs neither clean nor spoiled, and they are in no
  figure. The one-minute load after their runs was 4 to 22, and 2 of their
  base runs peaked at 10,879 and 11,133 MiB of the device: head less base
  standard -4.06%, -5.16%, -0.08%; low -16.16%, -0.30%, +0.28%. With those
  six counted as if clean, the medians as it stands are 77.276 and 77.299
  fps in the standard profile over 6 pairs and 68.003 and 68.229 in the low
  profile over 11, and `compare` is within the budget in both. The other 27
  pairs are clean and are the figures. The low profile was recorded in three
  holds as it stands and in two holds with the base on both sides; the
  standard profile with a browser in two holds, the second under `perf stat`
  in place of `time`, which gave the spoiled pair and one clean one.

  | Set | Base, fps | Head, fps | Head less base, pair by pair, and the pair's highest load | The application's CPU seconds | Device memory, MiB |
  | --- | --- | --- | --- | --- | --- |
  | As it stands, standard | 77.301 | 77.322 | -0.11% (7.8), +0.16% (6.8), -0.02% (10.5) | 40.8 and 40.9 | 7,347 and 7,347 |
  | As it stands, low | 68.280 | 68.383 | +0.38% (7.5), -2.32% (6.6), -10.59% (30.1), +4.69% (31.7), -0.03% (7.9), +0.33% (2.5), +1.23% (3.2), +0.00% (9.9) | 42.3 and 42.4 | 4,876 and 4,876 |
  | With a browser, standard | 76.312 | 76.999 | -0.24% (6.0), +0.03% (4.2), +1.78% (5.1), -3.87% (19.6) | 48.5 and 49.7 | 7,325 and 7,325 |
  | With a browser, low | 68.859 | 68.687 | +0.41% (2.8), +0.02% (2.7), -0.29% (2.0) | 50.4 and 48.9 | 4,987 and 4,987 |
  | The base twice, standard | 77.299 | 77.276 | -0.01% (3.1), -0.05% (1.4), -0.07% (1.4) | 41.0 and 40.9 | 7,347 and 7,347 |
  | The base twice, low | 63.921 | 66.354 | -0.02% (6.8), +1.77% (14.2), +12.84% (16.8) | 43.7 and 42.2 | 4,876 and 4,876 |
  | The base twice, low, a second hold | 68.473 | 68.547 | +0.07% (4.1), +0.81% (1.9), +0.08% (1.9) | 42.3 and 42.1 | 4,876 and 4,876 |

  The frame rates and CPU seconds are each side's median over its clean
  pairs. A pair's load is the highest one-minute load of the host at the
  start and the end of its two runs. The memory is the device's above its
  level before the run, the lowest figure each side had. That figure is the
  whole device's, read about once a second, and names no program. Of the 54
  runs of the clean pairs 13 peaked 300 MiB or more above their set's
  lowest: 10 by 389 to 1,174 MiB and 3 by 2,499 to 4,051 MiB, with nothing
  of another program at either of the run's two readings. The rule leaves
  those runs in, and so does every figure here. `compare` holds on the clean
  pairs of each of the 7 sets: 7 are within the budget, for the frame rate
  and for the device's memory. Of the 18 clean pairs of base against head
  the head is the faster in 9, the slower in 8 and the same to a hundredth
  of a percent in 1. The 3 pairs with a run that peaked 2,499 to 4,051 MiB
  above its set's lowest differ by -10.59% and +4.69%, base against head,
  and by +12.84%, the base against itself. The other 16 of base against head
  differ by -3.87% to +1.78%, and the other 8 of the base against itself by
  -0.07% to +1.77%; those recorded with a load under 4 by -0.29% to +1.23%
  in 5 pairs and by -0.07% to +0.81% in 5. The medians of the application's
  CPU seconds differ between the sides by 0.1 s as it stands, by up to 1.5 s
  with a browser, and by up to 1.5 s where both sides are the base. With a
  browser attached the CPU seconds move with the browser: the base's own
  runs of clean pairs in the standard profile used 48.8, 41.9, 48.3 and 50.0
  s, and the launch that used 41.9 is the one in which GUPnP made no
  context, under the teardowns below.
- *The sessions*, by the session comparison of
  https://github.com/cjolivier01/HockeyMONStream/pull/722 at its commit
  `e53f104c1`, which is in review; `monster`, RTX 4090. The tool has two
  browser sessions, `browser-preview` and `browser-seek`, and neither
  connects a browser. 30 recordings of each at the base and 20 at the head,
  in three sets: ten a side with the base's ten before the head's; ten more
  of the base; and ten a side with base and head in turn. Each of the 100
  ran to its end with status 0, and the tool finds them equal: 40 of 40 base
  against base, 100 of 100 base against head. The whole output, every line
  with what differs from run to run replaced: in the set recorded in turn no
  line is printed by one side alone. Over the three sets two lines are, both
  by the base alone, and both set one base set apart from the other too. One
  is the rate line of a measurement interval that held no frame, in 7 of the
  base's 60 recordings and none of the head's 40: a launch prints it when
  its first frame comes later than its first interval. 4 of 10 of the first
  set's `browser-seek` at the base hold it; they ran beside a build of this
  unit's tests on the same host and took 7.08 s to the presentation in the
  median where the head's ten took 4.97 s. The head prints the line too, in
  2 of its recordings of the sessions without a browser, below. The other
  line is GStreamer's `gst_segment_clip` complaint, which the tool's page
  names as one that comes and goes, in 2 of the 60.

  What the tool reads as any value, from the raw output. Of the transport's
  counts at a session's end, frames admitted less frames encoded is 0 to 3
  at both sides; each encoded frame is packetized, but for one frame in 1 of
  the base's recordings; and no peer presents. How many are admitted is how
  long the session's waits took: 132 to 262 at the base and 105 to 187 at
  the head in `browser-seek`. The records of a seek from its command to the
  end, in the order they were printed across the tool's lanes, come in three
  orders. The answer `accepted` is printed before the seek's first phase in
  25 of the base's 30 and 19 of the head's 20, and after it in 3 and 1; in 2
  more of the base's and 0 of the head's the detector's recovery record is
  not printed. The seek's own records have the same fields in each recording
  of both sides.

  The tool's other sessions have no browser, and on their path the
  application's file tests a pointer that is null. 11 of them were recorded
  three times a side in turn: `archive`, `backend`, `bounded-run`, `clean`,
  `keys`, `low-memory`, `mute`, `runtime-info`, `seek`, `source-error`,
  `version`. Of the 66 recordings 64 are equal by the tool and none is set
  aside. The 2 that differ are the base's second and third `archive` against
  its first, in where the archive's bitrate record stands among the others:
  base against base. The head's three are the base's first. In the whole
  output one more line is printed by one side alone, the pipeline's graph in
  one of the base's three `keys`, where the two cameras' audio decoders have
  the instance numbers the other way round. The tool's three desktop
  sessions need a display and were not recorded. A first trial of the
  recorder on that host is kept and is in none of these counts: 4
  recordings, one a side of each browser session, 4 equal by the tool.
- *Teardown under load*, which no session of the tool holds. A driver starts
  the application with the browser's session, as the desktop starts it, and
  takes it to one of three ends, ten launches a side with base and head in
  turn.

  | | Stop during a seek | A client that disappears | Two clients in turn |
  | --- | --- | --- | --- |
  | What the driver does | A browser's seek is sent, and `q` once the seek's first phase record has come | A headless Chrome attaches to the viewer page the application serves and plays; its processes are killed; `q` five seconds later | A second Chrome attaches while the first plays, which replaces the peer; it plays and leaves in order; `q` |
  | Ends | base: status 0 x10; head: status 0 x10 | base: status 0 x10; head: status 0 x10 | base: status 0 x10; head: status 0 x10 |
  | Every step matched and the application ended by itself, base and head | 10 and 10 | 10 and 10 | 10 and 10 |
  | Distinct lines, base and head | 138 and 138 | 129 and 128 | 129 and 127 |
  | Lines one side alone prints, base and head | 0 and 0 | 2 and 1 | 2 and 0 |
  | Orders of the records after the event | 1 (10 and 10) | 1 (10 and 10) | 1 (10 and 10) |
  | Claims left on the game | 0 | 0 | 0 |

  A line is a launch's whole output with what differs from run to run
  replaced; an order's two numbers are the launches of the base and of the
  head that gave it. Each of the 60 launches ended by itself with status 0
  and printed the transport's record once. One side alone prints three
  lines, each in one launch of ten. Two are GUPnP's, at the base in each
  scenario with a browser: the port it picked for itself was in use, and it
  made no context; in the second scenario that launch also left two names
  fewer in its runtime directory, the settings store's. The third is
  GStreamer's `gst_segment_clip` complaint, at the head in the second
  scenario; launches of both sides print it in the first. GUPnP's port is
  not the launch's signaling port, and other work on the host opens ports
  all the time: the warning is in 2 of the base's 20 launches with a browser
  and in 0 of the head's 20, and in 1 of the base's 8 reference runs with a
  browser, the run that used 41.9 CPU seconds where the other 15 used 47.8
  to 54.4: what that library does with a context is the difference. A Stop
  during a seek ends the seek with `pipeline-stopped` after the new sources
  are published, at both sides. A trial of the driver is kept and is in none
  of these counts: 8 launches, one a side of 4 scenarios, the three above
  and a `q` sent right after a seek's answer `accepted`, which was not then
  made ten times. Each ended with status 0, with no line that one side alone
  prints and no claim left.
- *The Jetson's hardware.* `stubby`, the pair on master. No browser session
  runs on the Jetson, at the base or at the head. The preview's target asks
  for the hardware H.264 encoder, `nvv4l2h264enc`, with 8 properties, and
  GStreamer's own listing of the Jetson's element (`gst-inspect-1.0`) has 6
  of them: neither `tuning-info-id` nor `gpu-id`. So making the session
  fails with `Could not construct selectable preview: GPU H.264 encoder
  lacks a required low-latency property`, and the application ends the
  launch with status 9. The tool's `browser-preview` was recorded 3 times a
  side with base and head in turn. Each of the base's 3 and of the head's 3
  holds that line and ends with that status; the tool sets the six aside, as
  recordings that ended before the session's first wait, each ended as the
  first was; and their whole output is the same 43 lines in every recording
  of both sides. That is the one path of the seam that the Jetson's hardware
  runs: the factory's refusal, handed on by the application. Two sessions
  without a browser were recorded three times a side in turn. `version` is
  equal, 6 of 6. Of `keys`, the base's first launch built the detector's
  engine, which the unit's private cache did not hold, and the tool finds
  the other 5 different from it in that one record, the cache's miss where
  they have its hit; those 5, 2 of the base and 3 of the head, are equal.
  The unit's tests run natively, above. No reference run and no 4K archive
  ran on the Jetson.
- *ROCm*, the pair on master. 8,673 of 8,673 outputs are the same bytes and
  0 differ; 7 are only at the merge, the header's test's. The target kinds
  hold in both configurations at the merge: of 1,355 rules a ROCm build has
  1,049 and leaves out 306 as NVIDIA-only, and a CUDA build has 1,197 and
  leaves out 157 as AMD-only and 1 by a constraint of its own. The ROCm test
  set has 443 tests at the base, of which 377 pass and 66 are skipped, and
  at the merge the same 443 with the same status and 3 more: the header's
  test, which passes, and the two NVIDIA-only ones, which a ROCm build
  leaves out. The header's test passes at the merge in the gate's own root.
  Before the merge: 8,673 of 8,673 outputs the same bytes and 0 different;
  443 and 446 tests, 443 with the same status; and at `c5b40c249` no action
  of the ROCm build ran again.

**After the pull request was opened: two commits, and master a second
time.** `e56155088` changes the two NVIDIA-only tests alone: eight more
cases of the application's test, two more refusals in NVIDIA's side's, and
what each test's head says of a GPU. `e748bbcba` changes what
`BrowserSession.h` says of `RefreshOverlayStatus`, takes the default
argument off `WebPreviewSession::PausedProgramFrame` and words two comments
of the build file. Neither changes an object but the two tests'. The x86-64
snapshot at `e748bbcba` against the one at the head before the two, in one
root on `ripper`: 9,117 of 9,138 outputs are the same bytes, and the 21 that
differ are the two tests' objects, their programs and 17 result files of the
7 tests that ran in that root. The two tests' objects are the same bytes at
the first of the two commits and at the second, in 6 builds: the second
commit changes no object at all.

Master had moved meanwhile, by 7 pull requests: a change of the desktop's,
the scoreboard's timeline and its follow-up, the look-ahead camera, the
Jetson's file encoders, and units 12 and 13 of this plan. The branch took it
a second time, `2e66a00b8`, in the merge `7477fff47`. One hunk conflicted,
in `PipelineApp.h` at the session's member: the timeline adds a comment and
four members right after it, and the unit changes its type. Both sides'
lines are kept: the member with the interface's type, then master's seven
lines as master has them. The merged header differs from master's in the
unit's three places and nothing else, and `PipelineApp.cpp` in the one name;
what units 12 and 13 changed in the two files, in the build file and in this
document merged by itself. Against master the merge is the unit's eleven
files, +2,930 -31. Of the unit's ten sources 7 are the blobs they were
before the merge: all but `BUILD.bazel`, `PipelineApp.cpp`, `PipelineApp.h`.
The lines this section names are the merged files', and so are the
survivors' below "What no check holds".

That pair, master `2e66a00b8` against the merge, is measured by what a later
merge is measured by:

- *Outputs.* On x86-64, in one root on `ripper`, 9,283 of master's 9,322
  outputs are the same bytes at the merge and 39 differ. Of the 39, 31 are
  path for path among the 33 of the pair on master; 2 are the test library's
  archives, which master's build file names otherwise now; and 6 are of the
  tests master gained that include `PipelineApp.h` or link that library: 2
  dependency files and the programs `backend_identity_main_loop_test`,
  `pipeline_scoreboard_timeline_test`, `sample_features_in_library_test`,
  `sample_features_in_static_library_test`. The merge has 18 outputs more,
  the three tests' own as at the pair on master, beside 9 result files of
  theirs that the root kept from an earlier run. Under ROCm, in one root on
  `ripper` without `LD_LIBRARY_PATH`, with master built from nothing there,
  each of master's 8,636 outputs is the same bytes, and the merge has 7
  more, the header's test's. The ROCm numbers before this are `rocky`'s;
  both sides of this pair are `ripper`'s.
- *The unit's own objects.* Master touched `PipelineApp.cpp` and
  `PipelineApp.h`. The objects of the unit's sources that read neither are
  the same bytes before the merge and after: `WebPreviewSession.o` in the
  three targets that compile it, 4 of 4, and the header's test's. The two
  NVIDIA-only tests and the seek admission's include `PipelineApp.h` and are
  compiled against master's now. Master against the merge, the two objects
  of `hstream-cli`, `PipelineApp.o` and `WebPreviewSession.o`, are compared
  by symbol as at the pair on master, and each count is of the two together.
  Unoptimised, 65 of their 14,142 functions differ, by class calls 19,
  edited 1, names 3, owner 4, session 38: which is class for class the count
  of the pair on master. Optimised, in `ripper`'s build, 80 of 1,207 differ.
  The classes the unit's change is in are what they were: 24 that call the
  session, 2 of `prepare_web_preview`, 3 of the constructor and destructor,
  37 of NVIDIA's session and the painter, 4,175 to 4,228 bytes. Of the
  unedited functions that GCC compiles otherwise there are 13 symbols where
  there were 10: `check_for_interrupt`, `inspect_pipeline_graph_runtime`
  with those of before, the two that `monster`'s build of the pair on master
  had as well, and one more symbol of the lambda; `perf_cb` is the same
  instructions at this master. None of them runs for a frame.
- *Command lines.* 2,610 compile command lines of the x86-64 build are
  identical at both, and 2,210 of the ROCm build.
- *The tests.* In the x86-64 root the unit's three,
  `pipeline_seek_admission_test` and the seven other tests that link the
  application's test library, two of unit 13's and one of unit 12's among
  them, pass at the merge: 11 of 11. On `monster` each of the 11 passes ten
  times of ten, one at a time. Under ROCm the header's test passes. Natively
  on the Jetson: once at the merge, 11 of 11 pass, the encoder's refusal on
  a stand-in among them.
- *The CUDA suite* on `monster`, by test: master 461 tests, 452 pass, 8
  skipped, 1 fail; the merge 464, 454, 8 and 2. 458 have one status at both,
  3 are the merge's alone, the unit's three, and 3 have another status:
  `process_diagnostics_test` passed at master and failed at the merge;
  `runtime_worker_test` passed at master and failed at the merge;
  `scoreboard_selector_test` failed at master and passed at the merge, their
  programs the same bytes at both in the x86-64 snapshots. None of the 3 is
  the unit's: each is of a library the unit does not touch. Where they
  failed in the suite the first printed `lost recent breadcrumb`, the second
  failed its case `test_stale_command_token_retires_the_session`, and the
  third `valid scoreboard selector POST must succeed`. Alone on `monster`,
  five runs at master and five at the merge: `process_diagnostics_test`
  passes 5 of 5 at master and 5 of 5 at the merge; `runtime_worker_test`
  passes 4 of 5 at master and 5 of 5 at the merge;
  `scoreboard_selector_test` passes 3 of 5 at master and 5 of 5 at the
  merge.
- *Kinds.* CUDA: 1,387 rules, 1,229 built, 157 left out as AMD-only, 1 by a
  constraint of its own, 0 problems. ROCm: 1,387, 1,063 and 324 NVIDIA-only,
  0 problems.
- *The provenance report* made by its script at master and at the merge is
  the same 82,152 bytes, and is the file the merge holds.
- *The Jetson's gate* is of the pair on master, `771caddcf`, and was not
  made again: master's change touches none of the unit's new files.

**Not done here.** No AMD side of the seam, no stand-in and no refusal: the
browser's session on AMD is milestone 11's, and until then
`--web-preview-run-id` is refused by name there. NVIDIA's session, its
target and its painter are as they were: the unit changed no statement of
them. The sessions are to be recorded once more with the session comparison
as merged, master at this unit's merge against the commit before it.

### Unit 15: the factory table

Built. It is a cut of the four shared files and of two sources beside them.
Files: `FactoryTable.h` and `DeepStreamFactoryTable.cpp`, new, in
`src/apps/apps-common`; one line and one `#include` in each of
`deepstream_app.cpp` (two lines), `configurator.cpp`, `PipelineApp.cpp`,
`deepstream_dsfieldmask.cpp`, `PlayerAnalyticsBin.cpp` and
`deepstream_video_converter.cpp` (two lines); the two build files; four new
tests, `FactoryTableTest.cpp`, `FactoryTableNamesTest.py`,
`FactoryTableLaunchTest.py` and `RenderWindowSinkTest.cpp`; and three tests
that link a caller without NVIDIA's sides, `DeepstreamAppsPartsTest.cpp`,
`PlayerAnalyticsBinTest.cpp` and `ApplicationHeaderTest.cpp`.

**The seam** is one header, `src/apps/apps-common/FactoryTable.h`, with six
functions of `hm::factories`. Each returns the name of a GStreamer element
factory and takes nothing. The header names no factory of a backend's own
and includes nothing; one comment in it names `hstreambatchdemux`, which
both backends register.

| Function | What a shared file asks | Asked in | NVIDIA's answer, which is the token that was there |
| --- | --- | --- | --- |
| `SourceBatchDemux()` | The demux of a batch whose frames are still the sources' own: a launch without the stitcher | `create_pipeline`, twice: beside the tiler, and with the tiled display off | `NVDS_ELEM_STREAM_DEMUX`, which is `nvstreamdemux` |
| `FieldMask()` | The element of the field mask's bin | `create_dsfieldmask_bin` | `NVDS_ELEM_DSFIELDMASK_ELEMENT`, `dsfieldmask` |
| `H264ArchiveEncoder()` | The encoder that is asked what an H.264 archive may measure on the selected device | `Configurator::configure_archive_codecs` | `"nvv4l2h264enc"` |
| `SinkWithItsOwnWindow()` | The video sink that makes its own window and is given none | `manages_its_own_window` | `NVDS_ELEM_SINK_3D`, `nv3dsink` |
| `DefaultVideoConverter()` | The converter of a configuration that names none | `default_video_converter_element_name` | `kNvVideoConvertElement`, `nvvideoconvert` |
| `PlayerAnalytics()` | The element that analyses the tracked players | `CreatePlayerAnalytics` | `"hmplayeranalytics"` |

Seven places ask six entries. Each place is the statement it was with the
call where the name stood: the element is made by the same call of
GStreamer, at the same point of the same function, with the name and the
properties it had. NVIDIA's side is `DeepStreamFactoryTable.cpp`: six
functions, each `return` and the token above. It is the target
`:deepstream_factory_table`, NVIDIA-only, and `:deepstream_apps_common`
names it last among its dependencies, so every NVIDIA program that holds one
of the seven places links it and no compile line of a dependent changes.

The table is asked where a launch is configured and where a graph is built
or made again, and never for a frame. `create_pipeline`,
`create_dsfieldmask_bin`, `configure_archive_codecs` and
`CreatePlayerAnalytics` ask it where they make their element.
`manages_its_own_window` is called at five places: two where a stage's main
loop is made, one where a pipeline is made again, and one in each of the
commands that give a render sink a window and that capture a preview's
picture. The converter's default is asked where a configuration that names
no converter is read, by the two parsers, by `create_pipeline` and by
`effective_video_converter_element_name` of `PipelineApp.cpp`, and by
`video_converter_element_name` until a converter is chosen. That function is
what the macro `NVDS_ELEM_VIDEO_CONV` calls, and the macro is used where an
element is made: 23 statements make one with it and three keep it for the
statement that does.

**A program links one side of the table.** That is the rule, and it has no
`select`: the two libraries that both backends compile and that ask the
table, `:deepstream_apps_bins` and `:player_analytics_bin`, depend on the
header alone. NVIDIA's programs get NVIDIA's side through
`:deepstream_apps_common`. No AMD side is written, and the table has no
default: nothing in the repository answers an entry for a program that links
no side.

**A program that reaches a caller and links no side does not link.** It was
tried once, under ROCm on rocky at `c57b82578`, with the three tests that
define their own entry: each was built with that definition taken out,
linked the way tests are, with each library a shared object, and linked from
archives, as an application is. `deepstream_apps_parts_test` ends at the
link both ways with ``undefined reference to
`hm::factories::DefaultVideoConverter()'``, and `player_analytics_bin_test`
with ``undefined reference to `hm::factories::PlayerAnalytics()'``; from
archives the linker also names the function that asks,
`default_video_converter_element_name` and `CreatePlayerAnalytics`.
`application_header_test`, which makes no element, fails the same way as a
test and links from archives, where nothing it calls brings in the object
that asks. Nothing built for this was run. So a program gets no answer it
did not link, and the link names the entry that is missing. That is what
keeps an AMD application from running without its side: it reaches the
converter's entry as soon as it builds a graph with the shared bins. Three
tests link a caller without a backend's side, on either backend, and each
defines the one entry its caller asks, in its own source:
`deepstream_apps_parts_test` answers `DefaultVideoConverter()`,
`player_analytics_bin_test` and `application_header_test` answer
`PlayerAnalytics()`. Those three definitions are test code. Each says so
where it stands, and that the application's entry is NVIDIA's, in
`DeepStreamFactoryTable.cpp`. Nothing a build ships links a caller without
NVIDIA's side.

**Where the plan was wrong or short.** The table under
[the order](#the-order) and the seams' table are kept as the plan had them.
Of this unit one thing in them was not so, and two were short.

- *"AMD gate: None"* (row 15). Two of the seven places are in sources a ROCm
  build compiles, so a ROCm build changes with this unit, and the gate was
  run as for a unit that changes one. "The gate under ROCm", below, says
  which sources, since when, and what was measured. The two places had to be
  cut here all the same: both sources are NVIDIA's too, and after this unit
  no AMD unit may change what NVIDIA compiles.
- *"The demux's name twice"* (seam 7). It is half a name twice: the place is
  the token `NVDS_ELEM_STREAM_DEMUX` in `stitched_program ?
  "hstreambatchdemux" : NVDS_ELEM_STREAM_DEMUX`, and only that token went
  behind the table. `hstreambatchdemux` is this repository's demux: both
  backends build and register it, the shared file registers it in the
  statement before and chooses its pads' names by the same test further
  down. An entry that took `stitched_program` would have moved a portable
  name and the choice behind the seam and left its registration and its
  pads' names outside.
- *"The converter's default is decided in `deepstream_video_converter.cpp`"*
  (seam 8). It was decided twice there:
  `default_video_converter_element_name` returned NVIDIA's name, and the
  chosen converter started as NVIDIA's name. Both ask the table now, the
  second by starting as nothing: `video_converter_element_name` already
  returned the default for nothing.

**State behind the seam.** None: NVIDIA's side is six functions that return
a constant, and a second call returns the same pointer. One piece of state
beside the seam changed its first value. `g_video_converter_element`, a
variable of `deepstream_video_converter.cpp` with file scope, was NVIDIA's
name when the program started and is nothing now.
`set_video_converter_element_name` writes it, as before, for four callers:
the two parsers when they have read a configuration, `create_pipeline`, and
`select_video_converter_for_element_creation` of `PipelineApp.cpp`; it never
writes nothing. `video_converter_element_name` reads it at each use of
`NVDS_ELEM_VIDEO_CONV` and asks the table while it is nothing, where it
returned the variable. On NVIDIA both give the same pointer.

**What moved.** By tokens, with comments left out and strings kept, the six
sources differ from their base in 14 places, 6 `#include` lines and 8 names,
and they are the same tokens at the same places on the five bases.

| At master `4a5e6a05d` | Its tokens | At `6c0867b7b` | Its tokens |
| --- | --- | --- | --- |
| `deepstream_app.cpp:2055` | `NVDS_ELEM_STREAM_DEMUX` | `:2056` | `hm::factories::SourceBatchDemux()` |
| `deepstream_app.cpp:2168` | `NVDS_ELEM_STREAM_DEMUX` | `:2169` | `hm::factories::SourceBatchDemux()` |
| `configurator.cpp:7451` | `"nvv4l2h264enc"` | `:7452` | `hm::factories::H264ArchiveEncoder()` |
| `PipelineApp.cpp:683` | `NVDS_ELEM_SINK_3D` | `:684` | `hm::factories::SinkWithItsOwnWindow()` |
| `deepstream_dsfieldmask.cpp:1109` | `NVDS_ELEM_DSFIELDMASK_ELEMENT` | `:1110` | `hm::factories::FieldMask()` |
| `deepstream_video_converter.cpp:9` | `hm::deepstream::kNvVideoConvertElement` | `:10` | `nullptr` |
| `deepstream_video_converter.cpp:16` | `kNvVideoConvertElement` | `:17` | `hm::factories::DefaultVideoConverter()` |
| `PlayerAnalyticsBin.cpp:63` | `"hmplayeranalytics"` | `:64` | `hm::factories::PlayerAnalytics()` |

The 12 tokens that left the six sources stand in NVIDIA's side, which is 82
tokens: its two `#include` lines, the namespace, and six functions of
`return` and one of those names.

**Where the lines stand.** Each of the six sources is one line longer, its
`#include` of the header: `deepstream_app.cpp` after its line 38,
`configurator.cpp` after 26, `PipelineApp.cpp` after 76,
`deepstream_dsfieldmask.cpp` after 35, and the two others after their first
line. A line below it stands one lower than it did, and the line number a
message of those files prints is one more.

**Places the count did not have.** Two, and neither is cut.
`PlayerAnalyticsBin.cpp:66` names the analytics element once more, as a word
in its message for a factory that is not there ("The enabled
hmplayeranalytics plugin is not installed or could not be loaded"). It is a
fifth name that is a word in a message, outside the four files, and it stays
as the four do: a message makes no element, and an NVIDIA launch prints it
as it did. An AMD side that answers another element has this message to deal
with. The other is text that no compilation reads: `deepstream_config.h:74`
defines the converter's macro as `"nvvideoconvert"` for a translation unit
that is not C++, in the branch beside the one that calls
`video_converter_element_name`. The header is included by 8 C++ sources and
7 headers and by no C source, so the line is the sample's and stays; a C
source that included the header would name NVIDIA's converter through it.

The six sources were listed by a script, comments left out: 106 places make
or find an element by a factory's name or compare a factory's name. 68 name
an element of GStreamer's own plugins. 11 are the converter's: 9 make an
element with the name the configuration chose, which is the table's default
where it names none; one, `deepstream_dsfieldmask.cpp:929`, makes one with
that name or with `dsxvideoconvert`; and one looks a converter's factory up
by the name it is given. 6 are two macros and a helper that take the name
from their caller. 5 name an element this repository registers on both
backends: `hstreambatchdemux`, twice, `videoprep`, `vpplaytracker` and
`playcropper`. 6 ask the table; the seventh place, the converter's default,
is a function that returns the entry. The rest is where the plan has it: the
12 of unit 17 are `hmpreviewisolation` and `hmgpupreviewsink` at
`PipelineApp.cpp:2639`, `:2640`, `:2643`, `:2676`, `:2677`, `:2680`,
`:2725`, `:2726`, `:2730` and `deepstream_dsfieldmask.cpp:1001`, `:1003`,
`:1006`, and unit 13's converter of messages is not in the six sources any
more: with that unit on master it is made at
`DeepStreamSampleFeatures.cpp:300`, in a file of that unit's. The classes
add up to 108: the two places of the demux are a conditional and count for
each of its two values, the table's and `hstreambatchdemux`. The four words
in a message are `DeepStreamApplicationStartup.cpp:301` since unit 11,
`configurator.cpp:560`, `:564` and `deepstream_app.cpp:1894`.

**The tests.** Four tests hold NVIDIA's side and the places that ask it,
NVIDIA-only and in the ordinary suite, and three more are a side of their
own on either backend.

- `factory_table_test` is NVIDIA's side alone: each of the six answers is
  the name its caller had, the default converter is one of the two names
  `program/VideoConverter.h` has, and a second call returns the same
  pointer.
- `factory_table_names_test` reads the six sources that ask the table: none
  spells out a name NVIDIA's side returns, as that side writes it or as the
  string it stands for, ten names in all. On NVIDIA a place that named its
  factory again would launch as it did, since the name is the same, so
  nothing but the source can tell. A string that only holds a name, as a
  message does, is another token and is not looked at.
- `factory_table_launch_test` launches the built `hstream-cli` as far as its
  graph, 14 times on x86-64 and 13 on the Jetson, where the sink that takes
  a window is not launched, with configurations it writes, in Bazel output
  trees it makes. Each launch names a recording that is not there, so it
  builds its graph and ends at the graph's first change of state.
  GStreamer's own log (`GST_ELEMENT_FACTORY`) says which factory each
  request names, in order, and the application's dump of the graph it built
  (`GST_DEBUG_DUMP_DOT_DIR`) says what each element is named. It holds: the
  demux of an unstitched batch is `nvstreamdemux` and of a stitched one
  `hstreambatchdemux`, with the tiled display off and with the tiler beside
  the demux, one demux a graph, named `demuxer`; the mask's element is
  `dsfieldmask`, named `dsfieldmask0` in `dsfieldmask_bin`, and a launch
  without the mask asks for none; the analytics element is
  `hmplayeranalytics`, named `player_analytics`, and a launch without
  analytics asks for none; the first factory a launch that prefers H.264
  asks for is `nvv4l2h264enc`, before its pipeline, and a 1280x720 archive
  is then H.264, while a launch that does not prefer H.264 asks no encoder
  for limits; the converter of a configuration that names none is
  `nvvideoconvert`; a render sink that is `nv3dsink` is given no window, so
  no display is opened, and on x86-64 one that is `ximagesink` has the
  display opened for it. The launch with `nv3dsink` is under a render sink
  (`--enable-sinks=RENDER`) on every host, the Jetson among them: it has no
  display in its environment and ends at the graph's first change of state,
  and every run of the suite on that board makes it. Two more trees have a
  plugin's file that is no plugin: a launch whose mask element is not
  registered says the bin's four lines and ends with 13, and one whose
  analytics element is not registered says the bin's `NOT_FOUND`. It plays
  no picture and opens no game. A launch takes its graph towards PAUSED, so
  it opens the host's NVIDIA device for a moment, and the H.264 answer needs
  a device that gives the encoder its limits: where it gives none the launch
  makes no pipeline and the test fails there, with the launch's output in
  the message. Until `4c2d1f27d` the test had a branch for such a device,
  which no run that passes could reach.
- `render_window_sink_test`, new in `4c2d1f27d`, gives a window to a render
  sink that has the overlay interface and no factory, a stand-in made with
  `g_object_new`, through `set_render_window_runtime`, which the runtime
  command `set-render-window` calls. `manages_its_own_window` takes a sink
  without a factory for one that is given a window, before it asks the
  table: the sink is given the window once and is exposed once, and the
  application keeps the window. An application that asked for the factory's
  name first would read a name that is not there and end by a signal; the
  checks run in a child process, so that is a failed check and no crash of
  the test. No sink the application makes is without a factory, so no launch
  holds this. It is the case for the one edit of the first list that passed
  every test.
- `deepstream_apps_parts_test` is its own side of the converter's entry and
  answers `dsxvideoconvert`, which NVIDIA's side does not: the shared bins
  report that answer, asked each time, until a choice is made, keep a choice
  and stop asking, and refuse a name no backend has. Shared bins that named
  a converter themselves fail it.
- `player_analytics_bin_test` is its own side of the analytics entry: the
  table is not asked while analytics is off or the tracker is; a factory
  nothing registers gives the bin's `NOT_FOUND` and its message; a factory
  the test registers gives an element of that factory, named
  `player_analytics`, with `configuration` and `gpu-id` set, as a floating
  reference. Before the unit no test made the element.
- `application_header_test` links the analytics bin for its header and makes
  no element: it answers the entry and nothing asks it.

**What the tests hold: two lists of single edits, each made before anything
was run.** The shared sweep made 22 mutants on December 26 at 11:06 PST: of
the whole of `DeepStreamFactoryTable.cpp` with its sixteen kinds of edit,
and of the lines the unit touched in the six sources with its fourteen. On
the encoder's line it finds nothing to edit. That tool has no edit of a
value a function returns, of a call's argument or of an initializer, which
is most of this unit: so a second list was made by rule the same minute, 21
edits of four kinds at every place. *answer*: each of the six functions of
NVIDIA's side returns a name no factory has. *other-entry*: each of the
seven calls of the table asks the entry after it in the header.
*names-itself*: each of the seven calls is the name it was before the unit.
*first-value*: the chosen converter starts as NVIDIA's name again. What was
expected of each was written down at 11:07, before the first was built at
12:46: one was expected to pass every test.

The shared tool's list, 22 edits:

| Kind of edit | Edits | Fail a test | Pass every test | The test that fails first |
| --- | ---: | ---: | ---: | --- |
| string-literal | 8 | 8 | 0 | `factory_table_launch_test` 5, `factory_table_test` 2, `player_analytics_bin_test` 1 |
| ternary-true | 3 | 3 | 0 | `factory_table_launch_test` 2, `deepstream_apps_parts_test` 1 |
| ternary-false | 3 | 3 | 0 | `factory_table_launch_test` 2, `deepstream_apps_parts_test` 1 |
| turn-comparison | 3 | 3 | 0 | `factory_table_launch_test` 2, `deepstream_apps_parts_test` 1 |
| delete-assignment | 3 | 3 | 0 | `factory_table_launch_test` 3 |
| drop-operand | 2 | 1 | 1 | `factory_table_launch_test` 1 |
| **All** | **22** | **21** | **1** | |

The list by rule, 21 edits:

| Kind of edit | Edits | Fail a test | Do not build | The test that fails first |
| --- | ---: | ---: | ---: | --- |
| answer | 6 | 6 | 0 | `factory_table_test` 6 |
| other-entry | 7 | 5 | 2 | `factory_table_launch_test` 5 |
| names-itself | 7 | 7 | 0 | `factory_table_names_test` 7 |
| first-value | 1 | 1 | 0 | `factory_table_names_test` 1 |
| **All** | **21** | **19** | **2** | |

Both lists were run on ripper with the tests at `c57b82578`, by the shared
runner: every test of an edit in a memory scope of 4 GB and inside a
container that can write to the sweep's own directory alone, after the
unedited tree had passed the five tests there. Of the 22 and the 21 edits,
21 and 19 fail a test and 2 do not build: the two that make a library both
backends compile ask another entry, which the test that is its own side does
not define, so its link stops as the paragraph above has it. One edit passed
every test, the one that was expected to: `manages_its_own_window` without
its test of the factory, `PipelineApp.cpp:684` at that commit. No sink the
application makes is without a factory, so no launch reaches it;
`render_window_sink_test` was written for it in `4c2d1f27d`. The shared tool
makes four edits of that statement. Made again at `6c0867b7b`, the list
before any run, and run with the new test alone in a container that has no
GPU's device files, the one that had passed and the one that turns the test
of the factory fail it, each at the check that the application did not end
by a signal; the other two pass it and are the launch test's, which each of
them failed in the first list. Two edits of `video_converter_element_name`
made `deepstream_apps_parts_test` end on a null pointer and not on a failed
check. The test compares names as text since `629414c19`, and run again at
that commit the two fail the check `the converter before a choice is not the
factory table's default`. The container of the two lists left the host's
device files where they are, and ripper has an NVIDIA GPU beside its Radeon.
Of the five tests, `factory_table_launch_test` starts the application, and
`deepstream_apps_parts_test` and `player_analytics_bin_test` start
GStreamer, whose scan of the plugins loads NVIDIA's: the runs of those
three, of an edit or of none, could open that device. None was traced.

**What no check holds.**

- *The link's refusal.* That a program which reaches a caller and links no
  side of the table does not link is what the linker does with an undefined
  function. It was shown once, under ROCm, and two edits of the list by rule
  end the same way under CUDA: built once more with the link's own output
  kept, each stops at an undefined reference to the entry it asks and no
  side defines, `hm::factories::PlayerAnalytics()` and
  `hm::factories::SourceBatchDemux()`. No test of the repository holds it: a
  test is a program that links.
- *A factory of the SDK that is not registered.* The launch test takes away
  the two plugins this repository builds, the mask's and the analytics
  element's, and holds what a launch says then. It cannot take one of the
  SDK's: the demux, the converter, the encoder and the 3D sink answered as
  not registered are the probe's, the same at base and head, and no test
  holds them. It would take a library preloaded into the launch, as the
  probe had.
- *The encoder's answers but two.* The launch test holds that a 1280x720
  archive that prefers H.264 is H.264 and that an archive that does not
  prefer it asks no encoder. The answers for the other sizes are the
  probe's, and on a device the manual `archive_codec_policy_gpu_test`'s. So
  is what a launch says where the device gives the encoder no limits: the
  launch test fails on such a device, and every host of this gate gives
  them.
- *The 3D sink where it is the default.* On x86-64 the launch test names the
  3D sink as the render sink and holds that it is given no window and that a
  sink that takes one has the display opened for it. Where the 3D sink is
  the renderer that nobody names, on the Jetson, the launches of "What no
  session does" show it asked for and no display opened, the same at master
  and at the merge, and no test holds that: the launch test names the sink
  there too. A picture through it was not played with this unit: the only
  display on that board is its user's desktop session, and no launch of this
  gate opens a window there.
- *A graph that plays.* The repository's tests build the graph and play no
  picture through it. The sessions and the graph launches with frames do,
  and they are this section's, not tests.
- *Twelve of the sixteen sessions.* The session comparison's page, at the
  commit this gate used, has sixteen sessions and asks this unit for every
  one. Of them four were recorded on the RTX 4090: `archive`, `bounded-run`,
  `keys` and `seek`. The twelve others were not: `backend`,
  `browser-preview`, `browser-seek`, `clean`, `desktop-camera`,
  `desktop-play`, `desktop-stitched`, `low-memory`, `mute`, `runtime-info`,
  `source-error` and `version`. So this unit has no recording under a window
  (the three desktop sessions), none into the browser's sink, none of a
  muted run, of the low-memory profile or of a source that fails, and none
  of the four launches that start no pipeline. What shows the table's
  elements in graphs like theirs is the graph launches with frames and the
  launch test, which compare a graph and not a session's records.
- *The RTX 4090's GPU runs at the pull request's pair.* This gate's
  reference run, sessions, graph launches, launches of "What no session
  does" and two manual GPU tests there are of the first pair; the second set
  of the reference run is of the fourth. The unit is the same change on it,
  but its programs are not the pull request's bytes: the base moved six
  times under them. The Jetson's build, launches, sessions and graphs are of
  the fourth pair. The unit's two commits after it, `4c2d1f27d` and
  `6a5b57c82`, change tests and two comments. The new test,
  `render_window_sink_test`, was built and run natively on the Jetson at
  `4c2d1f27d`, which is the fourth pair's head with that commit: it passes
  three times of three, with no display in its environment. The launch test
  was not run there again: one of its launches is under a render sink, which
  no launch of this work on that board has been since the fourth pair's
  runs. What the two commits change in it is nothing on that board: the
  branch that is gone was never reached there, where the device gives the
  encoder its limits, and the expectations that stay are the ones that ran
  at the fourth pair.
- *The manual tests and programs on the Jetson.* On x86-64 17 of the 18 that
  reach a changed file were built at both commits and compared, and one,
  `configurator_scoreboard_uri_test`, links at neither. On the Jetson they
  were not built.

**Measure.** The base moved three times while the gate ran and three times
more after the unit's first review round. The gate's measures are of five
pairs of commits; the two merges after the fifth pair's, the second and the
third after the round, have shorter lists of their own. The first is what
the GPU runs on the RTX 4090 measured: the base `e70cf2006`, which is unit
11's head of that morning, `8c8d15ddc`, with master `044779980`, against the
unit's commits on it: `f83f30c75` is the cut with its tests; `c57b82578`
changes one function of the launch test and nothing a build compiles;
`55d13e2ec` adds comments to the header and to the three tests that define
their own entry; `629414c19` makes two tests fail as checks where they ended
otherwise. Unit 11's head then moved, to `3c368da17`, with master
`f62785010` in it, and `57f6b5941` merges it: the second pair is `3c368da17`
against `57f6b5941`. Unit 11 was then merged, and `58419e7ba` merges master
`1f0578aa7`: the third pair. Master then moved under three of the four
shared files (https://github.com/cjolivier01/HockeyMONStream/pull/717), and
`522a61ef8` merges master `3ef00cd88`, with no conflict: the fourth pair,
master against `522a61ef8`, is what the pull request opened with, and the
Jetson's build, tests, launches, sessions and graphs are of it. The unit is
one patch on the four bases, by `git patch-id`. After that round `4c2d1f27d`
adds a test, takes a branch out of the launch test and rewords two comments,
and `6c0867b7b` merges master `4a5e6a05d`, which holds units 12, 13 and 14
of the plan by then: the fifth pair, master against `6c0867b7b`, is the last
the gate measured whole, and "The first merge of master after the unit's
first review round" below has what was measured at it. `6a5b57c82` after it
is two lines of the launch test's head, and `cbb0a25ff` the documents as
they stood then. Master then moved once more under a line this unit changed,
and `4e97f0975` merges master `8e704dbf2`: "The second merge" below has the
conflict and what was run at it. Master changed the line beside it again,
and `52c231356` merges master `dbefa2bff`: "The third merge". The head adds
these documents. Each line below names its commits.

- *Built, x86-64* (`bazelisk build --config=opt --cpu=k8 //...
  //src/apps/hstream-cli:configurator_guard`, on ripper): a base from
  nothing with no cache and then the unit, in one clone and one output root,
  every output hashed. First pair, `f83f30c75`: 8,876 of the base's 9,066
  outputs are the same bytes, 190 differ and 34 are new. The 190 are 30
  objects with their 30 dependency files, the 16 files of the four libraries
  that hold them, 46 programs and tests, and 68 runfiles manifests, which
  gain the line of the new library. Of the 46 programs and tests, the 9
  programs and 11 of the tests link one of those objects or an archive that
  holds one; the other 26 tests are linked from shared objects and have one
  that differs, or the new one, on their link line. The 30 objects are the
  six sources' in each target that compiles them (`configurator.cpp` 12,
  `PipelineApp.cpp` 4, `deepstream_app.cpp` 5, `deepstream_dsfieldmask.cpp`
  2, `deepstream_video_converter.cpp` 2, `PlayerAnalyticsBin.cpp` 2) and the
  three of the tests that define their own entry. The 34 new ones are the
  new library's and the three new tests'. Of the 848 outputs the build
  links, the 16 shared objects that are linked as a program is, the plugins
  among them, are the same bytes; 9 of the 62 programs differ,
  `hstream-cli`, `hstream-ui` and `hstream-web-job` among them. Fourth pair:
  master `3ef00cd88` and then `522a61ef8`, one after the other in the same
  root: 8,966 of the base's 9,159 outputs are the same bytes, 193 differ and
  34 are new, the first pair's names and 3 more, what a test that master
  added makes: `pipeline_scoreboard_timeline_test`, `MANIFEST`,
  `pipeline_scoreboard_timeline_test.runfiles_manifest`; the 16 shared
  objects that are linked as a program is are the same bytes there too, and
  9 of the 64 programs differ. The second and the third pair gave the
  first's numbers and names. Of the 18 manual tests and programs that reach
  a changed file and that this configuration builds, 17 were built and
  linked at the first pair beside them: 5,012 of 5,082 outputs are the same
  bytes, and the 14 objects that differ are the six sources'. The other one,
  `configurator_scoreboard_uri_test`, links at neither commit, for the same
  undefined `nppiResize_8u_C4R_Ctx`, and is compared with nothing.
- *By symbol, x86-64, ripper's objects.* The seven sources without
  optimisation and with `__LINE__` fixed, at the base and at `f83f30c75`:
  20,191 of the base's 20,197 functions have the same instructions. The 6
  that differ are the six that hold a place, `create_pipeline`,
  `create_dsfieldmask_bin`, `manages_its_own_window`,
  `default_video_converter_element_name`, `CreatePlayerAnalytics`,
  `configure_archive_codecs`, each by its call of the table;
  `create_pipeline` holds two places. The 6 that only the head has are the
  table's, 17 bytes each. The seventh place is data, the first value of
  `g_video_converter_element`, which moves from initialised data to zeroed.
  NVIDIA's six names stand as strings in the six sources' objects at the
  base, one in each, and at the head in none of them and all six in
  `DeepStreamFactoryTable.o`. On the three later pairs the same comparison
  gives the same six and the table's six: 20,191 of 20,197 functions the
  same at the second and at the third, and 20,271 of 20,277 at the fourth.
- *The optimised objects*, which are what ships, with a control between base
  and head: the base's six sources with the `#include` line alone. As they
  ship, 21 functions differ between the base and the control, and in each of
  them every instruction that differs is the same instruction with an
  immediate one higher, 206 immediates: the line numbers that messages
  print. With `__LINE__` fixed none of the base's 2,052 functions differs
  from the control's. Between the control and `c57b82578`, with `__LINE__`
  fixed, 40 symbols of 27 functions differ, in three classes. *Edited*, 5:
  the edited functions but `manages_its_own_window`, which is compiled into
  its callers. *Hold the call*, 4: `createMainLoop`,
  `recreate_pipeline_impl`, `set_render_window_runtime`,
  `capture_preview_frame_runtime`, which gain a call of
  `SinkWithItsOwnWindow()` where they compared with a constant. *Unedited*,
  18: fourteen of the application's own, `check_for_interrupt`,
  `apply_preview_overlay_state`, `inspect_element_properties_runtime`,
  `perf_cb`, `lock_current_stitching_artifacts`,
  `retire_archive_recovery_guards`,
  `archive_cleanup_target_has_pending_transaction`,
  `configure_rink_mask_preparation_pipeline`,
  `recover_stale_archive_work_files`, `log_enabled_bins`, two lambdas of
  `configure_source_preview_sinks`, a lambda of `configure_program_watch`
  and a lambda of `recover_stale_archive_work_files`, and four functions of
  header templates. Their statements are the base's, and what differs in
  their instructions holds no call of the table. GCC decides what it inlines
  over a whole file, and with one function of a file changed it decides
  otherwise in others of `PipelineApp.cpp` and `configurator.cpp`. In six of
  them one side makes a call that the other has inline or makes otherwise:
  `check_for_interrupt` has `std::mutex::lock` inline at the head and called
  at the control, and the five others differ so in a string's helper, a
  stream's, a destructor or a deallocation. The twelve others make the same
  calls at both sides and have other instructions, five of them in the same
  number of bytes. Read with the lines of the tree that name them, none of
  the 27 is on a frame's or a buffer's path: the application's own run at a
  launch, where a graph is made again, at a command, at an archive's
  recovery or from a timer, and the four of header templates are three
  destructors and the step of the random engine that names a temporary file.
  Two of them run again and again while a game plays: `check_for_interrupt`,
  a timer's callback, 1,415 bytes at the base and 1,422 at the head, and
  `perf_cb`, once a measuring interval, 4,028 and 4,023.
- *The linked program.* The application's link line has 484 objects and
  libraries at the base and 485 at `c57b82578`: NVIDIA's side of the table
  is new, and three objects stand behind it that stood earlier,
  `VideoConverter.o`, `ArchiveInterpolation.o` and
  `gst_plugin_properties.o`, which the new library reaches through the
  model. So the linker lays the same code out in another order.
  `hstream-cli` as ripper links it is 27,520,440 bytes at the base and at
  the control and 27,520,824 at the head, its code -112 bytes. Between base
  and control no function symbol has another size. Between base and head 26
  have: 21 the program's own, which are symbols of the optimised functions
  above, and 5 weak ones, header functions of which the linker keeps one
  copy. For each of the 5 the copy it keeps is one object's at both commits,
  `PipelineApp.o`'s for 3 and `configurator.o`'s for 2, compiled otherwise;
  none is another object's copy. The 46 static initialisers are the same
  functions in the same order at base, control and head. The program the GPU
  ran is monster's build of the same commits, with the same compiler and
  other SDK headers: 27,543,392 and 27,543,784 bytes, its code +112 bytes.
- *Compile command lines.* The command line of each compile action both
  commits have is the same text, options, defines and the order of include
  directories: 1,898 actions under CUDA at the first pair, where the head
  has 4 more, the new library's and its test's. At the second pair and at
  the third 1,898, each the same text, and 4 more at the head; at the fourth
  1,922 and 4. The header's target publishes no directory.
- *Tests.* The CUDA suite (`bazelisk test --config=opt --cpu=k8 //...`) on
  the RTX 4090's host, first pair, at the base and at `f83f30c75`: 434 pass
  and 8 are skipped at the base, 436 and 8 at the head, where the three more
  are the new tests. Three tests end otherwise at the two commits, and none
  is the commit's: `web_rotation_transaction_test` fails in the base's suite
  and alone passes 5 times of 5 at the base and 5 times of 5 at the head;
  `//scripts:workflow_controller_test` fails in the head's suite and alone
  passes 2 times of 3 at the base and 3 times of 3 at the head;
  `//scripts:install_scoreboard_layouts_test` runs out of time in the head's
  suite and alone passes 3 times of 3 and 3 times of 3. The unit's six tests
  pass three times of three at `c57b82578` there, and once on ripper. Second
  pair, on a loaded host, at a one-minute load of 6.41 when the base's suite
  began and 8.42 when the head's did: 434 pass, 8 are skipped and 1 fails at
  the base; 436 pass, 8 are skipped and 2 fail at the head. Three tests end
  otherwise at its two commits: `stitching_experiment_dialog_test` fails in
  the base's suite, `hstream_ui_test` and `scoreboard_selector_test` in the
  head's. Third pair, master `1f0578aa7` and `58419e7ba`, each in a clone of
  its own: 435 pass, 8 are skipped and 0 fail at the base; 437 pass, 8 are
  skipped and 1 fail at the head, and by id one test ends otherwise at the
  two: `dsfieldmask_load_existing_mask_test` passes in the base's suite and
  fails in the head's, where three authorizations it writes while a mask is
  read end in `Transaction recovery root changed while synchronizing its
  protocol marker`. Its program is the same bytes at the two commits, and
  alone it passes 5 times of 5 at master and 5 times of 5 at the merge. The
  three of the second pair were then run alone at the third, three times
  each: `hstream_ui_test` passes 3 times of 3 at master and 3 times of 3 at
  the merge, `stitching_experiment_dialog_test` 3 times of 3 and 3 times of
  3, `scoreboard_selector_test` 3 times of 3 and 3 times of 3. Fourth pair,
  master `3ef00cd88` and `522a61ef8`: 442 pass, 8 are skipped and 0 fail at
  the base; 444 pass, 8 are skipped and 1 fails at the head, and by id one
  test ends otherwise at the two: `hstream_ui_test` passes in the base's
  suite and fails in the head's, at a check of `test_pipeline_buttons` that
  waits fifty steps of 10 ms for a rotation to be applied, `Completed live
  rotation authorization must not block the UI on the game config
  transaction`. It failed at the same check in the second pair's suite. Its
  program is not the same bytes at the two commits: it is linked from shared
  objects, and its link line names the new library and three shared objects
  that hold an edited object, the shared bins', the analytics bin's and that
  of NVIDIA's sides. So it was run alone, one run at a time: it passes 3
  times of 3 at master and 3 times of 3 at the merge. The unit's six tests
  pass ten times of ten at `522a61ef8` on the RTX 4090's host, and once on
  ripper. The two manual GPU tests on the unit's path pass on the RTX 4090
  at the base and at `c57b82578`, once each:
  `archive_codec_policy_gpu_test`, which runs `configure_archive_codecs`
  against the device and so asks the encoder the table names for its limits,
  and `clip_length_test`, managed Program runs whose graph holds the mask's
  element and the default converter. The target kinds hold under CUDA at
  `522a61ef8`: of 1,372 rules a CUDA build has 1,214 and leaves out 157 as
  AMD-only and 1 by a constraint of its own; at `c57b82578`, `57f6b5941` and
  `58419e7ba` before it, 1,358 rules, 1,200, 157 and 1.
- *The reference run* (`scripts/reference_run.py measure`, one run at a
  time), RTX 4090, the base and `c57b82578` in turn. The side that goes
  first changes every round. The RTX 4090 is not this work's alone, so every
  run keeps the device's processes as `nvidia-smi` lists them at its start
  and at its end, and a pair with 300 MiB or more of another program at one
  of its four readings is spoiled: it is named, kept and left out of every
  number here. The first hold of each profile was made before that rule and
  lost one pair of its three to it; the later holds make another pair for a
  spoiled one. Standard profile, eleven pairs in three holds, two spoiled:
  over the nine clean pairs the medians are 77.413 frames a second at the
  base and 77.367 at the head, -0.06%, and by pair the head is -0.05%,
  -0.04%, -0.08%, -0.20%, -0.13%, -1.17%, +0.36%, +0.03% and +0.12% of the
  base: slower in six pairs and faster in three. Device memory above the
  level before a run, base and head by pair: 7,347 and 7,347; 7,216 and
  7,738; 7,347 and 7,347; 7,738 and 7,347; 7,347 and 7,347; 7,347 and 7,347;
  7,216 and 7,999; 7,216 and 7,216; 7,216 and 7,216 MiB. Low profile, six
  pairs in two holds, one spoiled: over the five clean pairs 68.088 and
  67.943, -0.21%; by pair -7.96%, -3.05%, +0.09%, -0.21% and +0.61%, slower
  in three and faster in two; memory 5,036 and 5,398; 5,267 and 5,407; 4,876
  and 4,876; 4,876 and 4,876; 4,876 and 4,876 MiB. The first two clean pairs
  of the low profile, -7.96% and -3.05%, ran on a loaded host, at a
  one-minute load of 4 to 15: nothing in the rule sets them aside, and they
  are in the numbers. The memory is the whole device's highest reading above
  its level before the run, so it holds what anything else took for a moment
  during a run and lacks what was there before one; the medians are 7,347
  and 7,347 MiB in the standard profile and 4,876 and 4,876 in the low one,
  and no log names what a higher value held. The script's `compare` of the
  clean pairs' runs says `within the budget` for the standard profile and
  `within the budget` for the low one. The application's own CPU seconds,
  user and system, move with the host's load and show no direction between
  the two programs: by pair the head has -7.00%, +3.83%, +0.38%, -2.90%,
  +1.39%, +9.94%, +2.53%, +13.12% and -3.90% in the standard profile and
  -3.50%, -5.21%, -1.28%, +0.52% and +0.64% in the low one. Every run
  delivers 3,597 pairs of frames. The start-up's steps of the same runs,
  over the 14 clean pairs of both profiles: the step that builds the graph,
  where the table is asked, has medians of 318 ms at the base and 317 at the
  head, and head minus base by pair runs from -218 to +390 ms with a median
  of +2, the head the faster one in 6 pairs and the slower one in 8; from
  the process's start to the first batch the medians are 5,234 and 5,331 ms,
  the differences -774 to +3,910 with a median of +125, faster in 6 and
  slower in 8. A first reference run, three runs of the base and then three
  of the head with the device read once before them, gave 77.283 and 77.314
  frames a second and 7,607 and 7,609 MiB in the standard profile, `within
  the budget`; its low profile had another task's compilers beside it. It is
  kept and is not the measure. A second set, made independently at the
  fourth pair, master `3ef00cd88` against `522a61ef8`, in turn and by the
  same rule for a spoiled pair (`refturn.sh`, `refturn.py`, `refsides.py`
  and `steps.py` over the holds `ref-s1`, `ref-s2` and `ref-l1`): standard
  profile, 7 pairs, 1 spoiled, over the 6 clean pairs medians of 76.567
  frames a second at the base and 77.206 at the head, by pair +0.01%,
  +0.62%, -9.29%, +1.75%, +0.04% and +0.07%, the third of them at a
  one-minute load of 7 to 19, and the head the faster one in 5; low profile,
  5 pairs, 2 spoiled, over the 3 clean pairs 68.667 and 68.777, by pair
  -0.37%, +0.23% and +0.09%; device memory above the level before a run
  takes the values 7216, 7239 and 7344 MiB at the base and 7216 and 7616 at
  the head in the standard profile, and 4876 at both in the low one;
  `compare` says `within the budget` for each profile. So the claim on speed
  rests on two sets, the first on an earlier base with two loaded low pairs
  in its medians, the second at the pair the pull request opened with. The
  second set's step that builds the graph: 320.5 ms at the base and 322.1 at
  the head over its 6 clean standard pairs, 314.1 and 309.5 over its 3 low
  ones, and over the 46 pairs of launches it made in turn, those nine and 37
  graph launches of nine cases, 316.2 and 320.5, head minus base +6.0 ms at
  the median, the head slower in 27 pairs and faster in 19. That step runs
  once a launch, and what the unit adds to a launch is its calls of the
  table, each the return of a constant and none for a frame. This gate's own
  14 clean pairs have the step at 318 and 317 ms, with the head the faster
  one in 6 and the slower one in 8. Neither set shows the step slower or
  faster by the unit, and nothing more is claimed of it than that.
- *Sessions* (`scripts/session_comparison.py record` and `compare`), with
  the session comparison of
  https://github.com/cjolivier01/HockeyMONStream/pull/722 at its commit
  `e53f104c1`, which was in review when they were recorded and is on master
  since December 27; the recordings are made again with the tool as merged,
  after this unit's merge. Four sessions, ten recordings a side on the RTX
  4090, the base's program and `c57b82578`'s as that host built them:
  `bounded-run`, `archive`, `keys` and `seek`. The tool's `compare` of base
  against head: of 80 recordings 77 ran to their end and are equal, 3 differ
  and 0 are set aside. `bounded-run`, `keys` and `seek` are equal, 20
  recordings each. The 3 that differ are `archive` recordings, one of the
  base's ten and two of the head's, and each differs from the 17 others in
  the place of one record among the same 68: `HSTREAM_ARCHIVE_BITRATE` comes
  after `Pipeline running` in them and before it in the others. The tool has
  no lane for that record. Its page settles an order that no lane allows by
  the base's own recordings, and the base's ten show both orders: the head's
  two are no difference of the head's. The application's whole output, every
  recording, with numbers, times, addresses, paths and the progress line's
  bar replaced, has 8 lines that only one side prints. Six are progress
  lines of single base recordings: one recording of `bounded-run` and one of
  `archive` print a second progress record, as a terminal line and as a
  record, where the other nineteen of their session print one, and a
  `**PERF` line is cut short in one recording of `archive` and in one of
  `keys`. One is GStreamer's assertion in `gst_segment_clip`, in one head
  recording of `bounded-run`; two base and two head recordings of `seek`
  print it too. The last is in two head recordings of `keys`: the Pipeline
  tab's graph record with the two cameras' video decoders numbered the other
  way round. Those numbers are GStreamer's, given in the order the decoders
  appear: over the 20 recordings the record has three texts, the first in 8
  of the base's and 7 of the head's, and they differ in those names alone.
  That record names the factory of each of its 86 nodes, the same at both:
  `hstreambatchdemux` once, `dsfieldmask` once, `nvvideoconvert` six times.
  Of what the tool's normal form reads as any value: each of the 40
  recordings of `bounded-run` and `archive` has a horizon of five seconds,
  delivers 300 pairs and renders every one; `keys` and `seek` render what
  their moment allows, 471 to 551 and 1,245 to 1,916 pictures at the base
  and 536 to 559 and 1,892 to 1,914 at the head, each recording as many as
  it counts. A first hold's forty recordings are not counted: each launch
  ended where the application reads the user configuration the tool hands
  it, which that hold did not have. They are kept apart and compared with
  nothing.
- *The graph.* A factory's name changes nothing a session prints unless an
  element is missing, so the graphs the application builds were compared, by
  its own dumps (`GST_DEBUG_DUMP_DOT_DIR`), which name every element with
  its factory's type, its name and the properties that are not at their
  defaults, and every link. The launches have frames, seven of them, three
  runs a side on the RTX 4090, the base's program and `c57b82578`'s:
  Program, Stitched, Program with an archive, with an archive that prefers
  H.264 and with pose analysis, each on a private game, and the unstitched
  batch from two configurations of their own, plain and with the tiler. The
  graph as built is the same text in each of the six runs of each launch,
  with only the addresses GStreamer prints and the launch's directory
  replaced. It holds the stitched batch's demux, `GstHStreamBatchDemux`
  named `demuxer`, in the five launches with a game and `GstNvStreamDemux`
  named `demuxer` in the two others; `GstDsFieldMask` named `dsfieldmask0`
  in the four Program graphs; `GstPlayerAnalytics` named `player_analytics`
  in the one with analytics; and `Gstnvvideoconvert`, one to seven a graph.
  The launch that prefers H.264 prints `HSTREAM_ARCHIVE_CODEC sink=sink6
  width=3840 height=2160 codec=h264` in each run. The dumps of a running
  graph, at READY and at PLAYING, hold what the moment holds: whether a
  camera's converter has its caps yet, which decoder came first, how full a
  queue is. Over the 14 of them, read as sets of lines with proxy pads'
  numbers and queue levels replaced, 8,324 lines are in every run of both
  sides, 64 change from run to run on both sides and 31 on one side, and no
  line is in every run of one side and in no run of the other.
- *What no session does.* Launches of the two programs the reference run
  measured, 23 a side, each from a configuration of its own with a recording
  that is not there, so that it builds its graph, plays nothing and ends:
  the demux of an unstitched and of a stitched batch, with the tiled display
  off and with the tiler; the mask; player analytics; a render sink that
  makes its own window, one that is given one and the default; an archive of
  1280x720, of 3840x2160 and of 7680x4320, one too large for any encoder and
  one whose size is not resolved, with H.264 preferred, and one with it not
  preferred. In 8 of them a preloaded library answers one factory as
  GStreamer answers for a factory nothing registers: the demux in three
  graphs, the converter, the mask's element, the analytics element, the
  encoder and the 3D sink. Kept for each: the status, the output, the
  factories asked for in order and the dump of the graph, 152 files a side.
  1 case is the same at base and head and 22 are the same but for the line
  numbers their messages print, 40 of them, each one higher; none differs
  otherwise. The encoder's answers at both: H.264 for 1280x720 and
  3840x2160; HEVC for 7680x4320, for the archive that is too large and for
  the one whose size is not resolved; and without the encoder `Could not
  query the selected GPU's H.264 archive limits`, status 14. What of this a
  test of the repository holds is under "The tests", and what none holds
  under "What no check holds".
- *The Jetson.* The Jetson's own build (`bazelisk build --config=opt
  --config=jetson-qt`, natively) of `//...` and `configurator_guard`, master
  `3ef00cd88` and then `522a61ef8` in one clone and one output root with no
  cache: 8,978 of the base's 9,171 outputs are the same bytes, 193 differ
  and 34 are new. The objects that differ are the six sources', 27, and the
  three tests', 3. Of the 859 outputs the build links, the 16 shared objects
  that are linked as a program is are the same bytes, and 9 of the 63
  programs differ. By symbol, the unit's sources without optimisation and
  with `__LINE__` fixed: 20,274 of the base's 20,280 functions are the same
  instruction words, the 6 that differ are the six of x86-64, and the 6 new
  ones are the table's. Optimised and with `__LINE__` fixed, 20 symbols of
  18 functions differ, of 1,721: five edited functions, the four that hold
  the call on x86-64, and nine whose statements are the base's: seven of the
  application's own, `inspect_element_properties_runtime`, `vic_refusal`,
  `archive_cleanup_target_has_pending_transaction`,
  `is_preview_overlay_command`, `configure_rink_mask_preparation_pipeline`,
  `log_enabled_bins` and a lambda of `configure_source_preview_sinks`, which
  run at a launch, at a command or at an archive's cleanup, and two
  destructors of header templates. No control was built there, where a build
  stops the host's GPU jobs for as long as it runs: that the `#include`
  alone changes no optimised function is x86-64's. The unit's six tests pass
  in that build at `522a61ef8`. The launches of "What no session does", 23 a
  side: 1 the same and 22 the same but for line numbers, 42 of them, each
  one higher. Three of those launches render: one names the 3D sink, one
  names no sink and one asks for `ximagesink`. On the Jetson each of the
  three asks for `nv3dsink`, its graph as built has `GstNv3dSink` named
  `sink_sub_bin_sink1`, and no display is opened, at master and at the merge
  alike; with that factory answered as not registered no graph is built, at
  both. Sessions there, with the tool at `e53f104c1` and the two programs
  `56e0e1a855bd` and `d8088911199d` (the first twelve digits of their
  SHA-256): `bounded-run`, four recordings a side, and `keys`, three a side.
  Of the 14 recordings 13 ran to their end and are equal, 0 differ and 1 is
  set aside. The one set aside is the base's first recording of
  `bounded-run`: the engine cache of these launches lacked the detector's
  engine, the application built it in that launch, and the timed run ended
  before a picture. The tool sets such a recording aside; a fourth recording
  a side was made for it, so that three of the base's ran. The application's
  whole output has 9 lines that only one side prints, each of them a line of
  that recording. The seven recordings of `bounded-run` that ran deliver 300
  pairs each and render each pair; `keys` renders 59 to 87 pictures at the
  base and 80 to 86 at the head, each recording as many as it counts. The
  graph launches with frames that have no window, three runs a side: Program
  into the discard sink, and the unstitched batch plain and with the tiler.
  The graph as built is the same text in each of the six runs of each
  launch; Program's holds `GstHStreamBatchDemux` named `demuxer` and
  `GstDsFieldMask` named `dsfieldmask0`, and the two others hold
  `GstNvStreamDemux` named `demuxer`. The launch with the tiler ends with 13
  at both sides, in each run: its graph is built and dumped, and then the
  tiler refuses the reduction of 7680x4320 to 256x144, which is more than
  the sixteen to one VIC scales by. Over the 6 dumps of a running graph
  2,694 lines are in every run of both sides, 64 change from run to run on
  both sides and 24 on one side, and no line is in every run of one side and
  in no run of the other. GStreamer's discoverer, which the application asks
  on the Jetson for each chapter's bit depth, writes 28 dumps of its own
  pipelines beside Program's three: read the same way they hold 3,974 lines
  in every run of both sides, 119 and 121 that change from run to run, and
  none of one side alone. Not run on the Jetson: the session `seek` and a
  graph that plays into the render sink. Both launch into the 3D sink, which
  makes its own window, and the only display on that board is its user's
  desktop session. What stands in their place is the launches above, in
  which the sink is asked for and stands in the graph as built with no
  display opened, and the two sessions recorded there. Neither a reference
  run nor an archive is made on the Jetson.
- *The first merge of master after the unit's first review round*: master
  `4a5e6a05d` against `6c0867b7b`, the fifth pair. The round's commit before
  it, `4c2d1f27d`, is tests and comments: it adds `render_window_sink_test`,
  takes a branch out of the launch test, and rewords the first comment of
  `DeepStreamFactoryTable.cpp` and one of the launch test's. Of the 16 files
  of the fourth pair's patch 13 are that patch here, file by file;
  `DeepStreamFactoryTable.cpp`, `src/apps/hstream-cli/BUILD.bazel` and
  `FactoryTableLaunchTest.py` hold the round's changes, and
  `RenderWindowSinkTest.cpp` is new. *x86-64*, ripper, master and then the
  merge in one clone and one output root with no cache: 9,070 of the base's
  9,295 outputs are the same bytes, 225 differ and 40 are new. What differs
  is the first pair's names, with the application's test library's 2
  archives under the names Bazel gives a library that is linked whole, as
  master links that one now, and 35 outputs of ten tests that master added
  since and that link what the unit changes: `archive_encoder_io_mode_test`,
  `backend_identity_main_loop_test`, `browser_session_application_test`,
  `browser_session_test`, `deepstream_sample_features_test`,
  `pipeline_scoreboard_timeline_test`, `sample_feature_hooks_test`,
  `sample_features_in_library_test`, `sample_features_in_program_test` and
  `sample_features_in_static_library_test`. The 40 new ones are the first
  pair's and the 6 of `render_window_sink_test`. The 18 shared objects that
  are linked as a program is are the same bytes, and 9 of the 64 programs
  differ. The unit's seven sources have 29 objects that the fourth pair's
  merge and this one both build: those of four sources are the same bytes at
  the two, `deepstream_dsfieldmask.cpp`, `deepstream_video_converter.cpp`,
  `PlayerAnalyticsBin.cpp` and `DeepStreamFactoryTable.cpp`, and those of
  the three sources that master changed are not, `PipelineApp.cpp`,
  `configurator.cpp` and `deepstream_app.cpp`. This merge builds four more,
  in `deepstream_sample_features_test` and `sample_feature_hooks_test`,
  tests that master added and that compile two of the sources. Without
  optimisation and with `__LINE__` fixed, 20,262 of the base's 20,268
  functions have the same instructions; the 6 that differ and the 6 that are
  new are the first pair's by name. The command line of each of the 1,980
  compile actions both commits have is the same text, and the head has 6
  more. The target kinds hold under CUDA: of 1,394 rules a CUDA build has
  1,236 and leaves out 157 as AMD-only and 1 by a constraint of its own.
  *The CUDA suite* on the RTX 4090's host, master and the merge each in a
  clone of its own: 456 pass, 8 are skipped and none fails at master; 459
  pass, 8 are skipped and 1 fails at the merge. By id one test ends
  otherwise at the two: `hstream_ui_test` passes in the base's suite and
  fails in the head's, and the four more of the merge are the unit's new
  tests. It fails there at a check that waits a bounded time;
  "`hstream_ui_test`" below has every run of it and what was measured. The
  unit's seven tests pass ten times of ten at `6c0867b7b` there, and ten
  times of ten at `6a5b57c82`, which adds two lines to the launch test's
  head and nothing else. *ROCm*, rocky, master and then the merge in one
  clone and one root with no cache: 8,763 of the base's 8,788 outputs are
  the same bytes, 25 differ, by the fourth pair's names, and 1 is new; the
  40 programs and the 14 shared objects that are linked as a program is are
  the same bytes; the command line of each of the 1,656 compile actions is
  the base's; of 1,394 rules a ROCm build has 1,064 and leaves out 330 as
  NVIDIA-only; the three tests pass. *The Jetson* was not asked again for
  the merge. Master's 74 paths since the fourth pair's master include five
  of the unit's files, `src/apps/apps-common/BUILD.bazel`,
  `src/apps/hstream-cli/BUILD.bazel`, `PipelineApp.cpp`, `configurator.cpp`
  and `deepstream_app.cpp`, and none of the six files the unit adds, so its
  build, launches, sessions and graphs stand as the fourth pair's. One thing
  was built and run there after it: the new test, at the round's commit on
  the fourth pair's head, where it passes three times of three.
- *The second merge*, of master `8e704dbf2`, in `4e97f0975`. Master had
  moved by 29 paths (https://github.com/cjolivier01/HockeyMONStream/pull/744
  and https://github.com/cjolivier01/HockeyMONStream/pull/745), among them
  `PipelineApp.cpp`, where it adds 15 lines and none is this unit's, and a
  new test rule in `src/apps/apps-common/BUILD.bazel`. One path conflicts,
  `AGENTS.md`: master changed the paragraph on `WebPreviewTarget.*` and this
  branch the line after it, where it dated two counts. The merge has
  master's line and the branch's line, each whole; of the 3,066 paths of its
  tree the other 3,065 are what `git merge-tree` writes. The builds, the
  comparisons, the suites and the tests above stay the fifth pair's, the RTX
  4090's GPU runs the first pair's, and the second reference set and the
  Jetson's gate the fourth's. At this merge these were run, at the merge
  alone where no base is named. *ROCm*, rocky: `//...` and the streaming
  launcher build; of 1,398 rules a ROCm build has 1,066 and leaves out 332
  as NVIDIA-only; of that build's 470 tests 386 pass and 84 are skipped.
  *x86-64*, ripper: `//...` with the 19 manual rules that reach a file of
  the unit's, the first base's 18 and `sample_features_in_guard_test`,
  builds 1,120 of 1,121 targets; the one is
  `configurator_scoreboard_uri_test`, which links at neither commit of the
  first pair either, with the same message, an undefined
  `nppiResize_8u_C4R_Ctx`. The seven sources without optimisation and with
  `__LINE__` fixed, master against the merge: 20,263 of master's 20,269
  functions have the same instructions, the six that differ are the fifth
  pair's by name, and the six that are new are the table's. Of 1,398 rules a
  CUDA build has 1,240 and leaves out 157 as AMD-only and 1 by a constraint
  of its own. Six of the unit's seven tests pass ten times of ten there; the
  seventh, `factory_table_launch_test`, starts the application, which
  reaches a GPU, and passes ten times of ten on the RTX 4090's host. Of the
  14 test rules that name a file of master's change among their own inputs,
  7 reach a source or the header of the unit's: the six that are not manual
  pass at the merge (`browser_session_application_test`,
  `configurator_scoreboard_test`, `deepstream_sample_features_test`,
  `pipeline_graceful_stop_test`, `plugin_property_yaml_parser_test`,
  `sample_feature_hooks_test`), and the manual one is the test that does not
  link. *The CUDA suite*, once, at the merge, on the RTX 4090's host: of 470
  tests 462 pass and 8 are skipped, and none fails; `hstream_ui_test` passes
  in it. Against the fifth pair's suite at its merge it has 2 more tests,
  master's `web_preview_target_resume_test` and
  `runtime_worker_storage_test`, and one test ends otherwise,
  `hstream_ui_test`, which failed there. No reference run and no sessions
  were made again: what is said of them above stands, as of `6c0867b7b`.
  Nothing was built or run on *the Jetson* at this merge.
  `docs/gpu-backend-provenance.md` is made again by its script at this
  merge: one count of the merged file changes, the lines of
  `PipelineApp.cpp`, by the 15 lines master added there without making the
  report again; by its script the report differs between master and the
  merge in 3 counts, each by the one `#include` line the unit adds to a
  file.
- *The third merge*, of master `dbefa2bff`, in `52c231356`. Master had moved
  by 260 paths (https://github.com/cjolivier01/HockeyMONStream/pull/752,
  https://github.com/cjolivier01/HockeyMONStream/pull/722 and
  https://github.com/cjolivier01/HockeyMONStream/pull/748) and had changed
  the line beside this unit's in `AGENTS.md` once more: the same conflict,
  resolved the same way, with master's line and the branch's line, each
  whole; of the 3,288 paths of the merge's tree the other 3,287 are what
  `git merge-tree` writes. Of the files this branch changes master changed
  three, all documents. It changed none of the unit's sources or tests and
  neither of the two build files the unit changes; it changed one header
  that four of the unit's sources read, `deepstream_dsfieldmask.h`. Run at
  it, on ripper, in the root that holds the second merge's build:
  `hstream-cli` and the unit's seven tests build. The seven sources without
  optimisation and with `__LINE__` fixed, at master and at the merge: the
  objects of three are the same bytes as at the second merge, at each side
  (`DeepStreamFactoryTable.cpp`, `PlayerAnalyticsBin.cpp` and
  `deepstream_video_converter.cpp`), and those of the four that read the
  header are not (`PipelineApp.cpp`, `configurator.cpp`,
  `deepstream_app.cpp` and `deepstream_dsfieldmask.cpp`). By symbol, master
  against the merge, 20,263 of master's 20,269 functions have the same
  instructions, the six that differ are the fifth pair's by name, and the
  six that are new are the table's. The unit's tests were built at this
  merge; the six that need no device pass once there, each inside the
  container with no GPU device in reach, and the seventh was not run again:
  at the second merge six of them pass ten times of ten there and the
  seventh on the RTX 4090's host. Nothing else was run at this merge, and
  the provenance report was not made again: master changed none of the three
  sources whose counts the unit changes.
- *What shows what.* That the application does what it did: the unoptimised
  comparison, the suite, the sessions, the graphs and the launches. That it
  is as fast: the reference run and the start-up's steps, both in turn.
- *Whose text.* The residue script's rows for the unit's new sources at
  `6c0867b7b`, each against the pinned commit and three earlier releases:
  `FactoryTable.h`, 45 lines, has no base, 0 lines in a base, 0 elsewhere in
  9.2, 0 in an earlier release only, 9 of its first commit and 0 of later
  commits; `DeepStreamFactoryTable.cpp`, 35 lines, has no base, 0, 0, 0, 22
  and 0; and the test that `4c2d1f27d` adds, `RenderWindowSinkTest.cpp`, 132
  lines, is measured against its closest file, a sample's
  `deepstream_transfer_learning_app_main.cpp`: 5 of its code lines are
  counted in that file and 9 elsewhere in 9.2, 0 in an earlier release only,
  89 of its first commit and 0 of later commits. The measure empties
  strings, and the lines it counts in the release are seven `#include`
  lines, `int main(int argc, char** argv) {`, `gst_init(&argc, &argv);`, two
  closing braces and three statements that write a string to `std::cerr` or
  `std::cout`: lines that any such program has. The two sources of the seam
  hold no line of a release's text, and none of the three carries NVIDIA's
  notice. `docs/gpu-backend-provenance.md` is made again by its script: by
  the script 3 line counts are one higher at the second merge than at master
  `8e704dbf2`, and "The second merge" has the one count that the merged file
  had short.

**`hstream_ui_test`.** The desktop's test did not pass in 5 of this gate's
19 whole runs of it at a merge of this unit, and passed in each of 20 at a
base. By what was measured no statement of this change runs in that test; a
run of it gets one shared object more. With a second set of runs, made
independently, it is 5 of 27 at a merge and 1 of 27 at a base; and in trees
that do not hold this change the test did not pass in 7 of 74 runs on that
host since December 25, 16:00 PST.

*The runs.* At a merge: 3 of 6 suites and 2 of 13 runs alone did not pass.
At a base: 5 suites and 15 runs alone, and each passed. If the two sides
failed alike, a split this far to one side would have a chance of 0.020
(Fisher's exact test, one-sided). The 5 failures are at four checks, and
each of the four follows a wait of a bounded time or one pass of the event
loop: `Completed live rotation authorization must not block the UI on the
game config transaction` in the second and the fourth pair's suites;
`Pipeline exit during rejection rollback must unwind restored predecessor
authority` in the fifth pair's suite; `Reset Controls during playback should
restore every changed control on both previously tunable boxes`, of
`test_camera_controls`, in the first of three runs alone in turn at the
fifth pair; and `A real double-click on a ready GPU preview should focus it
across the HStream app area` in one of the eight runs below. In each of the
two runs that failed alone the window is late once, at that step. The reset
of the camera's controls begins 307 ms after the acknowledgement before it
and is staged in 571 ms, where the 15 kept logs that pass the step have 7 to
11 and 265 to 315 ms; the check gives the runner 50 polls of 10 ms, and they
are over before the reset is handed to it. And the window logs its focus
mode 53 ms after the runner's echo, where the 18 other kept logs have 13 to
17 ms. Up to its failure each of those two logs has the lines of a passing
run, text for text.

*Eight runs with what is not the commit made equal or crossed*: the fifth
pair's master and merge, alone, one at a time and in turn, the order
alternating, in two clones whose names have one length, each side twice in
each. In the table, load is the one-minute load over the whole run and
pressure the highest share of ten seconds in which some task waited for I/O,
in percent (a sampler's line every five seconds). Before, reset, sent and
live are the camera step's times in ms: from the acknowledgement before the
reset to the reset's first line, then to its last staged line, then to the
runner's first echo, then to its last answer. The order is the one in which
the runner is handed the tracker's and the rotation's groups after the
tone's. Late is how many of a thousand steps between two of the window's own
log lines take 30 ms or more over that step's median across the kept logs,
of about 12,307 steps a run.

| Run | Side, clone | Result | Load | Pressure | Before | Reset | Sent | Live | Order | Late |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| q1b | master, `uiA` | passed, 513.6 s | 1.8 to 9.5 | 28.6 | 10 | 298 | 36 | 107 | tracker, rotation | 7.9 |
| q1m | the merge, `uiB` | passed, 519.3 s | 2.2 to 5.7 | 10.1 | 7 | 273 | 171 | 238 | rotation, tracker | 14.6 |
| q2m | the merge, `uiB` | passed, 505.9 s | 2.3 to 3.6 | 16.2 | 8 | 270 | 33 | 110 | tracker, rotation | 6.7 |
| q2b | master, `uiA` | passed, 507.8 s | 2.6 to 5.1 | 4.2 | 7 | 283 | 35 | 171 | tracker, rotation | 7.2 |
| q3b | master, `uiB` | passed, 585.0 s | 3.1 to 7.7 | 59.8 | 7 | 288 | 177 | 244 | rotation, tracker | 14.4 |
| q3m | the merge, `uiA` | FAILED, 306.9 s | 2.5 to 4.8 | 1.3 | fails before the step | | | |  | 7.6 |
| q4m | the merge, `uiA` | passed, 509.3 s | 1.9 to 4.4 | 2.1 | 7 | 267 | 177 | 246 | rotation, tracker | 10.2 |
| q4b | master, `uiB` | passed, 509.7 s | 2.4 to 3.9 | 7.5 | 11 | 282 | 27 | 98 | tracker, rotation | 10.1 |

Nothing in the runs that pass separates the sides. The camera step has two
shapes at both: the tracker's group before the rotation's in 3 of master's
runs and 1 of the merge's that reach it, and the rotation's first in 1 and
2, with the runner's first echo then near 175 ms where it is near 30. Over
every kept log of the test on that host that reaches the step, this unit's
and the other units', the second set counts the rotation's group first in 7
of 18 runs at a head and in 6 of 20 at a base: the order is no head's
property. The window is late at 9.9 of a thousand steps at master and at 9.8
at the merge, on average; the run that failed is among the least late. The
runs that pass take 513.6, 507.8, 585.0, 509.7 s at master and 519.3, 505.9,
509.3 s at the merge.

*A second set, made independently.* At the fourth pair, a suite and two runs
alone a side and one run at the merge under a library that logs the table's
calls: 4 of 4 pass at the merge and 3 of 3 at the base. Then four runs alone
a side, the fifth pair's master and `cbb0a25ff`, in turn: the head's four
pass, in 516.3, 508.4, 513.1 and 505.8 s, and of master's four three pass,
in 516.8, 508.4 and 584.1 s, and one does not: its own log's last line is
322 s after its first, and the run is ended after 1,092.7 s. So a run alone
has failed at a base too, and in the runs made alike, this gate's crossed
eight and those eight, each side passes 7 of 8. With both sets, 5 of 27
whole runs did not pass at a merge and 1 of 27 at a base; by the same test
that is 0.096.

*In trees that do not hold this change*, on the same host, counted from the
Bazel logs that the plan's other units kept of their own gates (counted
2026-12-27 04:28 PST): from December 25, 16:00 PST, 67 runs of the test
passed and 7 did not, of 74; 5 of the 58 in suites and 2 of the 16 alone.
Before that hour 35 of 35 passed.

*What of the change runs in the test.* This was measured in the second set.
The test starts no `hstream-cli`: in a whole run at `cbb0a25ff` under a
preloaded library that writes a line as each process loads it (the run
passes, in 810 s), 472 processes load it 692 times, under 23 names: the
test's own program, its stand-in programs, the process guard, `hstream-job`
twice, and small tools, those of the test's wrapper among them. The guard
and `hstream-job` are the same bytes at master and at the merge. The same
library counts the calls of the table's six functions: none, in any of those
processes, and none in the 426 processes of such a run at `522a61ef8` on the
RTX 4090's host. Every statement the unit edited is a call of the table, so
no edited statement ran; its one other edit is the first value of
`g_video_converter_element`, which is data. Which files differ was read in
another run at `cbb0a25ff`, under a tracer, which ends the test at its
stop-protocol checks: of the 548 files that run's 65 processes map as code
or execute in its 26 s, three shared objects have other bytes at master than
at the head, `libdeepstream_apps_bins.so`, `libdeepstream_apps_common.so`
and `libplayer_analytics_bin.so`, and the head alone has the table's
library. The test's program differs too, by the one library more it names:
of its 3,235 functions 3,222 have the same instructions, and the other 13
differ in the address of a slot of the dynamic section and nothing else. In
the three objects 3 of 44, 12 of 215 and 1 of 52 functions differ as linked:
three hold a call of the table, two read or write the converter's variable,
which the unit moved, at its new address, six differ in line numbers alone
and five in the place of a jump table. A whole run maps more than those 26 s
show, so the names were read in every ELF file of the test's runfiles, 318,
and of the build's output tree, 891. Among the runfiles
`libcamera_experiment_source.so` alone names a function of the four objects
from outside them, 9 functions; in the output tree two more libraries and 25
other tests' programs do, and none of those is among the runfiles. From
those 9 functions, three of the 16 that differ can be entered at all, on one
chain: `create_multi_source_bin`, `video_converter_element_name()`,
`default_video_converter_element_name()`, which ends in
`hm::factories::DefaultVideoConverter()`. The chain's end was never called
in the whole run above. And under gdb, with a breakpoint on each of the 357
function symbols of the four shared objects, set once they are loaded, a run
at the head enters 16 of them in the 448 s before it ends at a failed check
of its own: the C runtime's finalisers, 12, and 4 destructors of library
templates, which are the same instructions at both sides. This gate compared
the three edited sources' objects as shipped on the RTX 4090's host, master
`8e704dbf2` against the second merge: 96 of 105 functions have the same
instructions, 9 differ and the 6 new ones are the table's. Its own count
under gdb did not finish and is no measurement: its breakpoints were set by
name, a name of GCC's local copies of library templates is in many of the
test's objects, and the test under it printed no line of its own.

*The loader.* The test's program has 520 shared objects at master and 521 at
the merge. Over 1,000 starts a side in turn that end at `main`'s first
check, a start of the merge's program takes 1.400 million cycles more in the
loader at the median of the differences, 0.34 ms, once a run (their
quartiles are -7.955 and +10.723 million, and the merge is the higher in 545
of the 1,000); the table's library alone costs a process that loads nothing
else 19.9 thousand cycles.

*Two more whole runs at master*, `8e704dbf2`, alone, one after the other in
one new clone: both pass, in 598.9 and 643.3 s, where the eight's passing
runs take 505.9 to 585.0 s. The highest I/O pressure over each run is 38.5
and 71.7, the load 3.3 to 11.8 and 4.0 to 12.7, and the window is late at
32.4 and 37.2 of a thousand steps, where the eight have 6.7 to 14.6. So a
window that is late at more than twice as many steps as in any of the eight
still passes. What the disk does to the test's bounded waits was not
measured call by call. A tracer on the stand-in runner ends the test: under
`strace -f` it stops at its stop-protocol checks after 19 s, twice of two,
and those two are no runs of the test.

In the two failures that were timed, the two alone, the window is late once,
at the step of a check that waits a bounded time or one pass of the event
loop. The three in suites are named above by their check, and the base's one
is a run that went silent. The test goes to the owner with these counts.

**The gate under ROCm.** The plan's row for this unit says "AMD gate: None",
and the row stays as the plan had it. It does not hold for two of the seven
places. `PlayerAnalyticsBin.cpp` is the one source of
`:player_analytics_bin`, a library with no kind that a ROCm build has
compiled since before the plan was written. `deepstream_video_converter.cpp`
is a source of `:deepstream_apps_bins`, which a ROCm build compiles since
[unit 9](#unit-9-split-deepstream_apps_common) split it off
`deepstream_apps_common` on December 26, 2026; before that unit no ROCm
build compiled it. So this unit changes what a ROCm build compiles and what
three of its tests are, and it was measured as a unit that does.

A ROCm build (`bazelisk build --config=opt --config=rocm`) of `//...` and
`hstream-cli-streaming` on rocky, master `3ef00cd88` and then `522a61ef8`,
one after the other in one clone and one output root, with no cache, every
output hashed: 8,747 of the base's 8,772 outputs are the same bytes at the
head, 25 differ and 1 is new. The 25 by name: the objects of the two
sources, `deepstream_video_converter.o` and `PlayerAnalyticsBin.o`, each
with its position-independent twin; the objects of the three tests that
define their own entry, `DeepstreamAppsPartsTest.o`,
`PlayerAnalyticsBinTest.o` and `ApplicationHeaderTest.o`; the dependency
files of those seven; the two libraries, `libdeepstream_apps_bins` and
`libplayer_analytics_bin`, each as an archive, as a position-independent
archive and as a shared object with its link under `_solib_k8`; and the
three test programs. The new one is the licence check's mark for the
header's target.

Of the 807 outputs that build links, the 40 programs and the 14 shared
objects that are linked as a program is are the same bytes: `hstream-cli`,
`hstream-cli-streaming` and `hstream-ui` among the programs, and among the
shared objects the two plugin files, `libgsthstreamvideoprep.so` and
`libgstdsxvideoconvert.so`, and the batch library. The elements a ROCm build
registers from libraries are among the 490 outputs under `src/gst-plugins`,
and each of those is the same bytes. Of the 432 libraries' shared objects
the two above differ, and of the 321 tests the three. The command line of
each of the 1,652 compile actions is the base's. The target kinds hold: of
1,372 rules a ROCm build has 1,061 and leaves out 311 as NVIDIA-only.
`cquery` names the three tests as what reaches the header's target under
ROCm, and nothing else. The three tests pass at `522a61ef8` under ROCm;
every other test's program is the same bytes at both commits.

The three pairs before gave the same 25 names, with 8,648 of 8,673 outputs
the same bytes: the first base `e70cf2006` against `55d13e2ec`, unit 11's
head `3c368da17` against `57f6b5941`, and master `1f0578aa7` against
`58419e7ba`. On the first the whole ROCm test set was run, `//...` on ripper
at the base and at `c57b82578`: 377 pass and 66 are skipped at the base; 376
pass, 69 are skipped and 1 fails at the head. The three more that are
skipped are the unit's new tests, which are NVIDIA-only. The one that fails
is `//src/libs/stitching:scoreboard_selector_test`: its HTTP fixture got no
answer to a POST. Its program is the same bytes at both commits, and alone
it passes 5 times of 5 at the base and 5 times of 5 at the head.

Before those four a first pair, the first base against `f83f30c75`, was
built on rocky in a shell whose `LD_LIBRARY_PATH` Bazel hands to actions. It
is a pair of its own, in one root, with the same 25 names, and nothing made
in that shell is compared with anything made outside it. The builds that
showed the link error above were made in it too, the control with them.

Not done here: no AMD side of the table is written, and nothing a ROCm build
ships asks it. The plan gives
[unit 22](#unit-22-the-application-links-for-amd) the application's sources
with AMD sides that refuse by name, and the application does not link for
AMD without a side of this table, so one is written there. The plan names
units 24 and 25 as the ones this unit unblocks: the answers for a ROCm graph
are theirs. `hmpreviewisolation` and `hmgpupreviewsink` stay in the shared
files until unit 17 moves the code that names them, and the converter of
messages until unit 13.

### Unit 16: model preparation and the sampler

Built. It is a cut of `PipelineApp.cpp` and `configurator.cpp`. Files:
`ModelPreparation.h`, `DeepStreamModelPreparation.cpp` and
`DeepStreamLowMemoryDetector.cpp`, new, beside `PipelineApp.cpp` in
`src/apps/hstream-cli`; `PipelineApp.cpp`, `PipelineApp.h`,
`configurator.cpp` and `Int8FrameSampler.h`; `LowMemoryDetectorTest.cpp`,
`ModelPreparationTest.cpp` and `ModelPreparationLaunchTest.py` with their
targets; and the library `deepstream_low_memory_detector` in that package's
`BUILD.bazel`.

**The seam** is one header, `ModelPreparation.h`: five functions, one struct
and one abstract class of `hm::application`. It names `absl::Status`,
`absl::StatusOr`, `YAML::Node`, `std::filesystem::path` and `std::function`,
declares the application's context without its members, and names nothing of
TensorRT, CUDA or the SDK. Five functions of `PipelineApp.cpp` ask it:
`configureInstances`, `createPipelines`, `run`, `event_thread_func` and
`main`. One of `configurator.cpp` does: `apply_gpu_memory_profile`.

| In the header | What the application's file asks | NVIDIA's side |
| --- | --- | --- |
| `struct ModelPreparation` | What the one call is given beside the pipeline. `cancelled`: whether the launch has been told to stop. `announce`: says what is being prepared as the launch's start-up stage. `recorded_tracks`: whether the launch replays recorded tracks | Reads the three |
| `PrepareModels(pipeline, config_directory, preparation)` | To prepare the models the launch's pipeline names. One call in each preparation pass; it returns a status | The two calls that were there, in their order: `PrepareTensorRtModelCache`, with `TensorRtGpuName` as its name provider, then `PreparePlayerModelCache`. An error of the first ends the call before the second |
| `ReleasePreparedModels()` | To let go of what the preparation holds while the pipeline's models initialise | `ReleaseTensorRtModelCacheLocks()` |
| `LowMemoryDetectorFile(detector, bundled)` | Which inference file the low-memory profile takes in place of the detector's, or none | The loop that was there: for a bundled detector's `NAME.yaml`, `NAME_fp16.yaml` in the same directory, and none for any other file |
| `class FrameSampler`: `complete()`, `Finish()`, a virtual destructor | The sampler the application holds | `hm::pipeline::Int8FrameSampler`, which is `final` and derives from it |
| `CreateFrameSampler(app, game, output, duration_ns, count, width, height)` | The sampler of a launch with `--int8-sample-output`, or why there is none | `Int8FrameSampler::Create` with the seven arguments |
| `VerifyFrameSamples(directory)` | What `--int8-sample-verify` answers | `Int8FrameSampler::Verify` |

**The row's six places**, found by their content at `f8aa9b789`. The count
holds: two names, and four calls on the sampler, two of them static.

| Place at `f8aa9b789` | Name or call | Where it is now |
| --- | --- | --- |
| `PipelineApp.cpp:1688`, `configureInstances` | the type `hm::pipeline::TensorRtModelCacheOptions` | `PrepareModels` |
| `:1693`, the same block | the name `hm::inference::TensorRtGpuName`, handed to the preparation as its name provider | `PrepareModels` |
| `:2029`, `createPipelines` | the static call `Int8FrameSampler::Create` | `CreateFrameSampler`, called at `:2016` |
| `:4450`, `run` | the call `int8_frame_sampler_->Finish()` | the same text at `:4437`, a call through `FrameSampler` |
| `:9365`, `event_thread_func` | the call `int8_frame_sampler_->complete()` | the same text at `:9352`, a call through `FrameSampler` |
| `:10926`, `main` | the static call `Int8FrameSampler::Verify` | `VerifyFrameSamples`, called at `:10913` |

Seam 4 also counts four calls that an AMD side answers. The call of
`PrepareTensorRtModelCache` (`:1691`) is the first half of `PrepareModels`.
The two calls of `ReleaseTensorRtModelCacheLocks` (`:4404` and `:4443`) are
calls of `ReleasePreparedModels`, at `:4391` and `:4430`. The call of
`CheckDetectorPreprocessing` (`:3176`, now `:3163`) is as it was.

**Where the plan was wrong.** The table under [the order](#the-order) and
the list of the seams' interfaces are kept as the plan had them. Row 16's
count holds. Three things were built otherwise than the row and item 4 of
the interfaces say.

- *The one call returns a status, not "what the detector's bin needs".* What
  the detector's bin needs is two keys of each inference section,
  `config-file` and `model-engine-file`. The model cache writes them into
  the launch's pipeline document, which the call is given, and the
  application's parser reads the document into the detector's configuration
  right after the call, as it did. A struct of the two paths would be a
  second copy of what the parser reads. So the result names nothing of
  NVIDIA's because it names nothing but how the call ended: `absl::Status`.
- *"The preparation calls become one" is one call and a release.* The block
  of `configureInstances` prepared the inference engines and then the player
  models, under one signal guard and one start-up stage, and both are
  NVIDIA's side of the one call. The player models' preparation carries no
  NVIDIA kind by its target; what it does is NVIDIA's all the same (it runs
  the native TensorRT builder), and a call left in the shared file could not
  be answered otherwise by an AMD side without one more cut after unit 22.
  The release is asked at two other times, when the pipeline has its models
  and at the end of a preparation pass however the pass ends, so it is a
  second function and not a part of the call.
- *The profile asks for a file, not for a precision.* The row has the
  profile ask "which detector precision it takes". The profile replaces one
  inference file by another, and the precision is in the file's name. So the
  question is which file the profile takes, and no answer leaves the
  detector's file as it is.

The preprocessing check is not behind this seam. It is a call an AMD side
answers through its own header, `apps-common/DetectorPreprocessingCheck.h`,
which unit 9 gave a target a ROCm build can name.

**The kept difference** is choice 7's fourth: FP32 on AMD where NVIDIA's
low-memory profile takes the FP16 detector. It was decided in
`apply_gpu_memory_profile`, `configurator.cpp:4939-4948` then as at
`f8aa9b789`: under the low profile, where no layer above the structural file
set `pipeline.primary-gie.config-file`, a loop over the bundled detectors'
names replaced `NAME.yaml` by `NAME_fp16.yaml`. The shared file now asks
`LowMemoryDetectorFile` and assigns the file it is given, if it is given
one. NVIDIA's side is that loop, which returns where it assigned. It is a
function whose answer is a backend's, as unit 11 kept its three, and not a
branch of the shared file by backend. The one new branch of the shared file,
whether a file was answered, is taken both ways by NVIDIA: a bundled
detector as shipped gets its FP16 file, and any other file gets none.

**What moved**, by line at `f8aa9b789`:

| Lines | What | Where it is |
| --- | --- | --- |
| `PipelineApp.cpp:1688-1706`, 19 | The block of `configureInstances`: the two option structs, their callbacks and the two preparation calls | The body of `PrepareModels` |
| `configurator.cpp:4942-4947`, 6 | The loop of `apply_gpu_memory_profile` over the bundled detectors' names | The body of `LowMemoryDetectorFile` |

By tokens, with comments left out and strings kept, the block's 213 tokens
stand in `PrepareModels` (160 tokens) but for eleven differences. Seven are
what the call is given in place of what the block read: the two tests of
cancellation are `preparation.cancelled`, the two `config["pipeline"]` are
the parameter `pipeline`, the two directories of the structural file are
`config_directory`, and the test of the replay's mode is
`preparation.recorded_tracks`. Three are the announcement: `emit_ui_startup`
with its stage's name `"models"` is `preparation.announce`, which the lambda
captures. One is `return absl::OkStatus();`. The loop's 48 tokens stand in
`LowMemoryDetectorFile` (63 tokens) but for four differences: the detector's
file name is computed there as the configurator computes it (one statement
more: the configurator keeps its own for the test above the loop), the
assignment is a `return` of the same expression, and `break` with the loop's
end is the loop's end with `return std::nullopt`. `ReleasePreparedModels`,
`CreateFrameSampler` and `VerifyFrameSamples` are one new statement each.
`PipelineApp.cpp` differs from its base in 24 places, `PipelineApp.h` in 4,
`configurator.cpp` in 8 and `Int8FrameSampler.h` in 5, which are the lines
this section names and `#include` lines.

One read moves earlier. Whether the launch's replay supplies tracks was read
between the two preparations and is read before the first. It is a pointer
and a getter of the application's context, and the first preparation is
given the document and a directory on the calling thread, before a pipeline
exists: nothing in it writes what is read. `config["pipeline"]` and the
structural file's directory were evaluated once for each of the two calls
and are evaluated once.

No function of the seam is marked cold, and none runs for a frame or a
buffer. The preparation and the release run in each preparation pass of a
launch, the factory once in a sampling launch, the verification once in a
launch that then ends, and the profile's answer once in the configurator.
`complete()` is asked by the main loop's 40 ms timer, in a sampling launch
alone: the pointer is null in every other launch and is tested first. It was
an atomic load compiled into the timer's function and is a virtual call.

**NVIDIA's side is a source and a library.** The application compiles
`DeepStreamModelPreparation.cpp` from its directory, as it compiles
`DeepStreamApplicationStartup.cpp` and `DeepStreamBackendIdentity.cpp`:
`hstream-cli`, `configurator_guard` and the application's test library take
it from the sources' list. It holds what `PipelineApp.cpp` alone asks: the
one call, the release, the factory and the verification.
`DeepStreamLowMemoryDetector.cpp` holds the profile's answer, which
`configurator.cpp` asks. Tests compile `configurator.cpp` without the
application's other sources and link the application's dependencies, ten of
them at `cf4186c55` and twelve where master's `sample_feature_hooks_test`
and `deepstream_sample_features_test` are merged, so the answer is a
library, `deepstream_low_memory_detector`, NVIDIA-only and the last entry of
those dependencies. It is made as `player_model_cache` is: its source is out
of the application's glob and the header is in both. It has no include
prefix, so no dependent's compile command gains a directory. No ROCm target
compiles either source.

**The sampler's class derives.** `Int8FrameSampler` is `final` and derives
from `FrameSampler`; `complete()`, `Finish()` and the destructor gain
`override`; `Int8FrameSampler.cpp` keeps its text. `Create` and `Verify`
were static and are reached through the seam's two free functions. The
object has a table pointer at its start now, so every member stands eight
bytes further: that is what differs in the sampler's own compiled functions,
below.

**Who owns the sampler** is who owned it: the application object's member
`int8_frame_sampler_`, a `unique_ptr`. It is made in `createPipelines` for a
launch with `--int8-sample-output`, once the pipeline exists, and destroyed
by the stage's cleanup stack, which runs before the pipeline is destroyed,
so the sampler's probe is removed while its pad exists. The member is a
`unique_ptr<hm::application::FrameSampler>` now and the destruction is a
virtual call; the order is the application's, whose lines did not change.

**State behind the seam.** The locks the model cache holds are a list in
`TensorRtModelCache.cpp`, as they were: `PrepareModels` adds to it,
`ReleasePreparedModels` empties it, and a second release does nothing. The
guard that turns an interrupt into a cancelled preparation, and its flag,
stay in `PipelineApp.cpp`: they are POSIX signals and the application's own,
and the seam is given the test as `cancelled`.

**No shared statement is one that only another backend reaches.** The new
`if` of `apply_gpu_memory_profile` is taken both ways by NVIDIA, as said
above.

**Whose text moved.** `PipelineApp.cpp` is built on the sample's
`deepstream_app_main.c` and opens with its notice; `configurator.cpp` is
this repository's own. Measured as the provenance report measures, by runs
of ten code tokens with strings emptied, 681 of the 10,953 lines of
`PipelineApp.cpp` at `f8aa9b789` are in a run the sample has, and none of
the 19 lines of the block is among them. The two `#include` lines that left
the file are: an include of any file is an include of every file once its
string is emptied. So the new files carry no notice, and the manifest and
`scripts/application_files.txt` gain no line.
`scripts/application_residue.py`, given the three new files beside its list,
measures 76 files together and prints for these three:

| File | Lines | In its closest file of the pinned commit | Elsewhere in 9.2 | In an earlier release alone | Of its first commit | Of a later commit |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `DeepStreamModelPreparation.cpp` | 65 | 6 | 1 | 0 | 39 | 1 |
| `DeepStreamLowMemoryDetector.cpp` | 21 | 0 | 0 | 0 | 14 | 0 |
| `ModelPreparation.h` | 90 | 5 | 6 | 0 | 32 | 0 |

The 18 lines of the first three columns are `#include` lines and the
header's `#pragma once`: 7 of the source's lines 11 to 19 and 11 of the
header's first 14, and the script's second list says of the four it names
that only a string differs from a release's line. The closest file is a
header of an encoder plugin, a source of another sample and a header of a
tracing library: none is a base, and the manifest records none. The one line
of a later commit is the end of the progress lambda, which the measure finds
in the first version of `PipelineApp.cpp`: the block's own text. The lines
that are not counted are blank or comment.

**Places the count did not have.**

- `PipelineApp.h:38`, the include of `Int8FrameSampler.h`, and `:380`, the
  member's type `std::unique_ptr<hm::pipeline::Int8FrameSampler>`: the
  class's name twice more. Cut: the header includes `ModelPreparation.h` and
  the member is a pointer to `hm::application::FrameSampler`.
- `PipelineApp.cpp:61` and `:123`, the includes of `PlayerModelCache.h` and
  `TensorRtModelCache.h`. Gone: nothing left in the file names what they
  declare. `TensorRtModelCache.h` includes the BF16 builder's header and
  `TensorRtGpuIdentity.h`, so no shared file reaches either through it any
  more; unit 12's section named that as this unit's.
- `:2037`, `int8_frame_sampler_.reset()` in the stage's cleanup, and the
  three tests of the pointer. Their text is unchanged; the destruction goes
  through the class's virtual destructor.
- `:1687`, the words `Preparing TensorRT models and engine caches`, the
  desktop's message for the start-up stage `models`. Left: a word in a
  message, as unit 12 left two help texts.
- `:1715`, the record `HSTREAM_DETECTION_BENCHMARK backend=nvidia ...
  engine=%s`, with the two helpers above it that read the selected detector
  and the prepared engine out of the pipeline document (`:278-309`). The
  detection benchmark's record names the backend and an engine in the shared
  file. Left. It is not of this unit's kind: the backend's name is one of
  unit 11's answers, and the benchmark on AMD is unit 31's.
- `:3168-3179`, the loop around the preprocessing check, which reads the
  inference element's properties `gpu-id` and `input-tensor-meta` and tests
  NVIDIA's plugin kind. Left: the loop is the detector's bin's, seam 6.

The trial compile of the application for AMD, unit 22's first phase, met the
three places that are left where this list names them. They are not cut in
this unit: they go into one more cut unit after unit 21, with the mask's
builder and the type names.

**Where the lines of the files stand.** `PipelineApp.cpp` is 10,940 lines,
13 fewer than at `f8aa9b789`. A line that `f8aa9b789` has at L stands at:

| L | Stands at |
| --- | --- |
| 1 to 60 | L |
| 62 to 122 | L - 1 |
| 124 to 1687 | L - 2 |
| 1696 | L - 6 |
| 1704 | L - 13 |
| 1707 to 2028 | L - 13 |
| 2030 to 4403 | L - 13 |
| 4405 to 4442 | L - 13 |
| 4444 to 10925 | L - 13 |
| 10927 to 10953 | L - 13 |

`configurator.cpp` is 9,966 lines, 3 fewer: lines 1 to 68 stand at L, 69 to
4940 at L + 1 and 4948 to 9969 at L - 3. `PipelineApp.h` keeps its length:
its line 38 is gone, 39 stands at 38 and the new include at 39.
`Int8FrameSampler.h` is two lines longer. 19 statements of `PipelineApp.cpp`
print their own line, in the application's `<function:line>` messages: 2
print a number 2 lower and 17 a number 13 lower. The other line numbers of
this section, the sweep's and those under what no check holds among them,
are of the unit's own commits, where `PipelineApp.cpp` has 10,940 lines and
`configurator.cpp` 9,966: at the merged head, after the merges of master
below, the statements they name stand 16 lines lower through `run`, 29 lower
in `event_thread_func` and 18 lower in `main`, and 2 higher in
`configurator.cpp`.

**The tests.** Three targets are new, all NVIDIA-only, and two that were
there gained cases. `low_memory_detector_test` is NVIDIA's answer by itself,
linked without the application and without the configurator: 23 cases of a
detector's file and a list of bundled names, of which 8 get the FP16 file
beside them and 15 get none. `model_preparation_test` is NVIDIA's side
linked without the application: the one call, the release, the factory and
the verification, with the model cache and the sampler behind them. Each of
its 21 cases runs in a child of the test, as a launch prepares: once, in a
process that then ends, started from a tree the test makes, with a home, a
model cache and a CUDA cache of its own, and under a limit of thirty seconds
whose end is a failed expectation. No engine is built, no model is fetched
and no pipeline starts. The cases: nothing to prepare; a detector's model
staged in the cache under the device's name with its runtime inference file,
its engine named, and the cache's lock held until the release and free after
it; the same with CUDA told to use no device, which ends at the refusal of
the name; a detector staged and the player models then refused, where the
call's status is the refusal and the lock is held until the release; a model
that is not there, which ends the call before the player models are looked
at and keeps no lock; the player models' refusal with no detector; recorded
tracks against live ones; each preparation cancelled; each preparation's
progress, the detector's as a line and the players' as the console's line or
as the desktop's stage; five refusals of the factory in the sampler's order
(no pipeline, the plan, the size, an output that exists, no game); and three
of the verification. `model_preparation_launch_test` starts the built
`hstream-cli` 14 times in trees it makes, with no game: a preparation
through a launch and its two failures by exit status; the low profile, the
standard one and the automatic one against what the launch says of the
device's memory, and a detector of the launch's own under the low profile,
which keeps its file; the players' progress on the console and as the
desktop's stage; an interrupt while the builder runs, which ends the launch
as cancelled with the builder gone and nothing half prepared left;
`--int8-sample-verify` three times; and a sampling launch, which ends at the
factory with the plan's refusal before its graph is started. Each launch has
a limit of 120 seconds, and a launch that outlives it is ended and fails the
test. `configurator_persistence_test` holds the profile with the device's
memory given: the upgrade, as it did; the other answer where the question is
asked, with two detector files that are no catalogued model's as shipped,
which the profile keeps; and the condition above the question, with a
bundled FP32 file that a layer above the structural file names, which the
profile keeps too. It also holds the path the question is handed: a bundled
detector's file in a directory gets the profile's file in that directory.
`pipeline_seek_admission_test`, which holds the control timer's cases on an
application that plays nothing, gains the main loop's tick: with no sampler
a tick asks nothing and stops nothing, a sampler is asked once a tick
whether every frame is taken, and the tick that finds it done stops the run
and publishes nothing.

What the tests open of the host, each traced once inside a container that
has the GPU's device files: every process, by the calls that open a file or
connect a socket. `low_memory_detector_test` opens no device file and asks
no socket. `model_preparation_test` opens the NVIDIA device's files in the
children that ask CUDA the name of device 0, and nothing else of the host;
where CUDA finds no device it passes with 20 cases (21 with one). It holds
less there: without the name a detector's preparation ends at its refusal,
so the cases of what a staged detector leaves, the cache's lock among them,
need a device. `model_preparation_launch_test` needs a CUDA device that
answers: without one five of its fourteen launches end at the question of
the device's name, and the test fails by 11 expectations. Its launches
themselves open the device's files for the name and the memory, the device's
own file 55 times, list the display devices' directory 30 times and ask for
the video devices' nodes 10 times, none of which is there; GStreamer's
plugin scanner, which a launch starts once for the registry of its own,
opens the device's file 303 times, lists the display devices' directory and
asks for its nodes, which are refused, opens the USB bus's directory twice
and reads the device database; and two launches connect to the proxy on this
host that the test names and that is not there.
`pipeline_seek_admission_test` lists the display devices' directory and
opens no device. `configurator_persistence_test` opens the NVIDIA device's
files, as it did before the unit. Each that opens the device also asks for
the driver's own control socket under `/tmp`, which is not there. No test
asks a message bus, a sound device or a server, and none plays a picture.

**Measure.** `f8aa9b789` against the code commit `54f42e3c1` with the tests'
commit `cf4186c55` on it. Three later commits, `b70e59c34`, `db9708dc6` and
`e00ddaa62`, add a case to each of two tests and correct one comment of the
new header: on x86-64 they change four outputs, the two tests' objects and
programs, and `hstream-cli` is the bytes it was. Four hosts built: `ripper`
(x86-64: the comparisons of outputs and objects and the command lines),
`monster` (x86-64, the RTX 4090: the suite, the tests, the single edits, the
sessions, the launches and the reference run, on its own build of the same
commits), `stubby` (the Jetson, natively) and `rocky` (ROCm). The
comparisons of outputs and objects are of one clone and one output root a
host, the base built from nothing with no cache and then the head. What
shows that the application does the same is the unoptimised comparison, the
tests, the suite, the sessions and the launches beside them; what shows that
it is as fast is the reference run and the start-up's times.

- *Built.* `//...` and the six C++ targets tagged `manual` that depend on a
  changed file (a program and five tests), every output hashed. On x86-64
  9,132 of the base's 9,240 outputs are the same bytes at the head, 108
  differ and 46 are new. The 108 are 22 objects, which are `configurator.o`
  in the 13 targets that compile it (14 objects) and `PipelineApp.o` and
  `Int8FrameSampler.o` in the three that take the application's sources (4
  each); 28 dependency files; the application's test library as 2 archives
  and 2 shared objects; 18 programs, which are `hstream-cli`,
  `configurator_guard` and 16 tests; and 36 lists of files, two for each of
  17 tests, which gain the new library's shared object, and two of
  `//src/libs/stitching:no_python_runtime_test`, which is given the
  runtime's sources and lists the new source and header. The 46 new ones are
  the new sources' objects, the new library and the three new tests. No
  plugin and nothing of the desktop is among either. One of the six manual
  targets, `configurator_scoreboard_uri_test`, does not link at the base or
  at the head, for want of an NPP function, and its program is in neither
  set. Eleven Python tests tagged `manual` depend on a changed file too and
  were not built: eight are AMD's, and the other three compile nothing and
  start `hstream-cli`, which `//...` builds. Under ROCm 8,781 of 8,781
  outputs are the same bytes and none is new.
- *The compile command lines.* On x86-64 the 2,576 compile actions the base
  has are at the head with the same text, and 20 are new: the new source in
  the three targets that take the application's sources, each with the
  command line of `DeepStreamApplicationStartup.cpp` beside it but for the
  source's name, the new library's source, and the two new C++ tests'
  sources, among them three existing sources that `model_preparation_test`
  compiles for itself (`Int8FrameSampler.cpp`, `OnnxExternalData.cpp`,
  `TensorRtModelCache.cpp`). So no directory was added to a command line the
  base has, and none changed its place. A link line does change, as the
  review found. The new library stands last among the application's
  dependencies, and what it depends on stands behind it on a link line: on
  `hstream-cli`'s and the guard's, yaml-cpp's 31 objects stand at places
  1,118 to 1,148 of 1,307 arguments, where master `8de67d9e5` has them at
  924 to 954 of 1,303, and the library's object at 930; a test that links
  the library as a shared object names it one place before yaml-cpp's. The
  library's comment in the build file said only what it does to a compile
  line, and says both now. Under ROCm 2,210 of 2,210 are the same text and
  none is new.
- *By symbol.* The objects of `PipelineApp.cpp`, `configurator.cpp` and
  `Int8FrameSampler.cpp` at the base against those and the two new objects
  at the head, with every place the assembler left to the linker named by
  what its relocation names. Compiled without optimisation and with
  `__LINE__` fixed, 19,728 of the application's 19,834 functions at the base
  have the same instructions at the head on x86-64, and 22 differ. 12 of the
  22 are what the unit edited: `configureInstances`, `createPipelines`,
  `run`, `event_thread_func`, `main` and `apply_gpu_memory_profile`, the
  application object's constructor and destructor (two symbols each, for the
  member's type), and two cleanups, the one that resets the sampler's
  pointer and the one that releases. `main`, the two cleanups, the
  constructor and the destructor differ in the name of what they call, in
  one or two instructions each; `createPipelines` in nine, the factory's
  name and the pointer's type in the names of the library's functions; `run`
  and `event_thread_func` have the two and three instructions more of a call
  through the table; `configureInstances` and `apply_gpu_memory_profile` are
  shorter by the block and by the loop. 10 are the sampler's class: its
  members differ in the offsets of the object's fields, each eight bytes
  further behind the new table pointer, and in what a constructor and a
  destructor of a class with a base do; the tenth is the deleter of a
  pointer to it, which calls through the table. 84 functions are at the base
  alone and 180 at the head alone: the lambdas that left
  `configureInstances` and the ones of `PrepareModels`, with the standard
  library's code for each; that library's and abseil's code for a pointer to
  the sampler, of NVIDIA's class at the base and of the seam's at the head;
  `std::function`'s code for the seam's two callback types; and the seam's
  own functions, 14 symbols. The configurator guard and the application's
  test library give the same account with 21 that differ: the guard's `run`
  returns before the lines the unit changed in it, and the test library
  compiles no `main`. Optimised as the build optimises, with `__LINE__`
  fixed, 71 of the application's 1,980 functions differ on x86-64, 8 are at
  the base alone and 21 at the head alone. 14 symbols of the 71 are the
  edited functions with their unlikely parts, and 8 are the sampler's. The
  other 49 are functions nobody edited, compiled otherwise in a file 13
  lines shorter or in a file whose block of path arithmetic left: at the
  base the compiler made its own copy of `std::filesystem::path`'s
  constructor from a string for the callers in `PipelineApp.cpp`, and at the
  head it does not, so five of the 49 call the header's function, which the
  object now holds out of line; elsewhere a lock, a string's move or
  disposal, a stream insert or the release of a shared pointer is a call on
  one side and inlined on the other, or registers and a frame's offsets
  differ. Each of the 49 has a line in the table the comparison is classed
  with, which says when it runs and what differs, and the classing leaves no
  function without a class in any of the eight comparisons (the three
  targets, the test library also with `-fPIC`, unoptimised and optimised).
  None of the 49 runs for a frame or a buffer: they are configuration,
  runtime commands, destructors of configuration's results, and two that are
  named next, one that runs for a message and one that is a timer's. Two
  functions that differ run for a buffer or a frame, both the sampler's and
  both in a sampling launch alone: `Observe`, a pad probe, once a buffer at
  the sampler's pad, is 361 bytes at both sides, its unlikely part 256 at
  both, and 9 of its 91 instructions differ, the offsets of the object's
  fields; `Sample`, once for each frame it samples, is 4,475 bytes and
  4,500, 873 instructions and 875, of which 81 and 83 are one side's. One
  runs for a message: `remember_scoreboard_selection`, once for each
  scoreboard selection the cropper commits, in the call of the path
  constructor, 18 and 19 of its 596 and 597 instructions. Two are timers of
  the main loop and run in every launch. `event_thread_func`, every 40 ms,
  is 2,999 bytes at both sides, 692 instructions and 695, of which 25 and 28
  are one side's, and takes the call through the table only behind a test of
  the sampler's pointer, which every launch but a sampling one fails.
  `check_for_interrupt`, every 400 ms, is 1,422 bytes at the base and 1,415
  at the head, 335 instructions and 331, of which 7 and 3 are one side's, by
  the compiler's choice: it is not among the 22 that differ without
  optimisation. It locks one mutex in two places. The lock every tick takes
  is a call of `std::mutex::lock()` at both sides; the other, which only a
  run with a time limit takes while its pipeline waits for the operator, is
  inlined at the base and a call at the head. So a tick of any other launch
  executes the same instructions at both sides. The instructions that are
  one side's are counted by the alignment of Python's `difflib` without its
  heuristic for lines that are frequent, the least of three counts; the
  comparison tool's own listing, which uses the heuristic, has 27 and 30 for
  the 40 ms timer. As shipped, the 19 statements that print their line stand
  in six functions, of which four differ already; the other two,
  `createMainLoop` and `handle_intr`, differ by the number alone, as the
  Jetson's shipped objects show below. On x86-64 that is reasoned and not
  compared: its objects as shipped were kept at the head alone. The second
  merge of master compared them as shipped, and there the two differ by that
  number alone.
- *The linked program*, optimised with `__LINE__` fixed. `.text` is
  8,140,850 bytes at the base and 8,144,978 at the head, 4,128 more, and the
  sections together 5,018 more. `LowMemoryDetectorFile` is 3,004 bytes and
  289 in its unlikely part, where `apply_gpu_memory_profile` is 315 shorter
  and 16 longer in its unlikely part: the function computes the detector's
  file name from the path again, which the configurator still does for the
  statement above the loop, and holds its own copy of the path arithmetic.
  `PrepareModels` is 2,725 and 163, where `configureInstances` is 987 and 59
  shorter: a function of its own has its own entry, exit and cleanup, and
  copies the cancellation test into both option structs.
  `CreateFrameSampler` is 88 bytes, `VerifyFrameSamples` 30 and
  `ReleasePreparedModels` 9. None of it runs while a graph plays. What does,
  in a sampling launch alone, is `complete()`: every 40 ms, a call through
  the table where it was a load compiled into the timer's function. The
  program has 2,780 weak functions by name at the base and 2,783 at the
  head, 2,785 names over both: a header's inline functions, of which the
  linker keeps one copy. 15 functions have another copy at the head or are
  at one side alone, a destructor's two names counted as the one function
  they are. 10 are an edited object's own copy at both sides, compiled
  otherwise. 4 are at one side alone, under two names at the base and five
  at the head: the destructor of the factory's result, for each type of the
  pointer, the destructor of the seam's struct, and `complete()`. One
  changes hands: `YAML::Node::~Node()`. The program kept
  `Int8FrameSampler.o`'s copy at the base, 70 bytes, in which the release of
  the node's shared pointer is a call; it keeps the new
  `DeepStreamModelPreparation.o`'s at the head, 186 bytes, in which the
  release is inlined, because the new object stands before the others in the
  link. `PipelineApp.o` and `configurator.o` hold that longer form at both
  sides. A document node is configuration's. The application's own sources
  install a pad probe in 13 places (`gst_pad_add_probe` eight times, the
  sample's `NVGSTDS_ELEM_ADD_PROBE` five times): 13 callbacks, eleven named
  functions and two lambdas, and one helper that two of them answer through.
  None of the 14 names a document node.
- *The tests and the suite.* On the RTX 4090's host the four tests ran ten
  times each at `cf4186c55` and passed each time; their own lines count 23
  cases, 20 cases and 14 launches in each of the ten runs. At `e00ddaa62`
  the three that start no application ran ten times each again and passed,
  the side's test with 21 cases in each run. At `466220a46`, with the two
  cases the review's first part brought, the five tests ran ten times each
  and passed: the three new ones with 23 cases, 21 cases and 14 launches in
  each run, `pipeline_seek_admission_test` and
  `configurator_persistence_test` beside them. At `fa7dec0e7`, with its
  third new case, `configurator_persistence_test` ran ten times and passed,
  inside a container without a GPU's device files. The CUDA suite at
  `f8aa9b789` and at `cf4186c55`: 455 tests and 458, the three new ones
  passing. By test, ten differ in their status. Two failed at the base and
  passed at the head, `dsfieldmask_load_existing_mask_test` and
  `runtime_worker_test`. Eight passed at the base and not at the head:
  `job_script_test`, `hstream_ui_test`, `rink_framing_controls_test`,
  `stitching_experiment_dialog_test`, `supervised_process_test`,
  `playtracker_telemetry_csv_test` and `scoreboard_selector_test` failed and
  `publication_test` ran out of time. Seven of the eight have nothing this
  unit changes among what they are built from or given as data, by a query
  of each test's closure, so the same bytes ran in them. `hstream_ui_test`
  is given `hstream-cli` as data and does not run it: what its runs start is
  the test's own stand-in for the runner. Run again three times each at the
  head, the seven passed three times. `hstream_ui_test` failed 4 times in
  this unit's runs on that host and passed 7 times. Each of the three whole
  suites at a tree with the unit failed it: the head's and the second
  merge's in the check `test_pipeline_buttons`, the first merge's in
  `test_camera_controls`; and one of the three runs alone at the head
  failed, in `test_pipeline_buttons`. It passed in both suites at a tree
  without the unit, the base's and master's, in the other two runs at the
  head and in three more at the first merge. What says that the unit does
  not reach it is the query of its closure and that its runs start the
  test's own stand-in for the runner and no `hstream-cli`. Unit 15's section
  above has this test's runs for a cut of the same kind and in trees without
  one, where 7 of 74 runs on that host since December 25 did not pass, and
  why such a cut does not reach the test's processes. The ROCm test set at
  both commits: 455 and 458 tests, 384 passing at each, the three new ones
  skipped as NVIDIA-only, and no test with another status.
- *Kinds.* 1,378 rules: a CUDA build has 1,220 of them and leaves out 157 as
  AMD-only and one by a constraint of its own; a ROCm build has 1,062 and
  leaves out 316 as NVIDIA-only. No problem in either.
- *The sessions*, recorded with the comparison tool at `e53f104c1` on the
  RTX 4090 with base and head in turn: `low-memory`, `bounded-run`,
  `archive` and `seek` ten times a side, and `keys`, `mute`, `source-error`,
  `version` and `runtime-info` three times a side. Of the 110 recordings 109
  ran to their end and are equal, none was set aside, and one differs. The
  one is of the base: in one of its ten recordings of `archive` the record
  `HSTREAM_ARCHIVE_BITRATE` comes after `Pipeline running`, where the other
  nineteen have it after the stitched canvas's size. Two threads print the
  two, the tool's table has no lane for that record, and the base's
  recordings differ among themselves by it; the head's 55 are equal to each
  other and to the base's other 54. The engine's line is in every recording
  of a session that plays. The profile's line is printed under the low
  profile alone: it is in every recording of `low-memory`, which runs with
  the FP16 engine of batch one at both sides. Of the sessions' whole output,
  numbers, times and directories replaced, 24 lines are printed by one side
  alone, and every one comes and goes within a side: the terminal's progress
  display, and GStreamer's complaint `gst_segment_clip: assertion
  'segment->format == format' failed`, which the tool's page names as coming
  and going within one build's recordings and which is in 9 of the base's 55
  recordings and 3 of the head's. What the normal form reads as any value is
  the same at both sides in every recording of a bounded session: 180 pairs
  and 180 pictures in `low-memory`, 300 and 300 in `bounded-run` and in
  `archive`, 826 pictures in `source-error`. The sessions that a key ends
  stop at another picture each time, at either side. One of the head's ten
  recordings of `bounded-run` has no progress record: its launch took eight
  seconds to its pipeline where the others took four, the performance
  timer's first tick came before the first batch, and it printed the timer's
  bare line; its pictures are the 300.
- *The start-up's times*, from the same recordings, pair by pair in turn,
  over the seven sessions that start a pipeline, 49 pairs. The stage
  `models`, which is the preparation, has a median of 173 to 191 ms at the
  base and 169 to 195 ms at the head, session by session, and the paired
  difference's median is -5.6, +9.3, +2.5 and -3.8 ms in the four sessions
  of ten pairs and -3.4, +8.3 and -2.1 ms in the three of three; the head
  was slower in 23 of the 49 pairs and faster in 26. From the process's
  start to the first batch the paired difference's median is -196, +58, +7
  and -58 ms, and -1,143, -67 and -188 ms. The sessions were recorded in
  three holds, at a one-minute load of 27.0 at the start of the first and
  18.3 at its end, 13.4 and 6.8 at the second's, 19.5 and 3.8 at the
  third's: by the rule for a timed pair, a load of 8 or more at either end
  of either run, most of these pairs are loaded ones, and single pairs
  differ by seconds either way.
- *The detector by precision.* One two-second launch a side for each
  selection, each on a private game made new for it, with one engine cache:
  the standard profile, the low profile, the automatic one, the BF16 file
  and the INT8 file. The exit statuses are 0 and 0 in the first four and 5
  and 5 in the last. The engine's file and the cache directory it stands in
  are the same at base and head in each: under `standard`, and under the
  automatic profile on that 24 GB device, the FP32 engine of batch two;
  under `low` the FP16 engine of batch one, in the directory of the FP16
  file; with the BF16 file the prepared engine among the account's models.
  With the INT8 file both launches end with the same line, `Prepared int8
  detector engine is missing or empty`, which names the same engine: no INT8
  engine is prepared on that host. The runtime inference file a launch
  writes is the same text at base and head but for one line. It names the
  launch's own copy of the detector's parser library, in a directory that
  holds the launch's process number, so the file's content, and the digest
  of the content in its name, is another for every launch, of one program
  too; with that path replaced the two files are equal in each of the four
  cases that write one. No line is printed by one side alone but the
  terminal's progress display, which one of the head's runs printed once
  more.
- *A cold cache.* One launch with an empty engine cache of its own at the
  base, a second at the base, and one at the head. The three exit 0 after
  the detector's engine is built, in 95, 95 and 85 seconds. Each leaves four
  files under the same names: the staged model in the same directory with
  the same SHA-256, the runtime inference file beside it, the engine, and
  the cache's lock. The engine is 155,353,348, 155,296,364 and 155,245,532
  bytes: a build is another size each time, at the base's two as well. The
  base's first launch prints two lines that its second and the head's do
  not, the first batch's timing record and the player overlay's count: a
  two-second run that follows a build of a minute and a half ends with or
  without a first batch. No other line differs.
- *Failure paths.* An engine the cache refuses and a build that is
  interrupted: a launch that selects the BF16 detector under a home of its
  own, where the prepared engine is 4,096 bytes of noise, interrupted eight
  seconds after it says that it prepares the engine again; at the base, at
  the base again and at the head. The three print the same 47 lines in the
  same order, numbers and paths replaced, the application's `Preparing
  selected BF16 detector engine` and `CANCELLED: BF16 engine preparation
  cancelled` among them, and exit 1. Each leaves the same six names in its
  model directory, the noise where the engine was, and the record of the
  engine's source with the same text, its engine's hash `pending`; its
  engine cache holds the lock's file alone. A model that is not there, and
  what else a launch does with no game: the head's launch test, run by hand
  against the base's built program and against the head's, three times each
  in turn, passes in the six runs, and the fourteen launches' exit statuses
  and counts of lines are one text over the six.
- *The sampler.* No session samples, so the sampler was run by itself, base
  beside head: a private game of two forty-second clips, stream copies of
  the start of each camera's first chapter, calibrated once with its ice
  mask by the base's program; then a sampling launch of sixteen samples on a
  copy of that game at the base, at the base again and at the head, each
  followed by its program's `--int8-sample-verify`. The three launches exit
  0 with sixteen completed samples, and each leaves 18 files, the sixteen
  images, their list and the manifest: every file is the same SHA-256 at the
  three, the manifest's text with it. The launches print 100 lines each, the
  base's two the same lines and the head's the same but for four lines of
  the terminal's progress display. Each verification exits 0 and prints
  nothing but where its diagnostics are. So the factory, the timer that ends
  the run when the sampler has every frame, the publication at the end and a
  verification that passes do at the head what they do at the base.
- *The reference run*, RTX 4090, base and head launched in turn, the side
  that goes first changing every round, three pairs a profile, each run with
  the device's other processes read at its start and its end: no pair was
  spoiled. Standard profile: 77.298 frames a second at the base and 77.313
  at the head by the medians, the head less the base by pair +0.01%, +0.04%
  and +0.06%, up in each of the three; the application's CPU seconds 40.0
  and 40.0 by the medians and by pair -3.57%, +1.32% and +12.89%, the head's
  third run using 45.1 s against 40.0 and ending at a one-minute load of
  8.29: by the rule for a timed pair, 8 or more at either end of either run,
  that pair is marked loaded and the other five are not; peak device memory
  7,216 MiB above the level before at both sides in every run. Low profile:
  68.795 frames a second and 68.805, the head less the base by pair +0.01%,
  +0.18% and -0.03%, up in two of the three; CPU seconds 41.7 and 41.6 and
  by pair -0.46%, +0.26% and -0.74%; peak device memory 4,876 MiB above the
  level before at both sides in every run. The script's `compare` holds in
  both profiles. The review ran it again at the same pair, three pairs a
  profile, every run with the device read by process once a second and only
  the launch's own process on it: in the low profile 68.612, 68.518 and
  68.015 frames a second at the base and 68.069, 68.408 and 68.526 at the
  head, by pair -0.79%, -0.16% and +0.75%, with 5,007 MiB at both sides; in
  the standard profile 77.183, 77.297 and 77.328 and 77.220, 77.174 and
  77.273, by pair +0.05%, -0.16% and -0.07%, with 7,347 MiB at both;
  `compare` within its budget in both. The stage `models` in those twelve
  launches was 171.0 to 194.3 ms at the base and 170.3 to 187.4 ms at the
  head: the head's was longer in five of the six pairs, by 4.1 to 9.2 ms,
  and shorter in one by 24.0. Over the 49 launches a side of the sessions
  above it is one distribution at both sides: lowest 166.3 and 163.5 ms,
  first quartile 176.0 and 176.1, median 181.8 and 182.0, highest 609.9 and
  4,072.1, at the loads the start-up's times give above.
- *The lifecycle test.* `pipeline_stitching_calibration_lifecycle_test`, the
  manual GPU test on the unit's path, launches the built application through
  calibration. Its graph has no detector, so each pass goes through the one
  call with nothing to prepare and through the release, and takes no lock of
  the engine cache. In one hold of the RTX 4090 it passed at the base in
  158.5 s and at the head in 137.3 s.
- *The Jetson*, natively, `f8aa9b789` against `cf4186c55`. Built: 9,144 of
  the base's 9,252 outputs are the same bytes at the head, 108 differ and 46
  are new, by kind and by path the 108 and the 46 of x86-64;
  `configurator_scoreboard_uri_test` does not link there either. The base's
  2,574 compile actions are at the head with the same text and 20 are new.
  By symbol, where an aarch64 function is its instruction words with every
  relocation named: without optimisation and with `__LINE__` fixed, 19,731
  of the application's 19,837 functions are the same, and the 22 that
  differ, the 84 that only the base has and the 180 that only the head has
  are x86-64's by name, in the application, the guard and the test library
  alike. Optimised, with `__LINE__` fixed, 41 of the application's 1,657
  differ, 8 are at the base alone and 19 at the head alone: 11 symbols are
  the edited functions, 6 the sampler's, and 24 are functions nobody edited,
  20 in the guard's build and 29 in the test library, 33 names over the
  builds. Each of the 33 has a line in the Jetson's own table, the classing
  leaves no function without a class in any of the eight comparisons there,
  and none of the 33 runs for a frame or a buffer. What differs in them is
  of the kinds x86-64 has: the path constructor's copy, a helper of a
  string, a stream or a shared pointer that is a call on one side and
  inlined on the other, registers and branch distances. As shipped there, 43
  of the application's 1,657 functions differ: those 41 and two that differ
  by a line number's immediate alone, `handle_intr`, which runs at an
  interrupt, and `createMainLoop`, once in each pass of a launch. Of the 43,
  two run for a buffer or a frame, both the sampler's and both in a sampling
  launch alone: `Observe`, once a buffer at the sampler's pad, is 640 bytes
  at both sides and differs in 9 of its 160 instruction words, the offsets
  of the object's fields; `Sample`, once for each frame it samples, is 3,860
  at both and differs in 26 of 965, the same offsets. One runs for a
  message: `remember_scoreboard_selection`, once for each scoreboard
  selection the cropper commits, 2,724 bytes at both, in 6 of its 681 words,
  a call's target. `event_thread_func`, the main loop's 40 ms timer in every
  launch, is 2,932 bytes at both and differs in 41 of its 733 words: the
  call through the table, which it takes only behind the test of the
  sampler's pointer that every launch but a sampling one fails.
  `check_for_interrupt`, the 400 ms timer, is the same 321 words at both
  sides there. The words are counted as x86-64's instructions are; the
  comparison tool's own listing has 44 for the timer and 7 for the
  selection, and word by word at the same index they are 85 and 39. The
  others run in configuration, at a runtime command or at teardown. The
  board's frame rate was not measured for this unit. A reference run makes
  no sampler, so a reference pair there would have reached neither of the
  two functions that run for a buffer or a frame, and the timer does in such
  a run what it did, the test of the pointer, which fails; the RTX 4090's
  reference run in both profiles is the performance measure. The linked
  program has 3,264 bytes more of `.text`, 6,697,244 where it had 6,693,980:
  `PrepareModels` is 2,020 bytes where `configureInstances` is 700 shorter,
  and `LowMemoryDetectorFile` 2,376 where `apply_gpu_memory_profile` is 276
  shorter. It has 2,791 weak functions by name at the base and 2,794 at the
  head, 2,796 names over both. 20 functions, under 26 names, have another
  copy at the head or are at one side alone: `YAML::Node::~Node()` changes
  hands as on x86-64, under both of its names; 9 are an edited object's own
  copy compiled otherwise, under 11 names; the same 4 as on x86-64 are at
  one side alone, under 7; and 6 differ by address alone, in address fields
  and in one word that is a branch at one side and a load or a store at the
  other, the linker's stub for the Cortex-A53's erratum 843419, which four
  have at the base alone and two at the head alone.
  `low_memory_detector_test` passed three times there. Then four holds of
  the board's GPU, 17.5 minutes together, with no display in any launch;
  around each the desktop session's processes are the ones they were, the
  kernel has no GPU error line and a trivial CUDA program answers. The
  unit's three tests that open the device passed there once each:
  `model_preparation_test` with 20 cases, `model_preparation_launch_test`
  with 14 launches, and `configurator_persistence_test`. The sessions
  `low-memory`, `bounded-run` and `keys`, three a side in turn with the
  discard sink: of the 18 recordings 17 ran to their end and are equal, none
  was set aside and one differs. The one is of the base, its third of
  `low-memory`: at the run's end the second camera's `nvstreammux:
  Successfully handled EOS` line and the record `HSTREAM_PLAYER_OVERLAY
  renders=180` come in the other order. Two threads print the two; the
  base's three differ among themselves by it, and the head's nine recordings
  are equal to each other and to the base's other eight. `low-memory` runs
  under the low profile with a cache hit of the FP16 engine of batch one at
  both sides, the other two with the FP32 engine of batch two. Of the whole
  output 38 lines are printed by one side alone, with three recordings a
  side: 36 are the terminal's progress display and 2 a line of the board's
  video decoder about an output buffer, in one recording of the base and one
  of the head. No session with a render sink runs there, where the only
  display is its user's desktop session, and this unit makes no archive
  there. The Jetson's gate is of `cf4186c55`: the two cases that the later
  commits add ran on x86-64.

**The sweep.** The list of single edits was made by the shared tool at
`cf4186c55` before any was run: 76 edits, on every place of NVIDIA's two
sources (16 and 7), on the lines of `PipelineApp.cpp` that the unit touched
or whose calls became virtual (40), and on the unit's two lines of
`configurator.cpp` with the condition above them (13). Each test of an edit
ran in a container, the unedited tree first. The last of the four tests
starts the application, so the sweep ran on the RTX 4090's host in two
passes. The first, in a build slot: the three tests that start no
application, against the 36 edits of the files they compile. It ended 30. Of
the 6 it let pass, one was on the unit's own line: the new `if` of
`apply_gpu_memory_profile` made always true, which assigns a file that was
not answered. The test that held the profile asked only for the answer that
is a file; `b70e59c34` adds the other answer, and that edit, run again the
same way at `e00ddaa62`, fails. The second pass, inside holds of the GPU's
lock: the launch test against 33 edits, the 40 of `PipelineApp.cpp` less
twelve and the 5 the first pass had left. It ended 16, one more does not
build, and 16 pass. Together: 1 edit does not build, 47 fail a test (16 the
side's test, 7 the detector's, 8 the configurator's, 16 the launch test), 16
pass every test and 12 were not run. The list and both passes are of
`cf4186c55`; the files the list names are the same bytes at `e00ddaa62`.

After the review's first part two tests gained a case each, and two more
passes ran in the first one's way, every test inside a container without a
GPU's device files, the unedited tree first. Pass 3, at `8755d7409` with a
probe on it that is on no branch, a Python file and its rule, which no test
of the pass builds: `pipeline_seek_admission_test`, which held the control
timer's cases on an application that plays nothing, gains the tick of the
main loop's timer on a run of one context that has not ended, with an empty
pipe as its input: a run without a sampler is asked nothing and not stopped,
a sampler is asked once a tick whether every frame is taken, and the tick
that finds it done stops the run and publishes nothing. The four edits of
`PipelineApp.cpp:9352`, which were among the twelve, each fail it: the test
made always true at "A tick stopped a run that has no sampler", made always
false at "A tick did not stop the run of a sampler that is done", the test
of the pointer dropped by a segmentation fault at the first tick, and
`complete()` dropped at "A tick stopped a run whose sampler has frames to
take". Pass 5, at `1388cf5de`: `configurator_persistence_test` gains the
other side of the condition above the profile's question, a bundled FP32
detector file that a layer above the structural file names, which stays in
force under the low profile with the profile's batch size. Of the five edits
of `configurator.cpp:4940` that had passed, three fail it and two pass
again. Together now: 1 edit does not build, 54 fail a test, 13 pass every
test and 8 were not run. The files the list names are the same bytes at
those two commits.

The review made fifteen edits of its own, run in the sweep's way. Eight fail
a test. Three, which let the detector's lock go early in
`DeepStreamModelPreparation.cpp`, fail only where CUDA names a device:
`model_preparation_test`'s cases of the lock need one. Four passed every
test. One of the four is on this unit's own line of `configurator.cpp`: the
profile's question asked with the detector file's name alone, so that the
answer loses the file's directory. `low_memory_detector_test` holds the
directory inside the answer, and nothing held that the configurator hands
the path whole. `fa7dec0e7` adds that case to
`configurator_persistence_test`, and the edit, run against it inside a
container without a GPU's device files with the unedited tree first, fails
it at the new expectation and at no other. The other three are below.

**What no check holds.** Of the sweep's 76 edits, 13 pass every test and 8
were not run.

- *Not run, 8.* They are on lines of `PipelineApp.cpp` that only a launch
  that plays a graph reaches, and an edited program is not run with a GPU in
  reach: pass 2's launches end before a graph is made and ask the device its
  name and memory at most, and the passes since hide the device's files from
  every test of an edit. Two of the eight change every launch that plays.
  `:4434`, the test of the sampler's pointer after playback, made always
  true: every launch that has played then asks `Finish` of no sampler. Every
  launch that plays bears on it: the recorded sessions, the reference run
  and the lifecycle test ended as they did, at base and at head. `:4430`,
  the release of the engine cache's lock once the pipeline has its models,
  deleted: the line stands after `createMainLoop`, outside any test of the
  sampler, and a launch whose graph has a detector takes the lock
  (`engine-build.lock`) while it prepares and gives it back there; under the
  edit it keeps the lock until its pass ends. Nothing that was launched
  shows that, because one launch does not show a lock that stays held. What
  bears on it is the comparison by symbol alone: without optimisation
  `run()` holds the release's call at the same offset at both sides. What
  would hold it is a hardware test that plays a launch with a detector and
  asks the lock meanwhile: free at the unedited program, held until the pass
  ends under the edit. The other six change a sampling launch alone, at the
  end of a sampling run: the pointer's test made always false, the
  cancellation at `:4435` made always true or always false, its return and
  its text at `:4436`, and `Finish` at `:4437`. What would hold them is a
  test that plays a sampling graph, which is a GPU launch of minutes on a
  calibrated game the repository does not have. The sampling launch above,
  at base and head on a private game, bears on the first and the last: it
  runs `:4434` with a sampler and `:4437`, not cancelled, with the same
  files, lines and exit status. No interrupted sampling launch was made, so
  nothing that ran bears on the cancellation; by symbol, the block's two
  reads of the pointer stand at the same offsets at both sides.
- *The sampler's factory and cleanup.* Five edits pass every test because no
  test plays a sampling graph: at `:2018` the game's directory handed to the
  factory, made always empty, made `x` where there is no game, or taken from
  the option's list without a look at its first entry (which is the same
  program in effect: a list the option parser made has one); at `:2024` the
  cleanup that destroys the sampler before the pipeline, removed whole or
  emptied. The sampling launch above bears on them.
- *The release at a pass's end*, `:4391`: the edit that removes it passes. A
  launch of the tests is one pass, which ends with its process. What would
  hold it is a launch of several passes, which plays a graph.
- *The cancellation's first operand*, `:1687`: `cintr_ ||` dropped passes.
  That flag is the application's interrupt route's, which exists from the
  first main loop on; in a first pass an interrupt during the preparation
  goes to the preparation's own guard, whose flag is the second operand, and
  the tests hold that one (an interrupt while a builder runs, and the
  callback removed). What would hold the first is an interrupt between two
  passes of one launch.
- *Recorded tracks*, `:1689-1690`: with the assignment removed, or the
  comparison of the replay's mode turned, every test passes; a third edit
  there does not build. No launch of the tests replays a recording. NVIDIA's
  side of the flag is held, recorded against live. What would hold the
  application's reading of it is a launch that replays a recording's
  telemetry.
- *A verification that passes*, `:10914`: the edit that prints the status
  whatever it is passes, because no test has samples that verify: they need
  a calibrated game. The verification after the sampling launch, which
  passes and prints nothing at base and head, bears on it. At `:10916` the
  edit that takes the status's code whatever the status is the same program
  in effect: an OK status's code is 0.
- *The condition above the profile's question*, `configurator.cpp:4940`, is
  not this unit's line. Of its five edits that had passed, the three that
  make the profile ask where it must not (the condition made always true,
  the rank's operand dropped, the rank asked of a key that does not exist)
  fail the case pass 5 was run against. The other two pass again and are the
  same program in effect: they drop operands that cannot change the outcome.
  A node that is not there is no scalar, and where the node is no scalar the
  detector's file name is empty, which no bundled name matches.
- *Three edits of the review's on NVIDIA's side* pass every test that starts
  no application: in `DeepStreamModelPreparation.cpp` the factory's width
  and height exchanged, in `Int8FrameSampler.h` `complete()` answering the
  other way, and in `Int8FrameSampler.cpp` the probe left on the pad when
  the sampler is destroyed. They are of the sampler's class above: only a
  launch that plays a sampling graph reaches them, and no test does. The
  sampling launch bears on them: the one above, and the review's own at
  base, head and base, which left the same 18 files by SHA-256.
- *What a session cannot show.* No session samples, and none shows what the
  saved configuration holds: the tool's page says so of this unit. The
  launches by precision and the sampling launch above are how those were
  shown, each once on one host. The sessions are recorded with the
  comparison tool at `e53f104c1`, from before the tool was on master. The
  merged tool records the plan's units together, in one pass on master after
  the last of them.
- *The start-up's times* are of pairs that the rule for a timed pair marks
  loaded, for the most part: the paired differences above are within what
  single pairs of one build differ by, and no more is claimed of them.
- *The Jetson's gate* is of `cf4186c55`, and its sessions are the three with
  the discard sink: no session with a render sink, no reference run and no
  archive was run there for this unit.
- *x86-64 as shipped* was not compared by symbol at the unit's own commits:
  the base's shipped objects were not kept. Its comparison there is the
  line-fixed one, and what the line numbers add as shipped is reasoned from
  the Jetson's. The second merge of master compared x86-64 as shipped: the
  functions that differ there are the line-fixed ones and those two.
- *A host without a device.* Every host the unit's tests ran on has an
  NVIDIA device. Inside a container without a GPU's device files, where CUDA
  finds none, `low_memory_detector_test` passes. `model_preparation_test`
  passes with 20 cases (21 with a device) and holds less: the cases of what
  a staged detector leaves, the cache's lock among them, need the device's
  name, and three edits of the review's that let the lock go early pass
  without a device. `model_preparation_launch_test` fails without one, by 11
  expectations: five of its fourteen launches end at the question of the
  device's name. The comments of both in the build file said less than this,
  and say it now.
- *Found by the review on the way, and master's as much as this unit's.* An
  interrupt that arrives while a launch prepares its models, after the
  caches' last look for one, is dropped, and the launch runs on: the signal
  guard turns the signal into a flag that only the two caches read, and
  nothing reads the flag once the guard's scope has ended. The review showed
  it with master's program. The guard is the same text at both sides, and it
  is not changed here.

**The first merge of master.** Master was first taken before the pull
request was opened: `9a687f435`, merged into `e00ddaa62` as `c4545c5c4`,
with no conflict. Master had changed 54 files since `f8aa9b789`, unit 13
among them. Of this unit's twelve files it touched one, the application's
build file, in other places; the other eleven are the bytes they were. Of
what the unit's sources read it changed four headers, `EncoderDimensions.h`,
`OutputLabel.h`, `Publication.h` and `CalibrationFailureProtocol.h`.
Measured as a later merge of master is, `9a687f435` against `c4545c5c4`:

- the outputs, in the gate's roots: on x86-64 9,185 of master's 9,310 are
  the same bytes at the merge, 125 differ and 46 are new. 107 of the 125
  differed before the merge, by their paths: of the 109 in which `e00ddaa62`
  differs from `f8aa9b789`, all but the application's test library's two
  archives, which this master makes under another name. The 46 are the 46.
  The other 18 are of targets master added with unit 13: `configurator.o`
  and its dependency file in two new tests that compile it, four test
  programs, that library's two `.lo` files, and two lists of files for each
  of four tests. Under ROCm, with no library path in the shell, 8,781 of
  8,781 are the same bytes and none is new. The compile command lines:
  master's 2,610 are at the merge with the same text on x86-64 and the same
  20 are new, and under ROCm 2,210 of 2,210 are the same text;
- by symbol, no new comparison: master's objects of `PipelineApp.cpp`,
  `configurator.cpp` and `Int8FrameSampler.cpp` are the bytes the base's
  were, and the merge's objects of those and of the two new sources are the
  bytes the head's were, so the comparison above is the comparison of master
  against the merge: as shipped, 22 of master's 24 such objects have a
  counterpart at the base and are its bytes (the other two are of unit 13's
  new tests), and 30 of the merge's 32 are the head's; in each of the two
  variants, 12 of 12 and 18 of 18. The linked program, optimised with
  `__LINE__` fixed, has the same 4,128 bytes more of `.text` at the merge
  than at master, 8,146,226 and 8,142,098, and every section differs by what
  it did;
- the tests on the RTX 4090's host: the unit's four tests ten times each,
  with 23 cases, 21 cases and 14 launches in each run; and the CUDA suite,
  464 tests of which 455 pass, 8 are skipped and one fails,
  `hstream_ui_test` in `test_camera_controls`, where an acknowledgement from
  the test's own stand-in for the runner timed out; run three more times at
  the merge, it passed each time. Master's ids are those less this unit's
  three: 451 pass there, the same 8 are skipped, and two fail that pass at
  the merge, `//scripts:benchmark_stitching_test` and
  `//src/libs/common:process_guard_deadline_test`. The ROCm test set at the
  merge has 384 that pass and 80 skipped, of 464;
- the target kinds: 1,389 rules at the merge. A ROCm build has 1,062 of them
  and leaves out 327 as NVIDIA-only; a CUDA build has 1,231 and leaves out
  157 as AMD-only and one by a constraint of its own. No problem in either.

The reference run, the start-up's times, the sessions, the launches, the
sampler's comparison and the sweep are of the commits before the merge, and
so is the Jetson's gate: master's changes touch none of this unit's new
files, and the application's objects that the unit changes are the bytes
that were measured.

**The second merge of master.** Master had moved again, with units 14, 8, 15
and 18 of this plan among its changes, and git could not merge it by itself:
`8de67d9e5`, merged into `466220a46` as `385defa6b`, with two conflicts. One
is a script's output, two rows of `docs/gpu-backend-provenance.md` that hold
a file's length. The other is the block of includes of `PipelineApp.h`: unit
14's `#include "BrowserSession.h"` stands directly above the include of
`Int8FrameSampler.h` that this unit removes, and the resolution keeps its
line and this unit's removal. The merge's tree is `git merge-tree`'s but for
those two paths. One function is edited by this unit and by a unit that went
in ahead: `createPipelines`, by unit 18, at three lines below the factory's
call. The merge is measured master against the merge, with no session,
launch comparison or timed run on the device: what the device says of the
unit stays as it was made, at the unit's head on its base. The device ran
tests alone at this merge: `model_preparation_test` and
`model_preparation_launch_test` ten times each, unit 15's
`factory_table_launch_test` once, and the CUDA suite once.

- the outputs, in one root: on x86-64 9,288 of master's 9,430 are the same
  bytes at the merge, 142 differ and 46 are new, the 46 of every comparison.
  The 142: 26 objects (`configurator.o` in 15 targets, `PipelineApp.o` and
  `Int8FrameSampler.o` in the three that take the application's sources, and
  the two tests that gained a case), 34 dependency files, 28 programs and
  files, 2 shared objects and 52 lists of files. Master's 2,632 compile
  command lines are at the merge with the same text and the same 20 are new.
  Under ROCm 8,819 of 8,819 outputs are the same bytes, none is new, and
  2,214 of 2,214 command lines are the same text;
- by symbol without optimisation, `__LINE__` fixed: 22 functions differ, 84
  are at master alone and 180 at the merge alone, and the three lists hold
  the names they hold at the unit's own commits, in the application, the
  guard and the test library. `createPipelines` is 12,983 bytes and 2,864
  instructions at both sides, of which 8 differ, the unit's own 8: the
  factory's call and the functions of the pointer's type. At the unit's own
  commits it is 12,957 bytes and 2,855 instructions: master's own change of
  it, unit 18's, is 26 bytes and 9 instructions and stands at both sides;
- optimised with `__LINE__` fixed: 59 of the application's 1,986 functions
  differ, where 71 did at the unit's own commits; 8 are at master alone and
  21 at the merge alone, the same two lists. As shipped 61 differ: those and
  `handle_intr` and `createMainLoop`, by a line number's immediate alone. 52
  of the 59 are among the 71. 19 of the 71 no longer differ,
  `check_for_interrupt`, the 400 ms timer, among them: it is 1,415 bytes and
  331 instructions at both sides. 7 differ that did not, each by a library
  function inlined at one side and called at the other. One of the 7 runs
  while frames flow: `perf_cb`, the performance timer's callback, once every
  measurement interval, which is five seconds in the structural file. It is
  4,023 bytes at master and 4,028 at the merge, 853 instructions and 854:
  the insert of a ten-character string into a stream is a call of
  `operator<<` at master and of the library's insert with the length at the
  merge, a map's walk has two registers exchanged, and two compares have
  their operands exchanged. The unit does not edit it, and the two forms are
  the compiler's own: at the unit's own commits the program's copy is 4,023
  bytes at both sides and the test library's 4,028 at the base and 4,023 at
  the head, and here the test library's is the same at both sides and the
  program's differs. The other six run at configuration or for a runtime
  command's line: `durably_publish_archive_cleanup_fallback` (the insert of
  an error's text into a stream is inlined at the merge),
  `enabled_source_video_paths` (a string's release is a call at master),
  `recover_stale_archive_work_files` with its unlikely part (the copy of a
  `stat` into an optional is a call at the merge),
  `is_preview_overlay_command` (the compiler's own copy of a string's
  constructor is called at other places), and `PipelineApp.o`'s copy of
  `YAML::detail::node::mark_defined` (the function calls itself at the merge
  where master has that call inlined; the linked program keeps a copy that
  is the same at both sides). Each of the seven has its line in the table
  the comparison is classed with, and the classing leaves no function
  without a class. The other functions that run while frames flow are as at
  the unit's own commits: `event_thread_func` 2,999 bytes at both sides,
  `remember_scoreboard_selection` 2,903 at both, `Observe` 361 at both,
  `Sample` 4,475 and 4,500. `createPipelines` is 11,073 bytes at master and
  11,039 at the merge, 2,258 instructions and 2,252; at the unit's own
  commits 11,009 and 10,960, and master's own change of it is 64 bytes and
  16 instructions. Of the linked program's 2,801 weak functions, 13 differ
  or are at one side alone;
- the tests on the RTX 4090's host at the merge. Without a device, each
  inside a container that has no GPU's device files:
  `low_memory_detector_test`, `model_preparation_test` with 20 cases,
  `configurator_persistence_test` and `pipeline_seek_admission_test` ten
  times each, passing each time, and the nine tests of units 15 and 18 that
  need no device once each, passing. With the device, in a build slot and
  outside the GPU's lock, at 06:53 PST on December 27:
  `model_preparation_launch_test` with 14 launches and
  `model_preparation_test` with 21 cases ten times each, passing each time,
  and unit 15's `factory_table_launch_test` once, passing. The CUDA suite
  once, from 06:54 to 07:05 PST, in a build slot: 477 tests, of which 467
  pass, 8 are skipped and 2 fail. One is `hstream_ui_test`, in
  `test_pipeline_buttons`: named, not run again. The other is master's new
  `runtime_worker_storage_test`, which run alone passes 3 of 3 at master and
  3 of 3 at the merge. By id against the first merge's suite, 13 tests are
  at the second alone, the ones master gained, none is at the first alone,
  and no status differs among the 464 both have. The ROCm test set has 477
  tests, of which 387 pass and 90 are skipped: against the first merge's,
  the same 13 more and no other status;
- the target kinds: 1,409 rules. A CUDA build has 1,251 and leaves out 157
  as AMD-only and one by a constraint of its own; a ROCm build has 1,068 and
  leaves out 341 as NVIDIA-only. No problem in either.

One commit stands on that merge, `fa7dec0e7`: the third new case of
`configurator_persistence_test`, three comments of the build file and the
launch test's own header. In the merge's root 9,474 of 9,476 outputs are the
same bytes at it, and the two are the test's object and its program: the
comments change no output.

**The third merge of master.** Master moved again before the push, by
https://github.com/cjolivier01/HockeyMONStream/pull/759, which is not of
this plan: `274905fca`, merged into `fa7dec0e7` as `ab8cad1a4`, without a
conflict, and the tree is git's own. Of this unit's files it changes
`PipelineApp.cpp`: two lines at the start of `main`, which this unit edits
70 lines below. The file has 10,955 lines at the merge where master's has
10,968: the unit's 13 fewer. Master against the merge, without the GPU but
for the launch tests: on x86-64 9,288 of master's 9,430 outputs are the same
bytes at the merge, 142 differ and 46 are new, by path the second merge's;
of the 38 objects among them all but three are the second merge's bytes:
`PipelineApp.o` in the two programs that compile `main`, and the persistence
test's; under ROCm 8,819 of 8,819 outputs are the same bytes and none is
new. Without optimisation, `__LINE__` fixed, the three lists hold the second
merge's names (22, 84 and 180), and `main` is 4,392 bytes and 1,015
instructions at both sides (master's two lines are 8 bytes and 2
instructions of them), with one instruction that differs, this unit's call.
As shipped, 55 functions differ, all among the second merge's 61, and the
functions that run while frames flow are the second merge's instruction for
instruction at the merge but `perf_cb`: it is 4,023 bytes at master and at
the merge here, the same at both sides. The tests at the merge: the unit's
four tests and the nine of units 15 and 18 that need no device, once each
inside a container without a GPU's device files, pass;
`model_preparation_launch_test` and unit 15's `factory_table_launch_test`,
once each at the device at 08:38 PST on December 27, in one short job at the
end of a hold of the GPU's lock, pass with 14 launches each. The target
kinds: 1,409 rules and the second merge's numbers in both configurations, no
problem in either. The ROCm test set: 477 tests, 387 pass and 90 are
skipped, the second merge's by id. No CUDA suite was run at this merge.
Master's provenance page was two lines behind its own `PipelineApp.cpp`
then.

**The fourth merge of master.** Master moved twice more while the third
merge was measured: unit 21 went in ahead
(https://github.com/cjolivier01/HockeyMONStream/pull/754, master
`91e1b5e86`), and then
https://github.com/cjolivier01/HockeyMONStream/pull/767, which is not of
this plan and has no path in common with this unit (master `f268f3495`). One
merge takes both: `f268f3495`, merged into `ab8cad1a4` as `126b242bd`, with
one conflict, in the script's page `docs/gpu-backend-provenance.md`: one
block of its first table, where this unit's side holds the rows of
`deepstream_dsfieldmask.cpp` and `PipelineApp.cpp` as they were, and
master's side its own row of `PipelineApp.cpp` and the new row of
`deepstream_hmaudio_bin.cpp`. It is settled by both sides' lines: master's
rows, with the number of lines the merged `PipelineApp.cpp` has, 10,922. The
merge's tree is `git merge-tree`'s but for that file, and the page by its
script at the merged tree is the page as settled. Git merges the plan,
`docs/amd-gpu.md`, the two build files, `PipelineApp.cpp` and
`configurator.cpp` by itself, and no function is edited by this unit and by
unit 21: that unit changes `configure_paced_local_playback`,
`pause_pipeline_for_model_initialization`, `set_render_audio_muted_runtime`,
`recreate_pipeline_impl` and `seek_runtime_sources` in `PipelineApp.cpp`,
and `post_config_pipeline` in `configurator.cpp`. The merge is measured in
two steps, master against the merge, without the GPU but for the launch
tests.

- against unit 21's tree, on a merge of `91e1b5e86` alone that is not on
  this branch: on x86-64 9,313 of master's 9,464 outputs are the same bytes,
  151 differ and 46 are new. By path they are the third merge's 142 and 46,
  and 9 more that differ, all of unit 21's two new tests that take this
  unit's change: `configurator_audio_start_test`, which compiles
  `configurator.cpp`, and `pipeline_render_audio_mute_test`, which links the
  application's test library. Under ROCm 8,819 of 8,819 outputs are the same
  bytes and none is new. Without optimisation, `__LINE__` fixed, 22
  functions differ, 84 are at master alone and 180 at the merge alone, and
  the three lists hold the third merge's names in the application, the guard
  and the test library. As shipped, the functions that run while frames flow
  are the third merge's instruction for instruction at the merge,
  `createPipelines` but for one line's number, and master against the merge
  they have the third merge's sizes, `perf_cb` the same at both sides. One
  function that runs for a message differs there and did not before:
  `handle_element_message`, the main loop's callback for an element message
  of the bus that the synchronous handler leaves. It tests the message's
  name for the operator's selection phase, a scoreboard selection, the
  materialized frames and the calibration's completion, once a message and
  for no frame, and neither this unit nor unit 21 edits it. It is 5,399
  bytes at master and 5,439 at the merge, 1,160 instructions and 1,167, its
  unlikely part 415 and 431: the lock of the application's mutex in the
  selection-phase branch is a call of `std::mutex::lock()` at master and
  inlined at the merge, and blocks stand in another order, the kind of
  difference `check_for_interrupt` had at the unit's own commits. Master
  against the merge it is 5,399 bytes at both sides at the unit's own
  commits, at the second merge and at the third. As shipped 70 functions
  differ at this tree where 55 did at the third merge, 49 in both, with the
  same 8 at master alone and 21 at the merge alone. The other twenty that
  did not differ before are in the objects of the two sources unit 21 also
  edits: that function's own unlikely part, and nineteen that are on no
  message's, frame's or timer's way: for a runtime command,
  `inspect_element_properties_runtime` with its unlikely part,
  `inspect_pipeline_graph_runtime` and `is_preview_overlay_command`; where
  the preview's sinks are configured, two lambdas of
  `configure_source_preview_sinks`; at configuration, `log_enabled_bins`,
  `finalize_rink_mask_input_precision`, a lambda of
  `configure_program_watch` with its unlikely part, the two destructors of
  `MaxOutputWidthCandidate`, the compiler's own copy of
  `YAML::Node::operator=`, one object's copy of
  `YAML::detail::node::mark_defined` and a vector's `emplace_back` of a
  string; at the recovery of an earlier run's working archives,
  `remove_archive_entry_if_owned` and a lambda of
  `recover_stale_archive_work_files` with its unlikely part; and where a
  temporary file's name is drawn, `std::mersenne_twister_engine`'s
  `_M_gen_rand`. Each has its line in the table the comparison is classed
  with, which leaves none of the 70 without a class. The tests: this unit's
  four, the nine of units 15 and 18 and unit 21's four that need no device,
  once each inside a container without a GPU's device files, pass; the two
  launch tests, once each at the device at 09:05 PST on December 27, in a
  short job at the GPU's lock, pass with 14 launches each. The target kinds:
  1,416 rules, of which a CUDA build has 1,258 and leaves out 157 as
  AMD-only and one by a constraint of its own, and a ROCm build has 1,068
  and leaves out 348 as NVIDIA-only; no problem in either;
- at the merge itself, against `f268f3495`: on x86-64 9,313 of master's
  9,464 outputs are the same bytes, 151 differ and 46 are new, by path the
  first step's sets, and each object among them is the bytes it had there;
  without optimisation, `__LINE__` fixed, the three lists of the first step,
  name for name; the seventeen tests pass once each, contained as before; as
  shipped the functions that run while frames flow have the sizes of the
  first step, `handle_element_message` 5,399 and 5,439 bytes among them. Not
  run again at this step: the launch tests; a ROCm test set, for which the
  third merge's stands; and the ROCm build, because at each of the four
  merges measured before it every ROCm output is master's byte for byte
  (8,781 of 8,781 at the first, 8,819 of 8,819 at the second, at the third
  and against unit 21's tree: the unit changes nothing a ROCm build makes),
  and this move of master has no path in common with the unit's change.

No CUDA suite was run at the third merge or at the fourth.

### Unit 17: windows and preview sinks

Not built. Its row is in [the order](#the-order).

### Unit 18: sources: flags, counts and elements

Built. Files: `ApplicationSources.h` and `DeepStreamApplicationSources.cpp`,
new, in `src/apps/apps-common`, with a target each; `PipelineApp.cpp`,
`configurator.cpp` and `deepstream_app.cpp`; one line of `PipelineApp.h`,
which names a test's access as a friend; and three tests' sources with their
targets, `ApplicationSourcesTest.cpp` beside NVIDIA's side and
`ApplicationSourcesAskersTest.py` and `ApplicationSourcesCallersTest.cpp`
beside the application. The manifest gets no line: the new files hold none
of the sample's text.

**The seam** is one header, `src/apps/apps-common/ApplicationSources.h`:
thirteen functions of `hm::sources`. Each takes the application's source bin
as a handle, `NvDsSrcParentBin*`, `const` where the function reads and takes
no lock. The header names the bin by a forward declaration and includes
GStreamer's header, `<optional>` and `<vector>`: nothing of the model and
nothing only NVIDIA's build has. A caller passes the address of the bin its
pipeline holds by value, so the handle is never null and no function tests
it.

| Function | What the application asks | NVIDIA's side, which is the read that was there |
| --- | --- | --- |
| `gboolean ExactPair(const NvDsSrcParentBin*)` | Are the sources two cameras whose frames are delivered in exact pairs | `uri_playlist_exact_pairing_enabled` |
| `gboolean HasPlaylist(const NvDsSrcParentBin*)` | Does a source play on a playlist's timeline | `has_uri_playlist` |
| `gboolean AllPlaylists(const NvDsSrcParentBin*)` | Is there a source, and is each of them a playlist | `num_bins > 0` and, over `sub_bins` to `num_bins`, `uri_list && num_uri_list > 0`: the expression `Configurator::prepare_initial_pipeline_position` had |
| `gboolean Live(const NvDsSrcParentBin*)` | Is a source live | `live_source` |
| `guint Count(const NvDsSrcParentBin*)` | How many sources were made | `num_bins` |
| `GstElement* Element(const NvDsSrcParentBin*)` | The element the pipeline adds and links | `bin` |
| `GstElement* Mux(const NvDsSrcParentBin*)` | The element that batches the sources, which takes the configuration's `streammux` settings | `streammux` |
| `gboolean MuxIsLossless(const NvDsSrcParentBin*)` | Were the sources given the mux that keeps every frame and passes ten-bit frames | `lossless_nvstreammux` |
| `void ForgetMux(NvDsSrcParentBin*)` | A statement, the one store: no mux has been made for these sources yet | `lossless_nvstreammux = FALSE` |
| `std::optional<FrameRate> PairFrameRate(const NvDsSrcParentBin*)` | The rate at which the first source delivers frames, which counts an exact pair's frames; nothing where that source has no configuration | `sub_bins[0].config`, and of it `camera_fps_n` and `camera_fps_d` |
| `std::vector<RecordedCamera> RecordedCameras(const NvDsSrcParentBin*)` | Each camera that plays a recording, in the sources' order: the element that takes its position, and whether it is a playlist | The loop of `recorded_camera_bins`, which was `configurator.cpp`'s, and for each camera its `bin` and `uri_list && num_uri_list` |
| `gboolean InitialOffsetsConfigured(const NvDsSrcParentBin*)` | Were the sources given the start's positions | `uri_playlist_initial_offsets_configured` |
| `gboolean InitialSeekPending(NvDsSrcParentBin*)` | Are the start's seeks still to be made | `uri_playlist_barrier_initialized` with no lock held, then `uri_playlist_initial_seek_pending` under `uri_playlist_barrier_mutex` |

`FrameRate`, a numerator and a denominator, and `RecordedCamera`, an element
and a flag, are structs of the header. An element is borrowed: no function
takes a reference to one.

There are thirteen because the 39 reads are thirteen questions. Six members
are read alone, at 14 places, and each is one question (`ExactPair`,
`HasPlaylist`, `Live`, `InitialOffsetsConfigured`, `MuxIsLossless`,
`Count`). Two elements are handed to GStreamer at three places (`Element`,
`Mux`). Twenty-one accesses are read together and are four questions:
`AllPlaylists` six, `RecordedCameras` nine, five of them in the function it
replaces, `InitialSeekPending` four and `PairFrameRate` two. The store is
one. One function over an enumeration of flags would be a getter for each
member under another spelling, and a place that named the wrong enumerator
would compile. The three questions about playlists stay three because they
are asked at different places, and `observe_processed_output` asks its one
for every output buffer of a run without a time limit.

There is no default and no table of hooks: a program links one definition of
the functions it reaches, and one that reaches a function and links no side
does not link. NVIDIA's side comes with `:deepstream_apps_common`, which
every NVIDIA program that compiles one of the three files already links, so
no other rule of the build changes.

**A bin that was never made, or was torn down.** The bin is a member of
`NvDsPipeline`, which the application's context holds by value and starts at
zero. `reset_pipeline_generation_state` assigns the whole record `{}` first
thing in `create_pipeline` and last thing in `destroy_pipeline`, and the
seek assigns the bin `{}` before it makes the sources again. So in both
states every member is zero and NVIDIA's functions answer what they read:
`FALSE` for the six flags and for `InitialSeekPending`, which takes no lock
where the barrier is not initialised; 0 for `Count`; null for `Element` and
`Mux`; nothing for `PairFrameRate`; no camera for `RecordedCameras`; and
`ForgetMux` stores `FALSE` over `FALSE`. No function tests whether the bin
was made. A zero bin takes the tests the reads have for any bin:
`AllPlaylists` finds no source, `PairFrameRate` no configuration of a first
source, and `InitialSeekPending` finds the barrier not initialised. That is
what the application read there before, because the side is those reads.

Each call stands in the statement its read stood in, so the application asks
in the state it read in. Two kinds of read moved by a few statements, on the
same thread, with nothing between that writes what is read. A recorded
camera's `uri_list`, `num_uri_list` and `bin` were read inside the loops of
`prepare_scoreboard_timeline` and `post_config_pipeline`, after the
scoreboard's clock was installed on the cameras before it or after those
were sent their seek; `RecordedCameras` reads them when the list is made,
before the loop. They are set where the sources are made and released where
they are destroyed, on the thread that does either, which is the thread the
two functions run on. And `bound_playback_frames` read the two numbers of
the frame rate where it counts the frames, after its tests; `PairFrameRate`
reads them with the pointer, before the tests. They are the configuration's:
filled before the pipeline is made, and written again by a decoder's pad
callback once its camera delivers. Nothing delivers at either call of
`bound_playback_frames`, which runs before preroll.

**The lock.** `position_initial_sources_if_ready` read
`uri_playlist_barrier_initialized` with no lock held and returned where it
was false; then locked `uri_playlist_barrier_mutex`, read
`uri_playlist_initial_seek_pending` and unlocked; then, where a seek was
pending, called `seek_uri_playlist_initial_positions` with no lock held.
`InitialSeekPending` is the first two steps in that order, and the
application makes the call, the third, where it answers true. The mutex is
held across the same one read as before, and the application holds no lock
of the bin across a call of the seam.

**The one store.** `create_pipeline` set `lossless_nvstreammux` to `FALSE`
before either way its sources are made, so that a pipeline whose sources are
one `nvmultiurisrcbin`, which never sets the flag, could not inherit an
earlier pipeline's answer to the stitcher's question. The store writes
`FALSE` over `FALSE` today: `create_pipeline` assigns the whole record `{}`
before it, which is newer than the store, and `create_multi_source_bin` sets
the flag itself. It is `ForgetMux`, at the store's place, and NVIDIA's side
is the store. It was not removed: a cut leaves NVIDIA's operations as they
are. And it was not moved into the creation step that lacks it: that would
be a statement added to `deepstream_source_bin.cpp`, at another point of the
run, on one of two paths. So NVIDIA's side is twelve reads and this store.

**State behind the seam.** None is added. Every member that is read stays in
the bin the pipeline holds, and the functions `deepstream_sources.h`
declares set them as before. A question asked twice reads twice.

**The 39 places**, by the count's script with one line an access, at the
unit's base, which is unit 13's head with master `f8aa9b789`:

| Function | Accesses on the source bin | Asks now |
| --- | --- | --- |
| `createPipelines` (`PipelineApp.cpp`) | 3: the pair's flag twice, the offsets' flag | `ExactPair` twice, `InitialOffsetsConfigured` |
| `bound_playback_frames` | 3: `sub_bins[0]`, its `config`, the pair's flag | `PairFrameRate`, `ExactPair` |
| `playback_horizon_ns` | 1: the pair's flag | `ExactPair` |
| `collect_progress_metrics` | 1: `has_uri_playlist` | `HasPlaylist` |
| `position_initial_sources_if_ready` | 4: `uri_playlist_barrier_initialized`, the mutex twice, `uri_playlist_initial_seek_pending` | `InitialSeekPending` |
| `observe_processed_output` | 1: `has_uri_playlist` | `HasPlaylist` |
| `recorded_camera_bins` (`configurator.cpp`) | 5: `sub_bins`, a source's `bin`, its `config` three times | The function is gone: its loop is NVIDIA's `RecordedCameras` |
| `prepare_scoreboard_timeline` | 4: `live_source`, and a camera's `uri_list`, `num_uri_list` and `bin` | `Live`, `RecordedCameras` |
| `Configurator::prepare_initial_pipeline_position` | 7: the pair's flag, `num_bins` twice, `sub_bins` twice, a source's `uri_list` and `num_uri_list` | `ExactPair`, `AllPlaylists` |
| `Configurator::post_config_pipeline` | 4: the pair's flag, the offsets' flag, `live_source`, a camera's `bin` | `ExactPair`, `InitialOffsetsConfigured`, `Live`, `RecordedCameras` |
| `create_common_elements` (`deepstream_app.cpp`) | 1: `lossless_nvstreammux` | `MuxIsLossless` |
| `create_pipeline` | 6: `lossless_nvstreammux` stored, `bin` twice, `streammux`, `num_bins`, and `sub_bins` handed to `create_hmaudio_bin` | `ForgetMux`, `Element` twice, `Mux`, `Count`; the sixth stays |

That is the plan's 40 in its twelve functions. The fortieth is not this
unit's: the `sub_bins` that `create_pipeline` hands to `create_hmaudio_bin`
is the audio builder's argument, which [unit 21](#the-order) changes with
the builder, and the line stands as it stood. At the head the script finds
that one access in the twelve functions and 73 on the source bin in the four
files where the base has 112; the sink bin's 62 are as they were. The eleven
functions that are left name the seam at 23 places.

Beyond the count, in the twelve functions. The type's name:
`recorded_camera_bins` returned a vector of `NvDsSrcBin*`, and the test for
playlists took a `const NvDsSrcBin&`. The search counts accesses, not a type
named, and both went with the code that moved: `configurator.cpp` does not
name `NvDsSrcBin` at the head. A reference to the bin itself (`auto& sources
= app_ctx->pipeline.multi_src_bin;`) stays where it is: it is the handle.
Not this unit's and left as they stand: the audio bin's element in the two
configurator functions (unit 21), and the calls through
`deepstream_sources.h` in the twelve, which an AMD side answers as calls
already. `try_complete_runtime_seek` reads `has_uri_playlist` beside a call
of `playback_horizon_ns`: that read is among [unit 19](#the-order)'s, which
asks `HasPlaylist` there.

**Where the plan was wrong.**

- Its row says that 40 fields become calls. 39 do; the fortieth is unit
  21's, above.
- The interface of seam 1 says "a function for each flag and count the
  application reads". There are thirteen functions for 39 accesses, because
  the application reads 21 of them together: a function a member would have
  handed the playlists' test, the list of recorded cameras and the read
  under the lock to every side as code of the shared files.
- The same sentence puts what units 18 to 20 add with "the functions of
  `deepstream_sources.h`". They are in a header of their own.
  `deepstream_sources.h` is a rebuilt file of the model that a ROCm build
  publishes and that nearly every compile action of the application reads
  through `deepstream_app.h`: a line added to it is one more output of a
  ROCm build with other bytes and a new action for each of those. The new
  header changes neither, and it names nothing of the model, which the
  seek's steps and teardown of units 19 and 20 are not part of either.
- The row's write. The plan counts a write among the 40 and does not say
  what it is for. It is the store above, which is dead today and stays,
  behind `ForgetMux`.

The plan's numbers for seam 1 (121 fields, 40 of them this unit's) are its
counts when it was written and stand in its text.

**What moved**, by tokens. Four pieces left the shared files for NVIDIA's
side, 166 tokens at the base (62 + 57 + 33 + 14), and each differs from its
new text in the handle's spelling and in what it returns, and in nothing
else:

| What | From | Tokens at the base, and in NVIDIA's side | What differs |
| --- | --- | --- | --- |
| The list of recorded cameras | `recorded_camera_bins`, `configurator.cpp` | 62, 70 | The element's type, `RecordedCamera` for `NvDsSrcBin*`; `sources->` for `pipeline.multi_src_bin.`; and what is pushed, the camera's element with its playlist test, for the source's address |
| The test for playlists | `Configurator::prepare_initial_pipeline_position` | 57, 46 | `sources->` for `pipeline.multi_src_bin.` four times, the first with `return` for the declaration of a `bool` |
| The pending initial seek under its lock | `position_initial_sources_if_ready`, `PipelineApp.cpp` | 33, 34 | `->` for `.` four times, and `return FALSE` for `return` |
| The read of the first source's configuration | `bound_playback_frames`, `PipelineApp.cpp` | 14, 14 | `->` for `.` |

The first three pieces are the bodies of `RecordedCameras`, `AllPlaylists`
and `InitialSeekPending`. The fourth is the first of `PairFrameRate`'s 3
statements. The second is a test the side adds, `if (!clock) return
std::nullopt;`: the caller tested the pointer before it read the rate's two
numbers, and the side, which hands both back at once, tests it before it
reads them. The third reads those two numbers, the members the caller read
where it counted the frames. The nine other functions of NVIDIA's side are
one statement each: the member the caller read, and in `ForgetMux` the
store. In the three shared files 64 runs of tokens differ between base and
head: the include line in each, and at each place the member's name gone and
the call's name come, with the list's element where a loop used it.

**NVIDIA's side is a library of its own**,
`:deepstream_application_sources`, which `:deepstream_apps_common` names
after the dependencies it had: last at the unit's own head, and since the
second merge of master before unit 15's `:deepstream_factory_table`, which
stands last. On a link line the side does not stand last either: it depends
on the model, which names `video_converter`, `archive_interpolation` and
`gst_plugin_properties`, and a line puts a library before what it depends
on, so those three stand behind the side where the base's line had them
earlier (the measure below has every line). It stands in
`src/apps/apps-common`, beside `deepstream_source_bin.cpp`, whose state it
reads, and not in that file: the file carries `LicenseRef-NvidiaProprietary`
and stays tagged, and what this unit writes is the repository's. It is not
beside its callers in `src/apps/hstream-cli` because the targets that
compile `configurator.cpp` or `deepstream_app.cpp` without the application's
other sources link `:deepstream_apps_common`, and so get the side with no
change to their rules. And it is a target of its own, not a seventh source
of `:deepstream_apps_common`: that library's rule and unit 9's section
said "NVIDIA's six sources", and a target gives the side a test that links
nothing else of the application. The header's target,
`:application_sources`, builds for both backends and has no include prefix:
a source names it by its path from the repository's root, so a target that
depends on it gets no directory on its compile line.

**Whose text moved.** `PipelineApp.cpp` and `deepstream_app.cpp` are built
on the sample's files; `configurator.cpp` is not.
`scripts/application_residue.py` at the unit's first commit, with the two
new files named beside the 74 it measures, gives NVIDIA's side this row: 81
lines; no base in the manifest, so it is measured against the closest file
of the pinned commit, a parser of the SDK's YOLO sample that makes no row of
the report, with 1% of its runs there and 0% of that file's in it; and by
column:

- *In the base, 3*: its three `#include` lines.
- *Elsewhere in 9.2, 0*, *earlier only, 0*, *later commits, 0*.
- *First commit, 58*: the lines that are new with the file, the four moved
  pieces among them. None of those is a line the sample's files or an
  earlier release's have.

The header's row: 84 lines; closest file a header of the SDK's that makes no
row either, 3% and 2%; 2 in the base, 1 elsewhere in 9.2 (an `#include`
line), 0 earlier only, 25 first commit, 0 later commits. So neither file
opens with a notice or has a line of the manifest.
`docs/gpu-backend-provenance.md` is the report script's output at this tree:
no row for either new file, and 2 rows moved against master's file, each by
the unit's own change of the file: `deepstream_app.cpp` at 2,797 lines where
it read 2,795, with 48% of its runs in any file of the SDK where it read
49%, and `PipelineApp.cpp` at 10,966 lines where it read 10,969 (at the
unit's own head, against its base, 2,796 for 2,794 and 10,950 for 10,953).
Run at the base, the script gives the file the base has, byte for byte.

**Where the lines of the three files stand.** A line the base has at L
stands at:

| File | L at the base | Stands at |
| --- | --- | --- |
| `PipelineApp.cpp`, 10,953 lines, 10,950 at the head | 1 to 81 | L |
| | 82 to 8400 | L + 1 |
| | 8407 to 9757 | L - 4 |
| | 9759 to 10953 | L - 3 |
| `configurator.cpp`, 9,969 lines, 9,957 at the head | 1 to 105 | L |
| | 106 to 9604 | L + 1 |
| | 9615 to 9773 | L - 9 |
| | 9778 to 9969 | L - 12 |
| `deepstream_app.cpp`, 2,794 lines, 2,796 at the head | 1 to 38 | L |
| | 39 to 2340 | L + 1 |
| | 2342 to 2794 | L + 2 |

The lines between two rows are the ones the unit changed, and so are these
inside a row: 2040, 2069, 2078, 4664, 4665, 4670, 4711 and 4787 of
`PipelineApp.cpp`; 9628, 9637, 9640, 9642, 9647, 9742, 9797, 9820, 9848,
9857, 9859 and 9863 of `configurator.cpp`; and 1747, 1962, 1989, 2011 and
2334 of `deepstream_app.cpp`. The count for the performance measurement, the
base's line 2341, is two lines at the head, which with the include line is
why `deepstream_app.cpp` grows by two; the link of the sources to what
follows them is one line at both.

**The tests.** Three targets, NVIDIA-only, in the ordinary suite.

- `//src/apps/apps-common:application_sources_test` links NVIDIA's side with
  the model alone and asks each of the thirteen functions over source bins
  it fills by hand: a bin that was never made; one flag set at a time, so
  that a function which read its neighbour's member would answer for the
  wrong one; the count and the two elements; `ForgetMux` over a bin whose
  every other byte is set, which has to change that one member; the frame
  rate with and without a first source's configuration; the playlists' test
  over every way a source fails it; the recorded cameras over every type of
  source, over sources without an element or a configuration, and in the
  array's last place; and the pending initial seek held to its lock from a
  second thread, which has to wait while the test holds the mutex and has to
  return at once, mutex held or not, where the barrier is not initialised.
  After each question on its own thread the test tries the lock, so a
  question that kept it fails there. It makes no element and starts nothing.
- `//src/apps/hstream-cli:application_sources_callers_test` links the
  application's test library, which holds the three files, and defines the
  thirteen functions itself: its definitions are the program's own and are
  the ones called. Each writes down that it was asked, and about which bin,
  and answers what the case set, whatever the bin's members hold. So a case
  gives the seam one answer and the bin the other, and what the application
  does says which it went by; NVIDIA's side cannot show that, because it
  reads the members. The cases run the functions that ask with no pipeline
  that plays: the horizon, the progress record, the outputs' observer, the
  initial seeks, the bound of a timed run and `createPipelines`, where the
  question about the sources' positions has to come after the positioning;
  the positioning before and after preroll, with stand-ins for the cameras,
  a scoreboard camera configured and not, readings on and off, sources live
  and recorded; and `create_pipeline`, for sources without a camera: plain,
  with a stand-in for the bin's element and one for its mux, measured, and
  with a stitcher of eight bits and of ten behind a mux that is and is not
  lossless, where a stitcher that is refused for its mux is not put into the
  pipeline.
- `//src/apps/hstream-cli:application_sources_askers_test` reads the three
  files. The eleven functions hand the bin on, name no member of it, also
  not behind parentheses, through a reference to a reference or of a copy,
  and ask what its table says, as often: 23 calls. A member named any other
  way than those it does not see: a reference made with braces, a cast, a
  macro and others, listed under what no check holds. `create_pipeline`
  might name `multi_src_bin.sub_bins` once, in the call of
  `create_hmaudio_bin`, until that call handed the bin itself on and
  [unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission)'s
  merge of that change took the allowance out,
  and `configurator.cpp` names no type of a source. On NVIDIA a function
  that read the member again where it asks would launch as it did, because
  the side reads that member, so no launch tells the two apart: this test
  does, and over the base's three files it fails with 40 lines.

The three pass on x86-64 and natively on the Jetson. With the checks added
after the head the three pass unedited wherever they were run since: in the
single edits' container on ripper, as the control before the edits, at
`b41693ce2` and at `a1ae4a5eb`; natively on the Jetson at `a1ae4a5eb` (3 of
3); at the first merge `89dfe6c2a`, ten times each on the RTX 4090's host,
in the CUDA suite there, and on ripper; and at the second, `dd8dc3e50`, ten
times each there beside unit 15's seven, and in the suite. After `a1ae4a5eb`
only the docstring of the test that reads the sources changed (`36805b11d`,
and `f178bcf36` after the first merge); as it now stands that test passes
over the head's three files and fails with 40 lines over the base's. None of
the three needs a GPU: the single edits below run them, and five of the
repository's tests that compile an edited file, inside a container that
holds no device file of a GPU, and the unedited tree's tests pass there in
each of its clones. That is not the whole of it. The callers' test starts
GStreamer, and starts it before it gives itself a home of its own, so the
registry of plugins is its caller's, as for the suite's other tests that
start GStreamer: with a home of its own at that point every plugin would be
scanned at each run. Where a host has the device's files the test's own
process opens them: on the RTX 4090's host `/dev/nvidiactl`, `/dev/nvidia0`
and `/dev/nvidia-uvm`, 24 opens in a run, and the plugin scanner 924 more
when the registry is new, once with 386 MiB on the device; on the Jetson
`/dev/nvmap`, a render node and the fence. Those are the test's file calls
as traced in review on the two hosts. The side's test and the reading of the
sources open no device.

**Single edits.** The list is made by rule, by the script the cut units
share, and was made at the unit's first commit before an edit was run: 99
edits. Every place of NVIDIA's side (32 edits) is edited by each of the
script's sixteen operators that applies there: the condition of an `if` or
of a `?:` made true and made false, an operand of `&&` or `||` dropped, a
`!` dropped, a comparison turned, a `return` in a branch removed, a
statement that is a call or an assignment deleted, a number changed. The
lines of the three files that the unit touched (38 edits of
`PipelineApp.cpp`, 19 of `configurator.cpp`, 10 of `deepstream_app.cpp`) are
edited by the operators it applies by default, where one applies: none
applies to ten of the changed lines, each a question whose answer is stored
or handed on (`PipelineApp.cpp` 4665, 4671 and 4712; `configurator.cpp`
9619, 9628, 9631, 9765, 9845 and 9847; `deepstream_app.cpp` 1748). Each edit
is built on ripper, in a clone at the tests' commit, and the unit's three
tests and five of the repository's that compile the edited file are run
against it, the cheapest first, each under a time limit, in a memory scope
and inside a container that holds no device file of a GPU; the unedited
tree's tests pass that way first.

Of the 99, 1 does not build, 97 fail a test and 1 passes every test with
other bytes in the test library. The test that fails first is the side's own
for 31, the callers' for 54 and the reading of the sources for 12. No edit
of NVIDIA's side that builds, of `PipelineApp.cpp` or of `configurator.cpp`
passes. The one that passes is of `deepstream_app.cpp` and leaves the
failure of `set_streammux_properties` unheeded, where the unit changed an
argument and not the test of the result: no input makes that function fail
(its one `return` follows `ret = TRUE`, and each statement before it is a
`g_object_set`, which returns nothing), so the edit changes nothing a call
can reach.

Two edits ended otherwise at `d3be06e64` and are held by checks added since.
With the failure of `create_hmstitcher_bin` left unheeded the pipeline's
creation fails one step later, and the callers' test expected only that the
creation fails: the edit passed. The case now reads where the creation
ended, that the stitcher which was refused is not in the pipeline
(`b41693ce2`), and the edit fails. With the unlock deleted in
`InitialSeekPending` the side's test did not end: its next question on the
same thread waited for the lock that thread held, and the test's time limit
ended it. The test now tries the lock after each question (`a1ae4a5eb`), and
the edit fails an expectation. 96 of the results are of `d3be06e64`, 1 of
`b41693ce2` and 2 of `a1ae4a5eb`: those two edits and the one that passes,
run again.

Edits of kinds the list's operators do not make were made in review,
eighteen: a question asked at another place or of another member, a
statement moved, a lock taken elsewhere. At `d3be06e64` seventeen of them
fail and one passed: with the question about the sources' positions asked
before the positioning in `createPipelines`, each test passed, and a launch
that gives the sources positions would not have armed the start's seeks. The
callers' test now holds the order of the two questions (`a3bda8490`), and at
`a1ae4a5eb`, where the eighteen were run again, 18 of the 18 fail.

The ten lines the list has no edit of were edited by hand once its results
were in, each given a wrong answer with the question still asked: the answer
turned, taken as nothing or as no camera, the rate's two numbers exchanged,
each camera taken for the first. Run the same way, 10 of the 10 fail: each
passes the reading of the sources, which is run first and counts the
questions, and fails the callers' test (10).

**Measure.** The base against the head, by the gate every cut shows. The
base is `5e8e6f249`, unit 13's head, which master holds since unit 13
landed; the head is `d3be06e64`, the tests' commit. After it the branch
changes no code of the application: `5d0ed0786` changes one line of a
comment in the seam's header, and `b41693ce2` to `36805b11d` add checks to
the three tests (above). It then took master in two merges, `89dfe6c2a` and
`dd8dc3e50`, which are measured apart, further down. The unit's first
commit, `893c9777d`, holds the seam, NVIDIA's side and the three files as
the head has them. The head adds the three tests and one line of
`PipelineApp.h`, which names the callers' test's access as a friend: with
it, 9,406 of the 9,406 outputs of `893c9777d` on x86-64 are the same bytes
at `d3be06e64`, and 8,782 of 8,782 under ROCm. The comparisons by symbol are
of `5e8e6f249` and `893c9777d`. The hashes, the command lines, the tests and
the target kinds are of `5e8e6f249` and `d3be06e64`, except on the Jetson,
whose hashes and command lines are of `5e8e6f249` and `893c9777d`, a tree
without that line. The objects compared were built on ripper; the programs
that the reference run, the sessions and the launches ran are the RTX 4090
host's builds of `5e8e6f249` and `d3be06e64`, `78f7ce054c35` and
`da7206a73daa` by the first twelve digits of their SHA-256.

- **The outputs.** On each host the base and then the head were built in one
  clone and one output root, with no disk cache and no remote one: the
  base's build ran every action, and a later one the actions whose inputs
  had changed. On x86-64, on ripper, that is 8,003 processes at the base,
  639 at the unit's first commit, with 7,370 actions taken from the root as
  they stood, and 38 at the tests' commit; under ROCm, on rocky, 7,461 and
  then 9. One manual target that compiles `configurator.cpp` links at
  neither side: `//src/apps/hstream-cli:configurator_scoreboard_uri_test`,
  the repository's hardware test of
  `Configurator::prepare_initial_pipeline_position` and
  `Configurator::post_config_pipeline` over a real source of the plain URI
  type. Its link ends with `undefined reference to 'nppiResize_8u_C4R_Ctx'`,
  in `gst-videoprep`'s `algorithm-base` library, in the 3 snapshots made on
  x86-64 and the 2 made on the Jetson, base and head alike, so those builds
  end with status 1, its program is in neither set of outputs, and the test
  ran nowhere. Its object of `configurator.cpp` is among the objects
  compared. On x86-64 9,183 of the base's 9,398 are the same bytes at the
  head; 215 differ; 30 are only the head's, the new library and the three
  tests with their files. What differs: the 27 objects of the three files in
  the targets that compile one, with their dependency files; the test
  library's two archives and two shared objects; 98 runfiles manifests,
  which list the new library's shared object; and 59 programs. Under ROCm
  8,781 of 8,781 are the same bytes, none differs, and one is only the
  head's: the licence check of the header's target.
- **The 59 programs.** Each of the 59 was kept at both sides and compared by
  symbol, with what the linker fills in named or set aside: 14 hold other
  code, which are the 13 that hold an object of the three files (the
  application, `configurator_guard` and eleven tests) and
  `sample_features_in_static_library_test`, which links the test library's
  archive. The other 45 compile none of the unit's sources and hold the same
  symbols with the same bytes at both sides; their bytes differ because
  their link lines do. The link command of each of the 59 was read at both
  sides. The head's names NVIDIA's side, as a shared object on 47 lines and
  as an object on 12, and inputs that both sides name stand at another place
  on it: `video_converter` and `archive_interpolation` on 59 lines,
  `gst_plugin_properties` on 57, and more than those three on 16, yaml-cpp's
  among them, 38 at most. On the application's own line the side stands at
  349 of 632 inputs and the three right behind it (VideoConverter.o 144 ->
  350, ArchiveInterpolation.o 145 -> 351, gst_plugin_properties.o 184 ->
  352). The order in which a program runs its initialisers does not change
  with it: `.init_array` names the same functions in the same order at both
  sides in 59 of the 59. Of the 45, 36 are linked against their
  dependencies' shared objects and need one library more at the head, so
  that their sections lie elsewhere. The other 9 link their dependencies'
  objects, need the same libraries at both sides and take nothing from the
  side's object: 9 of the 9 define no function of the seam. 7 of them differ
  in 10 sections and no other, each a table (`.note.gnu.build-id`,
  `.dynsym`, `.dynstr`, `.gnu.version`, `.gnu.version_r`, `.rela.dyn`,
  `.rela.plt`, `.dynamic`, `.symtab`, `.strtab`), and in 7 of the 7 the
  functions stand in the same order at both sides. The other two,
  `uri_playlist_switch_test` and `tracker_reid_native_test`, differ in 25
  and 27 sections, `.text` among them: 38 and 34 inputs stand at another
  place on their lines, they hold code of some of those, and 16 and 149 of
  their functions stand at another place among the others, each with the
  bytes it had.
- **The compile command lines**: the 2,626 both have on x86-64 are
  identical, and six are only the head's, two each for NVIDIA's side, its
  test and the callers' test; the 2,210 both have under ROCm, on rocky, are
  identical and neither side has one the other lacks.
- **Unoptimised, by symbol** (`-O0 -D__LINE__=0`, the three files' objects
  and, at the head, NVIDIA's side): of 19,901 functions at the base and
  19,940 at the head, 19,829 are the same instructions, 11 differ, which are
  the eleven that ask, 61 are only the base's and 100 only the head's. Only
  the base has `recorded_camera_bins` and what the compiler instantiated for
  its vector of `NvDsSrcBin*` and for the playlists' test; only the head has
  the seam's thirteen and the same instances for the vector of
  `RecordedCamera`, for the optional frame rate and for the test at its new
  place. Inside the eleven, 39 places differ, a place being a run of
  instructions that differ with the runs within four instructions of it: 24
  hold a call of the seam, and 9 of those are nothing else, one load or one
  store at the base and the bin made the argument and the call at the head;
  10 call a member of the vector of cameras where the base calls it of the
  vector of sources; 2 call a member of the optional frame rate; 2 save or
  restore a register; and one is the end of the block that left
  `position_initial_sources_if_ready`, a jump and a `nop`. The places that
  are more than the call hold what the compiler arranges around it: the
  other arguments of the statement set up in another order, a value kept in
  a register across the call, a `gboolean` that a function returned tested
  where an `int` was loaded, and, where a piece moved, the piece:
  `g_mutex_lock` and `g_mutex_unlock`, the playlists' test and the call of
  `recorded_camera_bins` are named only by the base. The objects name the
  seam 25 times where the sources name it 23 times: the sample's link macro
  writes its argument three times, once for the link and twice in its
  failure message, as it wrote the member.
- **Optimised, by symbol** (the build's options, `__LINE__` fixed): of 2,000
  functions both sides have by name, 1,962 are the same instructions and 38
  differ. 12 are edited: nine of the eleven and three of their cold parts;
  the other two, `create_common_elements` and `prepare_scoreboard_timeline`,
  have no symbol of their own there, at either side: the compiler puts each
  into its one caller. 20 are functions of the three files that the unit did
  not touch and 6 are inline functions of headers (yaml-cpp's and Abseil's):
  for each the log gives the sizes and whether numbers, the symbols named or
  the instructions differ. 3 are only the base's and 17 only the head's,
  which are the seam's thirteen, one cold part and the vector's three
  instances at their new element. The seam's functions are not inlined into
  their callers, which are in other objects of a build without link-time
  optimisation: `ExactPair`, `HasPlaylist`, `Live`,
  `InitialOffsetsConfigured`, `MuxIsLossless` and `Count` are 11 bytes each,
  a load and a return; `Element` 8, `Mux` 9, `ForgetMux` 15, `PairFrameRate`
  47, `InitialSeekPending` 68, `RecordedCameras` 221 and 29, `AllPlaylists`
  389.
- **What runs for a buffer, a record or a message**, by its instructions,
  from the unit's own objects as they ship: x86-64's built on ripper, the
  board's built on the board. `observe_processed_output` runs for every
  completed output buffer. With a time limit, which the reference run has,
  the limit's test stands before the question in the same condition, and the
  function calls nothing it did not call. Without one it calls `HasPlaylist`
  once a buffer where it read the member in line: 3 instructions on x86-64,
  an `endbr64`, a load and a return (11 bytes), and 3 on the board, an add
  that forms the member's address, a load and a return (12 bytes). The
  function itself is 1,553 bytes at the base and 1,537 at the head on
  x86-64, 384 and 383 instructions; on the board 1,376 and 1,368 bytes, 344
  and 342 instructions. `collect_progress_metrics` asks the same question
  under the same test once a progress record: 1,366 and 1,384 bytes on
  x86-64, 1,060 and 1,060 on the board. `position_initial_sources_if_ready`
  runs at the sources' message that the start's seeks can be made and while
  a seek waits. It calls `InitialSeekPending`, 68 bytes on x86-64 and 80 on
  the board: the flag's read, then the lock, the read and the unlock, the
  same lock at the same points as the lines that left the function, which is
  352 and 288 bytes on x86-64 and 376 and 312 on the board. In each of the
  three, on both, no instruction names a function of the seam at the base
  and one does at the head. `playback_horizon_ns` runs at a pipeline's first
  progress record and at a seek: 1,818 bytes at the base and 1,841 at the
  head on x86-64, 1,800 and 1,764 bytes on the board. The other edited
  functions run once a pipeline or once a start. Of the unedited functions
  that differ, one runs while frames flow, and only in the x86-64 objects
  compared, which are ripper's build: `check_for_interrupt`, which a timer
  runs every 400 ms, 1,422 bytes at the base and 1,415 at the head. The
  others are of configuration, of the recovery of archives at start-up, of
  the preview's configuration and of commands a run is given, with
  destructors of header types; the logs class each. Counted in the head's
  program under a debugger that counts each entry and lets the program go
  on. A run that a time limit bounds (600 pairs) enters the thirteen 13
  times in all and `HasPlaylist` never: counted in review, 12 before the
  first picture and one, the horizon's `ExactPair`, at the first progress
  record. A run that nothing bounds, to the recording's end, enters them 339
  times: `HasPlaylist` 328 times, 327 of them from
  `observe_processed_output`, which is entered 327 times where the cropper
  draws 328 pictures, and 1 from `collect_progress_metrics`, which is
  entered 1 time, for the run's 1 progress record; the other 11 entries are
  the start's and, with the progress record, that one of the horizon's.

- **The linked program**, the snapshots' own `hstream-cli`: 27,642,496 bytes
  at the base and 27,643,752 at the head; its `.text` is 8,141,618 bytes at
  both.
- **The CUDA suite** on the RTX 4090's host, by test id. At the base 460
  tests: 452 pass and 8 are skipped (unit 13's run of its head but for the
  plan's text, `e62459110`). At the head 463: 454 pass, 8 are skipped and
  one fails. By test id: 3 are only the head's, the unit's three, which
  pass; 459 have the same status; and one has another,
  `//src/apps/hstream-ui:managed_publication_test`, a test of the desktop
  with a stand-in runner, which waits fifteen seconds for a publication to
  finish. Run alone, 10 times at each side, it passes every time: in 8.6 to
  43.4 s at the base and 5.8 to 9.7 s at the head, where the suite's failed
  run took 22.0 s. On ripper the unit's three tests, nine of the
  repository's that compile one of the three files, link the library that
  does or hold the library's parts and the application's header, and
  `//scripts/...` pass at the head: 56 pass and 1 is skipped, the AMD-only
  `//scripts:deepstream_mux_copies_test`, which a CUDA build leaves out. The
  target kinds at the head, asked of a CUDA build on ripper and of a ROCm
  build on rocky: a CUDA build has 1,229 of the 1,387 rules and leaves out
  157 as AMD-only and 1 by a constraint of its own, a ROCm build has 1,063
  and leaves out 324 as NVIDIA-only, and neither has a problem.
- **The reference run**, base and head in turn on the RTX 4090, the side
  that goes first changing every round, three pairs a profile; the device's
  other programs were read at both ends of every run and no pair had to be
  set aside. Standard profile: 77.185, 77.330, 77.402 fps at the base and
  77.160, 77.306, 77.415 at the head, head minus base by pair -0.03%,
  -0.03%, +0.02%. Low profile: 67.679, 68.870, 68.007 and 68.352, 68.392,
  68.135, by pair +0.99%, -0.69%, +0.19%. The device's memory above the
  level before a run, in MiB: standard, base 7,216, 7,216, 7,347; head
  7,216, 7,216, 7,216; low, base 4,876, 4,876, 4,876; head 4,876, 4,876,
  4,876. The run's own comparison holds in both profiles.
- **Start-up.** The unit's functions run in two of start-up's stages,
  `pipeline`, the creation, and `video`, the positioning. Over 41 rounds
  made in turn on the RTX 4090 (the reference run's six, eight of the
  launches below, each with the base twice, and the 27 pairs of recordings
  of the nine sessions that play), the head printed the base's 16 records,
  by step and detail, in the base's order in 41 of 41. Head minus base by
  round, in milliseconds at the median: `pipeline` -5.3 (25 rounds faster,
  16 slower; the median of the base's 49 launches is 184.4 and of the head's
  41 180.9); `video` +5.6 (19 and 22; medians 1663.9 and 1677.4);
  `first-batch` -1.7 (25 and 16); the stages' sum to the first batch +17.4
  (20 and 21; medians 5160.2 and 5153.0). In the 8 rounds with two launches
  of the base, its second launch minus its first is -12.4 for `pipeline`,
  -11.3 for `video` and -0.2 for `first-batch`, which is what the method
  makes of one program. The spread between launches is start-up's reading of
  files, at both sides alike: the step `artifacts`, which hashes the game's
  saved calibration before a pipeline is made, takes 722.5 to 11761.2 ms at
  the base and 702.9 to 18526.2 at the head over these launches.
- **The sessions**, with the session comparison of [unit
  8](#unit-8-the-session-comparison) at its commit `bf35f97ef`. The thirteen
  sessions that need no window, three recordings a side, base and head in
  turn: 78 recordings of 13 sessions, 78 ran to their end and are equal, 0
  differ, 0 set aside; each side against itself is equal too. The
  application's whole output, with numbers, times, addresses and paths
  replaced, has 10 lines that recordings of only one side print: 9 are lines
  of the terminal's progress display, whose bar and speed differ from run to
  run, and 1 is a line of GStreamer's, `gst_segment_clip: assertion
  'segment->format == format' failed`, which one recording of `seek` at the
  base has and no other; the tool's page knows it of seeks. What the
  comparison reads as any value, raw from the recordings: the pairs a
  bounded run delivers (300 and 180), the horizon of every progress record
  (5 s and 3 s where a limit bounds the run; where nothing does, the rest of
  the recording: 5,187,457,837,505 ns from a start a minute in, in `keys`,
  `mute`, `seek`, `browser-preview`, `browser-seek`, and 4,492,457,837,505
  ns in `source-error`, which starts 755 s in), the position each camera is
  given at the start and after each seek, the topology's generations and the
  pictures drawn are the same values at both sides in each of the thirteen
  sessions (0 compared values are at one side only); a session that its own
  key ends draws another count of pictures each time, at the base too, and
  that count is printed and not compared.
- **What no session does**, by launches on a private copy of the reference
  game made new for each launch: the base's program, the head's, the base's
  again, so that what two launches of one program print differently is known
  before the head is read. Compared: how each ended, the pairs, the horizon
  of every progress record, the position each camera was given at the start,
  every line the two base launches agree on and the kinds of the others, the
  names of the files left and the sizes the base agrees on; lines that a
  timer prints are counted and not compared.

| Launch | What it reaches | Base and head |
| --- | --- | --- |
| `--start-time=60 -t 5` | A start that is not at zero, with the saved offset between the cameras | 300 pairs, horizon 5 s, cameras at 1:00.017729161 and 1:00.000000000 |
| no start given | The game's saved start | 300 pairs; cameras at 4:30.017729161 and 4:30.000000000 |
| `--start-time=780 -t 5` | A start in the second chapter | 300 pairs; chapter 1 at 0:11.249729161 and 0:11.232000000 |
| `--start-time=60 --clip-end-time=00:01:05` | A clip end bounds the run, no limit | 300 pairs, horizon 5 s |
| the same with `-t 10` | A limit that covers its clip | 300 pairs, horizon 5 s |
| `--start-time=5242`, no bound | A run to the recording's end | horizon 5,457,837,505 ns; chapter 6 at 10:29.409729161 and 10:29.392000000; status 0 |
| `pipeline.streammux.live-source=1` | The mux told that its sources are live, with the recorded cameras | as the first row |
| the first row's launch with an independent scoreboard camera configured: a recorded one, twenty seconds of a chapter, sampled a minute earlier than the output's time | The scoreboard's timeline prepared with a camera | 300 pairs, horizon 5 s; the line "Scoreboard overlay disabled by config reload" of the other launches is not printed |
| one panorama file as the game's only video, with and without a start, and with the stitcher switched off by an option | Sources that are not an exact pair | Not reached: the configurator ends the launch before a pipeline is made, alike at both sides: status 9, "Native orientation did not identify exactly one left and one right camera"; with the stitcher off, status 13, "No URI configured for source id 0" |

In each the head is as the base in what was compared. The messages that name
their line read `<bus_callback:425>` for 424, 438 for 437 and, where the
recording ends, 486 for 485, and `<configureInstances:1722>` for 1721: each
as the tables of the files' lines give it. Nothing a launch prints depends
on the mux's live setting in this game, so that row shows that the launch
still plays and no more. The scoreboard camera's first launches ended with
status 13 at the three alike ("No scoreboard frame covers the requested
output time"): the clip was sampled at the output's own time, past its end;
the row above is the launch with the clip's offset set. A launch's duration
is not compared: start-up hashes the game's fresh copy in a step that takes
one to eighteen seconds from launch to launch, at both sides.

One line's count is not the same from launch to launch, and a comparison of
distinct lines does not count it. The cameras' converter warns each time it
fixes its caps (`gst_nvvideoconvert_fixate_caps:<nvvidconv_elem>
nvbuf-memory-type property is set based on SRC caps. Property config setting
(if any) is overridden!!`, and the same of `gpu-id`): once for a camera
whose first caps reach its converter before the start's seeks, once a camera
after the seeks have reset its decoder, and again after a seek of a session.
A launch without a seek prints it three times as a rule, and twice where
neither camera's first caps came before the seeks. Of the sessions that
seek, `mute` and `browser-seek` print it 6 times as a rule and `seek` 14.

First every kept launch on the RTX 4090's host that prints it, before the
hold made to count it: this unit's 58 of the base and 51 of the head, and
the review's own 29 and 27, but for one launch with a seek of the review's,
the only one of its kind, which prints it 15 times at the head
(`logs/fixate-all.txt`, kept with the evidence). Another count than the
usual one of its kind is printed by 1 of the base's 87 launches and by 8 of
the head's 78: one-sided Fisher 0.011. The base's is a reference run that
prints it twice. Of the head's, 5 are launches without a seek that print it
twice, 2 of this unit's (one of them under the debugger that counts) and 3
of the review's; among the launches without a seek alone that is 1 of 78
against 5 of 69, 0.08. The other 3 are recordings of sessions that seek,
where the base's 9 all print their kind's count: `mute` prints it 6 times in
each of the base's three recordings and 5, 6 and 6 times in the head's,
`seek` 14 times in each of the base's three and 14, 15 and 15 in the head's,
`browser-seek` 6 times in all six. So 1 of the head's prints it once less
and 2 print it once more. Most of this unit's launches were made base and
head in turn, the sessions, the reference runs and the launches of the table
above: among those it is 1 of 51 against 3 of 42, 0.24.

Then the hold made to count it. It counts one launch without a seek
(`--start-time=60 -t 5` into the discard sink), at base and head in turn,
the side that goes first changing every round: 19 rounds, after one launch a
side that warms the homes and is not counted (`logs/fixate-monster-f1.txt`).
No session with a seek was counted again. The base printed it three times in
16 of its 19 launches, twice in 2 and once in 1, a launch that was still
starting when the hold's limit of 60 s ended it; the head three times in 18
of 19 and twice in 1. In the hold the base had the lower count more often: 3
of 19 against 1 of 19, one-sided Fisher 0.30 that way. Where it came three
times, the first came 0.193 s before the second at the base's median (0.119
to 0.347) and 0.178 s at the head's (0.125 to 0.460). Every kept launch with
the hold's rounds: 4 of 106 against 9 of 97, 0.09. On the Jetson it comes
twice in 2 of 12 kept launches of the base and in 3 of 12 of the head.

The count differs from launch to launch at both sides, and the launches made
in turn, before the hold and in it, do not show it to be the head's.

- **A manual hardware test on this path.** The repository's manual hardware
  test of which frames a bounded run publishes,
  `//src/apps/hstream-cli:clip_length_test`, passes at the base and at the
  head on the RTX 4090, each on a private copy of the game made new for it,
  and 10 of its 10 cases publish the same frame counts at both sides: a time
  limit, clip ends with every archive, a clip of a quarter second, a limit
  that covers its clip, a clip that ends a nanosecond past its start, and a
  first run that owes its rink mask.
- **The Jetson**, native. The base and then the unit's first commit were
  built on the board in one clone and one output root, with no cache: the
  base's build ran every action (8,015 processes) and the first commit's the
  ones whose inputs had changed (639, with 7,382 actions taken from the root
  as they stood). The board's hashes, command lines and comparisons by
  symbol are of that first commit, a tree without the one line of
  `PipelineApp.h` that the tests' commit adds; its tests ran at the tests'
  commit. 9,195 of the base's 9,410 outputs are the same bytes, 215 differ,
  which are the kinds of file that differ on x86-64, and 8 are only the
  head's; the 2,624 compile command lines both have are identical.
  Unoptimised, by symbol: of 19,904 functions at the base and 19,943 at the
  head, 19,832 are the same instruction words, 11 differ, the eleven that
  ask, 61 are only the base's and 100 only the head's. Optimised: of 1,676
  functions both sides have, 1,652 are the same and 24 differ, 9 of them
  edited, 9 of the three files that the unit did not touch and 6 inline
  functions of headers; what differs there for a buffer, a record or a
  message is given above by its instructions. The unit's three tests pass
  there natively, and with them `pipeline_seek_admission_test` and
  `sample_feature_hooks_test`; `configurator_scoreboard_test` fails there
  before it reaches the application: it cannot make its fixture, because the
  board's `ffmpeg` has no `lavfi` input. With the checks added after the
  head the three were run there again, at `a1ae4a5eb`: 3 of 3 pass. On the
  board's GPU, in 3 holds with no display, a session a hold, the session
  comparison at `bf35f97ef` recorded `bounded-run`, `archive` and `keys`
  three times a side in turn, with the board's own builds of the base
  (`0f744ad5c830`, at `5e8e6f249`) and of the head (`c8355e7e187c`, at
  `d3be06e64`): 18 recordings of 3 sessions, 18 ran to their end and are
  equal, 0 differ and 0 are set aside. Both programs are from before
  https://github.com/cjolivier01/HockeyMONStream/pull/743: their archives
  are stretched alike.
- **The board's frame rate was not measured for this unit.** A pair of the
  reference run there would not have shown the one call a buffer. The
  reference command has a time limit, so in `observe_processed_output` the
  two programs execute the same path; and without a limit the difference is
  one call of a function of 3 instructions for each completed output buffer,
  below what a frame rate resolves. The RTX 4090's reference run in both
  profiles is the measure for what the reference command executes. For the
  path without a limit there is no timing: there is the count, 328 entries
  of `HasPlaylist` in a run to the recording's end, and the instructions
  above. Three pairs of the reference run were made on the board without the
  processors' clocks held up; a frame rate so made is not a measure, and
  none is quoted.
- **AMD.** No AMD build compiles a line the unit adds: under ROCm the
  outputs are the same bytes but for the licence check of the header's
  target, the command lines are identical and the target kinds hold (above).
  No ROCm test was run at the unit's own base and head. The ROCm test set
  ran on rocky at the two sides of each merge of master, master and the
  merge, each test run at each side; its counts are with the merges'
  measures.

**The merges of master.** After the head the branch has commits of its own
that change no code of the application: `5d0ed0786`, one line of a comment
in the seam's header, and `b41693ce2` to `36805b11d`, checks added to the
three tests. It then took master `009ea680a` (04:11 PST, December 27) in the
merge `89dfe6c2a`. Nothing conflicted. Five files that both sides had
changed since the branch began merged line for line, master's own change on
the branch's file and the unit's on master's: the plan, the two build files,
`PipelineApp.cpp`, where master changed a statement of `prepare_web_preview`
and added `pause_web_preview_transport` with its three calls in
`handle_runtime_command_line`, and `PipelineApp.h`. Master changed no line
of the eleven functions. Its changes reach three of them through headers, as
the unit's base against the new master shows by symbol
(`logs/calls-o0-ripper-x86-base-mm.txt`): in `createPipelines` the browser's
preview session is another type and is attached through its interface, 3
instructions more, and in `post_config_pipeline` and
`prepare_initial_pipeline_position` a member is reached at another offset, 2
and 1 more. The merge is git's own merge of the two commits.
`docs/gpu-backend-provenance.md`, which master had not changed since the
branch began, is the branch's file in it; the commit after the merge,
`c1cd25bdb`, makes it again by its script at the merged tree. Master's own
row for `PipelineApp.cpp` was behind its tree by
https://github.com/cjolivier01/HockeyMONStream/pull/745 (10,953 lines in the
row, 10,968 in the file), so that row moves with master's change and with
the unit's, to 10,965. After the report the branch has a docstring's change
in the test that reads the sources (`f178bcf36`) and the plan's section
(`662c0ba7e`): no build compiles either. Measured as a merge of master is,
the new master against the merge:

- **The outputs on x86-64**, on ripper, the new master and then the merge in
  the gate's root, with no cache (481 processes and then 660): 9,230 of
  master's 9,454 are the same bytes at the merge, 224 differ and 30 are only
  the merge's. By path, 215 of the 224 that differ are outputs that differ
  between the unit's base and head. The other 9 are the programs of three
  tests that master added since the branch began and that link what the unit
  changes, `archive_encoder_io_mode_test`,
  `browser_session_application_test` and `browser_session_test`, each with
  its two runfiles lists. The 30 outputs only the merge has are the 30 that
  only the unit's head has.
- **The unit's own objects.** Of the 31 objects of the unit's sources at the
  head, 2 are the head's bytes at the merge, NVIDIA's side's two, with the
  comment's commit between them. Master changed 27, each object of the three
  files: it changed `PipelineApp.cpp` and headers the three read. Those are
  compared by symbol, next. The other 2 are of the two tests whose sources
  gained checks after the head.
- **By symbol, unoptimised**, the three files' objects, the new master
  against the merge: of 19,895 functions at master and 19,934 at the merge,
  19,823 are the same instructions, 11 differ, 61 are only master's and 100
  only the merge's. By name the three lists are the lists between the unit's
  base and its first commit (3 of the three the same). Inside the 11 that
  differ, 39 places differ, the same places by the same changes: the listing
  of the places is the unit's own, line for line, once a place's position
  and its function's size and instruction counts are taken out (0 lines
  differ; `logs/callsame-ripper-x86-mm-mx.txt`). 24 hold a call of the seam,
  9 of them nothing else, 10 call a member of the cameras' vector, 2 a
  member of the optional frame rate, 2 save a register and 1 is another. 8
  of the 11 functions have the two instruction counts they have for the unit
  alone; the other 3 are the three that master's changes reach, 3, 2 and 1
  instructions more at both sides, and the unit's change is the same number
  of instructions in each (11 of 11).
- **Optimised**, lines fixed, the new master against the merge: of 2,007
  functions both have, 1,974 are the same instructions and 33 differ: 12
  edited, 14 unedited of the three files and 7 inline functions of headers;
  `logs/optimised-ripper-x86-mm-mx.txt` names each. By name against the unit
  alone (`logs/optsame-ripper-x86-mm-mx.txt`): the edited are the unit's 12
  (12 in both); the files' own unedited functions are 13 names, each among
  the unit's 18; of the inline functions' 4 names 3 are the unit's, one of
  the unit's is not here (`YAML::detail::node::mark_defined`) and one is
  only here (the destructor of `absl::StatusOr`'s data for
  `hm::assets::AssetSpec`, 211 and 205 bytes). The ones that run while
  frames flow are the four edited ones in both comparisons, with the sizes
  they have for the unit alone: `observe_processed_output` 1,553 and 1,537
  bytes, `collect_progress_metrics` 1,366 and 1,384,
  `position_initial_sources_if_ready` 352 and 288, `playback_horizon_ns`
  1,818 and 1,841. The fifth of the unit alone, the unedited
  `check_for_interrupt` of the main loop's timer, is the same instructions
  at master and at the merge.
- **The compile command lines**: the 2,638 that master and the merge both
  have are identical, and 6 are only the merge's.
- **The unit's three tests ten times** on the RTX 4090's host at the merge:
  3 of 3 pass, in each of 10 runs.
- **The CUDA suite**, by test id, the new master against the merge on the
  RTX 4090's host: 467 tests at master (458 pass, 8 are skipped) and 470 at
  the merge (459 and 8); 3 are only the merge's, the unit's three; 463 have
  the same status and 4 another. The 4 are not the merge's.
  `//scripts:benchmark_stitching_test`,
  `//src/libs/runtime_worker:runtime_worker_test` and
  `//src/libs/stitching:transaction_state_test` pass in master's suite and
  fail in the merge's, where they took 30.7, 29.9 and 33.6 s;
  `//src/libs/stitching:scoreboard_selector_test` fails in master's and
  passes in the merge's. No runfile of the 4 is an output that differs
  across the merge (0, read in the gate's root on ripper), so each runs the
  same program over the same files at both sides. Run by themselves on the
  RTX 4090's host, one test process at a time, each passes 5 times of 5 at
  master and at the merge, in 20.3, 12.2, 9.9 and 7.2 s at the merge's mean.
  The unit's three pass in the merge's suite.
- **Under ROCm**, on rocky, in one root and with no `LD_LIBRARY_PATH`: 8,817
  of master's 8,817 outputs are the same bytes at the merge, 0 differ and 1
  is only the merge's; the 2,214 compile command lines both have are
  identical.
- **The ROCm test set**, on rocky, each test run at each side: 467 tests at
  master (387 pass, 80 are skipped) and 470 at the merge (387 and 83); by
  test id 467 have the same status and 0 another.
  `//scripts:deepstream_pin_test`, whose file group holds `PipelineApp.cpp`
  and `deepstream_app.cpp`, is PASSED at master and PASSED at the merge, and
  the AMD-only `//scripts:deepstream_mux_copies_test` PASSED and PASSED. The
  3 tests only the merge has are the unit's, which a ROCm build leaves out
  as NVIDIA-only: they are skipped there.
- **The target kinds** at the merge: a CUDA build, asked on ripper, has
  1,239 of the 1,397 rules and leaves out 157 as AMD-only and 1 by a
  constraint of its own; a ROCm build, asked on rocky, has 1,067 and leaves
  out 330 as NVIDIA-only; 0 problems in the one and 0 in the other. On
  ripper the tests of the unit and of the repository that compile one of the
  three files or link the application's test library, with `//scripts/...`,
  pass at the merge: 65 pass and 1 is skipped, the AMD-only one of
  `//scripts`.
- **Not run at this merge**: the reference run, the sessions and anything on
  the Jetson. Master's commits touch none of the unit's new files, and the
  board's gate is of the branch before the merge; its newest run there is of
  the three tests at `a1ae4a5eb`.

Then unit 15, the factory table
(https://github.com/cjolivier01/HockeyMONStream/pull/751), went into master
ahead of this unit: master `d581926e4` (05:51 PST, December 27), which also
holds https://github.com/cjolivier01/HockeyMONStream/pull/748 (master
`dbefa2bff`, 04:59 PST). The branch took it in a second merge, `dd8dc3e50`.
Four files conflict, each where the two units added lines at one place, and
each keeps both units' lines whole, this unit's first: the last two
dependencies of `:deepstream_apps_common`, which are now
`:deepstream_application_sources` and then `:deepstream_factory_table`; the
two include lines of `deepstream_app.cpp`, `ApplicationSources.h` and then
`FactoryTable.h`; and in `src/apps/hstream-cli/BUILD.bazel` this unit's two
test rules and then unit 15's `factory_table_launch_test`, with one closing
parenthesis and one blank line added between them, where the hunk cut a rule
before its last line. `docs/gpu-backend-provenance.md` is master's file in
the merge, and the commit after it, `b7c2e7531`, makes it again by its
script at the merged tree: 2 rows move against master's file,
`deepstream_app.cpp` from 2,795 lines to 2,797 and `PipelineApp.cpp` from
10,969 to 10,966, each by this unit's own change of the file. Every other
file merges by itself, `PipelineApp.cpp`, `configurator.cpp` and the plan
among them. Against the tree `git merge-tree` writes for the two commits the
merge differs in the four conflicted files and no other: in the three that a
build reads by the conflicts' markers, that parenthesis and that blank line.
Against master it names the files this unit changes and no other. The tree
was made first as a merge with unit 15's head, whose tree master's merge
commit has, and measured as that; the merge's tree is the measured one
(`bb46f74f3377`).

Measured without the GPU, master against the merge:

- **The outputs on x86-64**, on ripper, master's tree and then the merge's
  in the gate's root, with no cache (725 processes and then 652): 9,276 of
  master's 9,494 are the same bytes at the merge, 218 differ and 30 are only
  the merge's, the 30 that only the unit's head has. By path, 206 of the 218
  that differ are outputs that differ between the unit's base and head. The
  other 12 are the programs, each with its two runfiles lists, of four tests
  that master added since the branch began and that link what the unit
  changes: `archive_encoder_io_mode_test`,
  `browser_session_application_test`, `browser_session_test` and unit 15's
  `render_window_sink_test`. And 9 programs that differ for the unit alone
  are the same bytes here. Each links its dependencies' objects and asks no
  function of the seam, so the linker leaves the side's object out; for the
  unit alone three inputs stood elsewhere on its link line, behind the side,
  and here no input that both lines name stands at another place on any of
  the 59 lines (47 gain the side's shared object, 12 its object): at
  master's tree unit 15's object already stands before those three, and the
  side's object comes in before it.
- **The compile command lines**: the 2,644 that master and the merge both
  have are identical, and 6 are only the merge's.
- **The unit's own objects.** Of the 31 objects of the unit's sources at the
  head, 2 are the head's bytes at the merge, NVIDIA's side's two. Master
  changed 27, each object of the three files; those are compared by symbol,
  next. The other 2 are of the two tests whose sources gained checks after
  the head.
- **By symbol, unoptimised**, the three files' objects at `-O0
  -D__LINE__=0`, master against the merge: of 19,895 functions at master and
  19,934 at the merge, 19,823 are the same instructions, 11 differ, 61 are
  only master's and 100 only the merge's: by name the three lists of the
  unit alone (3 of the three the same). Inside the 11, 39 places differ, the
  same places by the same changes: the listing is the unit's own, line for
  line, once a place's position and its function's size and instruction
  counts are taken out (0 lines differ;
  `logs/callsame-ripper-x86-um-ux.txt`). 4 of the 11 functions have other
  sizes or counts than for the unit alone, each by master's own change of
  it: the three that master's headers reach, as at the first merge, and
  `create_pipeline`, the one function that unit 15 and this unit both edit.
- **`create_pipeline`, both changes.** Unit 15's, by symbol between master
  before it and master's tree now (`logs/calls-o0-ripper-x86-mm-um.txt`; 3
  functions of the three files differ there, in 7 places): at two places the
  name `nvstreamdemux` is no longer loaded and
  `hm::factories::SourceBatchDemux()` is called for it; the other two
  functions it changes, `manages_its_own_window` and
  `configure_archive_codecs`, are none of this unit's eleven. This unit's,
  on top of that: the five places of the unit alone, which call `ForgetMux`,
  `Element` twice, `Mux` and `Count`. The function has 1,908 and 1,925
  instructions at the two sides here as for the unit alone, in 4 bytes less
  at each side.
- **Optimised**, lines fixed, master against the merge: of 2,007 functions
  both have, 1,970 are the same instructions and 37 differ, by class 13
  edited, 17 unedited of the three files and 7 inline functions of headers;
  `logs/optimised-ripper-x86-um-ux.txt` names each. By name against the unit
  alone (`logs/optsame-ripper-x86-um-ux.txt`): the edited are the unit's 12
  (12 in both); of the files' own unedited functions 12 names are in both,
  six of the unit's are not here and four are only here (the cold part of
  `inspect_element_properties_runtime`, and
  `recover_stale_archive_work_files` with its cold part and a lambda); of
  the inline functions' 4 names 3 are the unit's, as at the first merge. The
  ones that run while frames flow are the four edited ones, each with the
  sizes it has for the unit alone: `observe_processed_output` 1,553 and
  1,537 bytes, `collect_progress_metrics` 1,366 and 1,384,
  `position_initial_sources_if_ready` 352 and 288, `playback_horizon_ns`
  1,818 and 1,841. Master changed none of the four.
- **`hstream-cli` as linked**, lines fixed, by symbol, master against the
  merge (`logs/symcmp-cli-line0-ripper-x86-um-ux.all.txt`): 11,716 functions
  are the same with the data they reach, 39 more without it, and 83 entries
  are not: 53 names of functions whose instructions differ or that one side
  alone has, where the unit alone has 53 (45 names in both). Each of the 53
  is defined by an object of the unit's sources (PipelineApp.o 16;
  configurator.o 20; deepstream_app.o 2; the side's object 15) and 0 by
  another object: nothing else moved. The 1,015 data objects are the same
  bytes, and the program needs the same 64 libraries, imports the same 1,845
  symbols and exports the same 151. Of its weak functions, 2,794 at master
  and 2,796 at the merge, 5 have another size, and for each the program
  keeps the same object's copy at both sides (5 of 5: `PipelineApp.o`'s or
  `configurator.o`'s own, compiled otherwise); 1 is only master's
  (`std::vector<NvDsSrcBin*>::_M_realloc_insert`, `configurator.o`'s) and 2
  only the merge's (the same of `std::vector<hm::sources::RecordedCamera>`,
  the side's object's copy, and that vector's destructor,
  `configurator.o`'s); none has the same size and other instructions.
- **Tests in the merged tree**, on the RTX 4090's host: the unit's three ten
  times, 3 of 3 pass in each of 10 runs; unit 15's seven once, 7 of 7 pass.
- **The CUDA suite** once, at the merge, by test id against the suite at the
  first merge: 474 tests, of which 466 pass, 8 are skipped and 0 fail. 4 are
  only this merge's, the four tests that unit 15 adds, which pass; 467 have
  the status they had and 3 another: the three that failed in the first
  merge's suite and pass by themselves pass here.
- **Under ROCm**, on rocky, in one root and with no `LD_LIBRARY_PATH`: 8,818
  of master's 8,818 outputs are the same bytes at the merge, 0 differ and 1
  is only the merge's, the licence check of the header's target; the 2,214
  compile command lines both have are identical. The ROCm test set, each
  test run at each side: 471 tests at master (387 pass, 84 are skipped) and
  474 at the merge (387 and 87); by test id 471 have the same status and 0
  another, and the 3 that only the merge has are the unit's, skipped as
  NVIDIA-only.
- **The target kinds** at the merge: a CUDA build, asked on ripper, has
  1,246 of the 1,404 rules and leaves out 157 as AMD-only and 1 by a
  constraint of its own; a ROCm build, asked on rocky, has 1,068 and leaves
  out 336 as NVIDIA-only; 0 problems in the one and 0 in the other.
- **Not run at this merge**: the reference run, the sessions, any launch,
  and anything on the Jetson. The word from the device is the gate's, of the
  unit's own base and head.

**What no check holds.**

- A source that is live. No fixture has one: the application's structural
  file has no group for a network camera, and a game's launch requires its
  recordings. The flag a live source turns is the mux's own setting, which a
  configuration with recorded cameras can turn; a launch with that setting
  on plays as without it at the base and at the head, and nothing a launch
  prints depends on the flag in a game without a scoreboard camera, so it
  shows that the launch still runs and no more. What a live game changes in
  the eleven functions is held by the callers' test, where the seam answers
  live over stand-in cameras, and by the compiled comparison.
- A recorded camera that is not a playlist: a source of the plain URI type,
  which a game's launch never configures. `post_config_pipeline` seeks such
  cameras after preroll and `prepare_scoreboard_timeline` installs the
  scoreboard's clock on them. The callers' test runs both with stand-in
  cameras; no launch does. The repository's hardware test of the two
  configurator functions over a real source of that type is the manual
  target that links at neither side (above), so it ran nowhere: over such a
  source the two functions are held by the callers' test and the compiled
  comparison and by nothing else.
- Sources that are one panorama file. Two ways to launch such a game were
  tried and the configurator ends both before a pipeline is made, at the
  base and at the head alike. What the eleven functions do for sources that
  are not an exact pair is held by the callers' test alone.
- A `camN` layout: no fixture has one, and the layout changes which files
  are a camera's chapters, not what the application asks of the source bin.
- The 45 programs that compile none of the unit's sources and have other
  bytes were compared by symbol, not byte by byte: the comparison leaves out
  what no symbol covers (padding, the linkage table's stubs, unwinding
  tables, the hash tables, the build identifier and the order of anything).
- The desktop's three sessions of the session comparison (`desktop-play`,
  `desktop-stitched`, `desktop-camera`) were not recorded: a session with
  windows takes the caller's display, and the recordings were made without
  one. The unit touches nothing that a window changes; the thirteen sessions
  without a window were recorded.
- On the Jetson, a frame rate (above), and the sessions under a render sink
  and the browser's: a render sink there draws on the board's own display,
  which no launch of this work uses, and the application refuses a browser
  preview there. What was recorded on the board is the discard sink and the
  file archives.
- A timing of the path without a time limit. There
  `observe_processed_output` calls `HasPlaylist` once for each completed
  output buffer where it read a member, and `collect_progress_metrics` once
  a progress record. The reference run has a limit and does not take the
  path. What there is of it is the count of entries and the instructions, on
  x86-64 and on the board; no frame rate.
- What the reading of the sources does not see. It sees a member named after
  `multi_src_bin`, also behind closing parentheses, after a reference or a
  pointer the function declares with `=` from the bin's path, its address or
  another such name, and a copy declared with `=`. A member named any other
  way passes unseen: of twenty-five ways tried in review to read a member
  beside the question, eleven and then fourteen more, the test fails for 14
  and passes for 11, among them a reference or a pointer made with braces or
  parentheses in place of `=`, through a cast, from `*&` or
  `std::addressof`, through a conditional, an index after the parenthesised
  address, a lambda's capture, a macro that names the bin, and `offsetof`.
  Its docstring says so. A function of the eleven that read a member in such
  a way would still be held by the callers' test wherever a case gives the
  seam one answer and the bin the other.
- One single edit passes, of `deepstream_app.cpp`, at a check of a result
  that is the base's, where the unit changed an argument of the call: at
  `:2012` the failure of `set_streammux_properties` is left unheeded. No
  input makes that function fail: in `deepstream_streammux.cpp` its one
  `return` follows `ret = TRUE`, and each statement before it is a
  `g_object_set`, which returns nothing. So no case can hold the edit until
  the function can fail.

### Unit 19: the seek: the replacement of the sources, and admission

Built. Files: `deepstream_seek.cpp`, new, in `src/apps/apps-common`, a
source of `:deepstream_apps_common`; `ApplicationSources.h`, which gains the
nine functions and the record they share; `deepstream_sinks.h`, which gains
one declaration; `deepstream_sources.h` and `deepstream_streammux.h`, where
one typedef each gains its struct's name; `PipelineApp.cpp` and
`deepstream_app.cpp`; one line of `PipelineApp.h`, which names a test's
access as a friend; two tests' sources with their targets,
`SeekStepsTest.cpp` beside NVIDIA's side and `SeekCallersTest.cpp` beside
the application; and cases in two tests the base has,
`PipelineSeekAdmissionTest.cpp` and `ApplicationSourcesAskersTest.py`. The
manifest gets no line: the new source holds none of the sample's text. The
unit's base is `d3be06e64`, [unit
18](#unit-18-sources-flags-counts-and-elements)'s code and tests as they
stood when this unit was cut; unit 18 added tests and one comment of the
seam's header after it, and both units' changes of the askers' test and of
that header were reconciled by hand when this unit took master.

**Once in 585 seeks that replaced their sources at the head, a seek was
never answered, and an interrupt did not end the run. It is not explained.**
That was on the RTX 4090, in the first hold that timed the seek; the count
is this change's seeks and the review's, from the kept outputs. It was not
made again in the other 584 at the head or in 580 at the base, plain and
slowed. *Where it stood*, by that launch's own event log (no stack and no
core were taken): the nine steps had returned on the seek worker, which
printed `sources-ready`; the main thread printed `HSTREAM_SEEK_RECREATION
status=published` and the lines of the first source's turn of the playlist's
positioning, and nothing of the second's. *No deadline runs there, at the
base either*: the seek's one watchdog is around the pause and the stop of
the sources, and the seek's deadline and the interrupt's timer run on the
thread that stood there. *A reading, which is not shown*: a source's first
decoded buffer waits in a blocking probe that only the main thread removes;
the positioning takes that source's decoder to NULL, which waits for the
decoder's streaming thread; a thread that stands in the probe then is never
released. The positioning is `deepstream_source_bin.cpp`'s, which this
change does not touch and whose object is the same bytes at both sides; but
one in 585 against none in 580 does not tell the two sides apart. *Beside
it, and not the same thing*: slowed with two busy loops on the application's
processor, one seek of the base's failed by the seek's own deadline,
`first-frame-timeout` after 11.1 s, and the application ended; its
positioning had finished for both sources and no frame came. Both are open
faults of the application's seek. Neither holds this change: the holds made
to meet the first again found no second one at the head, and found the
base's. The measure below has the details, under "The seek that was not
answered".

**The steps** are nine functions of `hm::sources`, declared in unit 18's
header and in its words: the source bin is the handle, first and never null,
and the header names what it takes by forward declarations.
`PipelineApplication::seek_runtime_sources` calls eight of them in this
order on the application's seek worker, and `stop_sources_for_seek`, which
it calls between the second and the fourth, calls the third:

| Step | Function | NVIDIA's side, which is the lines that were there | Returns `FALSE` where |
| --- | --- | --- | --- |
| 1. What the sources feed | `gboolean SeekBegin(NvDsSrcParentBin*, SeekSkipsPad skip, gpointer data, SeekRecord* record)` | Walks the bin's source pads, leaves out the ones `skip` answers for, and records each pad that feeds a pad: its name, its peer with a reference, and the source whose sound it carries, found by following the ghost pads to the source's audio tee | the bin feeds nothing, or feeds through a pad that is neither `src` nor a source's sound |
| 2. Stop | `void SeekFlush(NvDsSrcParentBin*, const SeekRecord&)` | Starts a flush at each peer, then cancels the pair barrier | it cannot fail |
| 2. Stop | `gboolean SeekStop(NvDsSrcParentBin*)` | Takes the bin to NULL, then releases the stopped playlists' decoders | the bin did not go to NULL |
| 3. Unlink | `void SeekUnlink(NvDsSrcParentBin*, const SeekRecord&)` | Unlinks each pad of the record from its peer | it cannot fail |
| 4. Remove | `gboolean SeekRemove(NvDsSrcParentBin*, GstElement* pipeline)` | Takes the bin out of the pipeline, releases the playlists' generation state and assigns the bin zeros | the pipeline did not give the bin up |
| 5. Create and link | `gboolean SeekCreate(NvDsSrcParentBin*, GstElement* pipeline, guint count, NvDsSourceConfig* configs)` | `create_multi_source_bin` over the launch's source configurations, and the bin added to the pipeline | the bin was not made or not added |
| 5. | `gboolean SeekConfigure(NvDsSrcParentBin*, NvDsStreammuxConfig* mux)` | The launch's mux settings where it parsed any, the replacement's main-context callbacks deferred, and the playlist's fence hook | the mux refused a setting, the callbacks could not be deferred, or the hook's callback was queued |
| 5. | `gboolean SeekLink(NvDsSrcParentBin*, const SeekRecord&)` | For each link of the record in turn: where it carries a source's sound, that source's two ghost pads made again under the names they had; the pad linked to its peer; the flush ended at the peer with `hstream-preserve-playtracker` | a pad could not be made, a link was not restored (`Source seek could not restore link NAME`) or a flush's end was refused (`Source seek flush was rejected by link NAME`) |
| 6. Start | `gboolean SeekStart(NvDsSrcParentBin*)` | `gst_element_sync_state_with_parent` on the bin | the bin did not take its pipeline's state |

A step returns `gboolean` where the lines it holds can fail and nothing
where they cannot: a `gboolean` that NVIDIA's side never returns as `FALSE`
would put a branch into the shared file that no NVIDIA launch takes.

**Why nine functions for six steps.** The plan's six runs are six where the
application's own lines stand between them, and two runs have such lines
inside. The second run ends with `stop_sources_for_seek`, which arms the
teardown watchdog, pauses the application's pipeline and then takes the bin
to NULL; the pause stays shared, so the flush and the barrier come before it
and the bin's NULL after it, and one function cannot hold both without
moving the pause. And two of the fifth run's three test hooks stay the
application's, after the bin is added and after its callbacks are deferred.
So step 2 is two functions around the pause and step 5 is three around the
two hooks. No step is merged with a neighbour, so no lines between two steps
had to commute: the order of the calls and of the application's lines
between them is the base's.

**The three test hooks.** The plan left the choice to this unit: the hooks
go with the fifth run, or the step is cut in three around them. Two stay in
the application, where they stand:
`HM_TEST_PIPELINE_RECREATE_FAIL_DURING_CREATE`, which prints the
application's record `HSTREAM_PIPELINE_RECREATE status=injected-failure
phase=during-create`, the record `create_pipeline` prints for the same
variable in the seek that makes the whole pipeline again; and
`HM_TEST_RUNTIME_SEEK_POST_CREATE_DELAY_MS`, which waits with
`test_delay_ms`, a helper of `PipelineApp.cpp` that other places of the file
call. Behind the seam each would be a second copy of the application's words
or helper on NVIDIA's side, and a later AMD side would have to imitate both
for the failure paths to mean the same there; where they stand they serve
any side. The third,
`HM_TEST_RUNTIME_SEEK_INJECT_REPLACEMENT_PLAYLIST_CALLBACK`, goes with the
run into `SeekConfigure`, right after the deferral it tests: it queues a
playlist's callback on the replacement and prints the playlist's own record,
`HSTREAM_URI_PLAYLIST_CALLBACK`, and needs nothing of the application. The
hooks before the first step's flush and after the fourth step
(`HM_TEST_RUNTIME_SEEK_RECREATE_DELAY_MS`,
`HM_TEST_PIPELINE_RECREATE_FAIL_AFTER_DESTROY`) were the orchestration's and
are.

**The record.** `seek_runtime_sources` kept what the sources feed in a
vector of a struct of its own, with a cleanup declared after it that
released each peer however the function returned. It is
`hm::sources::SeekRecord` now, a struct of the header with the same three
members a link, and the cleanup's body is its destructor. The application
owns it: it is a local of `seek_runtime_sources`, declared where the vector
was, filled by `SeekBegin`, read by `SeekFlush`, `SeekUnlink` and
`SeekLink`, and destroyed when the function returns, a failed step's return
included. It cannot be copied. A step that fails leaves it as it is, and
nothing but the destructor releases a peer; a record that `SeekBegin`
refused holds the links it found and releases them the same way.

**What a step is given of the application.** Of the application's private
state the moved lines used one member, the browser's session, through one
method: a pad that `web_preview_->OwnsSourceBridge(pad)` answers for is not
recorded. `SeekBegin` is given that test as a function and a pointer, GLib's
way, so that the header gains no include but `<string>`: the application
passes a function that asks its own session, and its `this`. `SeekRemove`
and `SeekCreate` are given the application's pipeline, and `SeekCreate` and
`SeekConfigure` the launch's source configurations, their count and its mux
configuration, which are the arguments the lines read through the
application's context.

**Two typedefs of the model gain their struct's name.** `NvDsSourceConfig`
and `NvDsStreammuxConfig` were `typedef struct { ... } Name;`, which no
header can declare without the definition, and unit 18's header includes
nothing of the model. `deepstream_sources.h` now says `typedef struct
NvDsSourceConfig {` and `deepstream_streammux.h` `typedef struct
NvDsStreammuxConfig {`, and the seam's header declares both as it declares
the bin. A function's symbol names such a type by its typedef either way,
and the measure, below, has what the objects of both backends make of it.

**A failed step.** What the application does with a `FALSE` is what it did
with the line that failed, and it is the same for each of the seven:
`seek_runtime_sources` returns `FALSE`; the worker publishes a recreation
that failed with its topology changed; on the main context
`complete_runtime_seek_recreation` cancels the pair barrier, ends the seek
with `HSTREAM_SEEK status=failed ... reason=pipeline-recreate-failed`, sets
the instance's return value and quits the main loop; and the application's
teardown takes the pipeline to NULL. No step undoes an earlier one, at the
base or now, and the state a failed step leaves is the state the same line
left: after step 4 the bin is zeros, which the barrier's cancellation and
teardown take as a bin that was never made. A seek that fails half way
therefore ends a run whose pipeline is stopped; it does not leave one that
plays without sources.

**The thread and the locks.** The steps run on the seek worker, the thread
`seek_runtime_impl` starts once the main context has fenced the pipeline.
The worker holds no mutex of the application across a step, at the base or
now: `pipeline_access_mu_` is taken and released before the worker starts,
and `playback_timing_mu_` is held for one statement between the fourth step
and the fifth. A step takes what the source bin's functions take inside it,
the pair barrier's mutex in `cancel_uri_playlist_frame_barrier` among them,
and GStreamer's own locks. `SeekStop` runs under the teardown watchdog,
which is a timer and no lock, and which covers the pause and `SeekStop` as
it covered the three statements. `seek_callers_test` holds that since
`01603e9e5`: with the watchdog's grace at one second, a pause of the
pipeline that does not return and a `SeekStop` that does not return each end
the process with the watchdog's own status. 4 single edits of the function,
listed before they were run, each fail that case: the watchdog made after
the stop, made after the pause and not made fail its first half, and the
watchdog made over the pause alone, which leaves only the stop uncovered,
fails its second. Before that commit no test held it: the review's edit that
moved the watchdog below the pause and the stop passed every test.

**`stop_sources_for_seek`** splits the same way. The watchdog and the pause
of the application's pipeline stay; the bin's NULL and the release of the
decoders are `SeekStop`. A pause that fails returns before the bin is
touched, as it did, because the `||` between the two is kept.

**The five reads.** `seek_runtime_impl` asks `HasPlaylist` and `ExactPair`,
`try_complete_runtime_seek` asks `InitialOffsetsConfigured` and
`HasPlaylist`, and the tracker's reset in `seek_runtime_sources` asks
`Count`: unit 18's functions, each in the statement its read stood in.

**Admission.** `runtime_seek_is_local_render_only` admits a seek when a
stage is current and has an instance, exactly one with a browser's private
session; when sinks were requested for the stage and each requested type is
one a seek may run under; when no instance replays recorded telemetry; with
a browser's private session, when a source is enabled, each enabled source
is a file or a playlist and the play tracker has no telemetry directory; and
when each enabled sink of each instance's configuration is of a type a seek
may run under, and there is one. The two conditions on a sink's type were
one lambda of nine lines: with a browser's private session the type is the
WebRTC sink, otherwise the EGL sink (the 3D sink on the Jetson) or the DRM
sink. It is `gboolean sink_type_admits_seek(NvDsSinkType type, gboolean
private_browser)` now, declared in `deepstream_sinks.h` in that header's
style. The lambda stays as the place that calls it and returns a `bool` as
it did, so the two statements that use it are as they were, and compile to
the instructions they had. This is the sixth of [choice
7](#the-ten-choices-and-how-they-were-made)'s kept differences: a function
whose NVIDIA side is the code that was there, and no branch in the shared
file. Every other condition of the function, and every answer of
`seek_runtime_impl`, stays the application's.

**State behind the seam.** None is added. The record is the application's
local, the bin is where it was, and the functions `deepstream_sources.h`
declares set its members as before. A step called twice does its work twice.

**The 21 fields**, by the count's script with one line an access
(`fields.py`), at the unit's base:

| Function | Accesses on the source bin | Now |
| --- | --- | --- |
| `seek_runtime_impl` (`PipelineApp.cpp`) | 2: `has_uri_playlist`, the pair's flag | `HasPlaylist`, `ExactPair` |
| `try_complete_runtime_seek` | 2: the offsets' flag, `has_uri_playlist` | `InitialOffsetsConfigured`, `HasPlaylist` |
| `seek_runtime_sources` | 16: `bin` seven times, `num_bins` twice, `sub_bins` twice, a source's `uri_audio_tee` twice, its `bin`, its `uri_audio_link_count`, which is the write, and `streammux` | Fifteen are inside the steps. The second `num_bins`, which the tracker's reset reads, asks `Count` |
| `stop_sources_for_seek` (`deepstream_app.cpp`) | 1: `bin` | Inside `SeekStop` |

That is the plan's 21: 16 with the surgery and 5 that became calls. At the
head the script finds no access on the source bin in the four functions, and
52 on the source bin in the four files where the base has 73; the sink bin's
62 are as they were.

Beyond the count, in the same functions. The whole bin assigned zeros,
`sources = {};`, names no field, so the search does not see it: it went with
step 4. A reference to the bin (`auto& sources =
app->pipeline.multi_src_bin;`) stays in both functions: it is the handle.
Six functions of `deepstream_sources.h` were called from the moved lines
with the handle and moved with them: `cancel_uri_playlist_frame_barrier`,
`release_uri_playlist_generation_state`, `create_multi_source_bin`,
`defer_uri_playlist_main_context_callbacks`,
`queue_uri_playlist_switch_callback_for_test` and
`release_stopped_uri_playlist_decoders`, whose one caller in the application
was `stop_sources_for_seek`. The calls through that header in the lines that
stay are calls an AMD side answers as calls:
`arm_uri_playlist_initial_seeks` in `seek_runtime_sources`, and in
`seek_runtime_impl` the fences of the main-context callbacks and its own
cancellation of the pair barrier. Not this unit's, and as they stood: the
audio branches' element, three times, which is [unit 21](#the-order)'s; the
browser session's `DetachSeekSources` and `AttachSeekSources`, [unit
14](#the-order)'s; the preview's source routes, [unit 17](#the-order)'s; and
the detector's recovery and the tracker's two events, which seam 6 pins.

**Where the plan was wrong.**

- Its row says that 125 of the function's 226 lines are the surgery and 101
  the application's. At the base, line by line, 105 lines left the function
  in eight runs, the record's declaration and cleanup are ten more, and the
  call of `stop_sources_for_seek` is two that stay. The plan's 125 count two
  test hooks that stay, seven lines, and a blank line.
- Six steps are nine functions, for the reason above, and the surgery left
  in eight pieces of `PipelineApp.cpp`, not six, with a ninth from
  `deepstream_app.cpp`.
- "The seek, split" says the steps are free functions "in an NVIDIA-only
  source", and unit 18's design put that source at
  `DeepStreamApplicationSources.cpp`. They are in a source of
  `:deepstream_apps_common`, below.
- The row puts the sinks' test at nine lines of `PipelineApp.cpp`. The nine
  are the lambda; its body, seven lines, is what moved, and the lambda
  stays, three lines that call the function and return a `bool` as it did.

The plan's numbers for the seek (226, 125, 101, 21 fields) are its counts
when it was written and stand in its kept parts.

**What moved**, by tokens (`moved19.py`: comments and white space left out,
literals kept whole). Ten pieces left the two shared files for NVIDIA's
side, 116 lines and 837 tokens at the base, and each differs from the body
it has now only as its row says:

| Piece | From, at the base | Tokens at the base, and in NVIDIA's side | What differs |
| --- | --- | --- | --- |
| Step 1 | `PipelineApp.cpp:10444-10483` | 264, 271 | `->` for `.` on the handle three times; `skip(pad, data)` for `web_preview_ && web_preview_->OwnsSourceBridge(pad)`; `record->` before `links` three times; `return TRUE;` at the end |
| Step 2, the flush | `:10492-10496` | 26, 27 | `record.` before `links`; the handle without `&` |
| Step 2, the stop | `deepstream_app.cpp:2691-2694` | 23, 24 | `if (` before the state change, which was the second operand of the function's `\|\|`; `->` for `.`; the handle without `&` |
| Step 3 | `PipelineApp.cpp:10517-10523` | 50, 52 | `record.` before `links`; `->` for `.` |
| Step 4 | `:10531-10534` | 33, 32 | `pipeline` for `app->pipeline.pipeline`; `->` for `.`; the handle without `&`; `*sources = {}` for `sources = {}`; `return TRUE;` |
| Step 5, create | `:10552-10554` | 41, 31 | `count` and `configs` for the two members of `app->config`; the handle without `&`; `pipeline` for `app->pipeline.pipeline`; `->` for `.`; `return TRUE;` |
| Step 5, configure, with the fence hook | `:10559-10571` | 81, 73 | `mux->is_parsed` and `mux` for `app->config.streammux_config.is_parsed` and its address; `->` for `.`; the handle without `&` twice; `return TRUE;` |
| Step 5, link | `:10575-10605` | 269, 274 | `record.` before `links`; `->` for `.` three times; `return TRUE;` |
| Step 6 | `:10649-10650` | 13, 16 | `->` for `.`; `return TRUE;` |
| The test of a sink's type | `:7397-7403` | 37, 37 | Nothing |

The record's struct and its cleanup, ten lines at `:10434-10443`, are not a
piece of that table: they are the header's `SeekRecord` and its destructor,
with the same members and the cleanup's one statement. In the two shared
files 64 runs of tokens differ between base and head, 61 in
`PipelineApp.cpp` and 3 in `deepstream_app.cpp`: the ranges that left, the
nine calls and the record where they stood, the five reads' member gone and
the call come, the application's function for the test of a pad, and the
lambda's body. NVIDIA's side is 167 lines and 999 tokens.

**NVIDIA's side is a source of `:deepstream_apps_common`**,
`src/apps/apps-common/deepstream_seek.cpp`, a name of the build file's
`APPS_COMMON_NVIDIA`, its seventh when this unit was cut, compiled by that
library's command line. It is not in `DeepStreamApplicationSources.cpp`,
where unit 18's reads are: the steps call the source bin's functions, which
`deepstream_source_bin.cpp` defines inside `:deepstream_apps_common`, and
`:deepstream_application_sources` stands below that library, which names it;
unit 18's `application_sources_test` links that target with the model alone,
where a step would be an undefined name. So the seam keeps one header, and
NVIDIA's side is two sources: what only reads the bin, in unit 18's, and
what operates on it, beside the source bin. Every NVIDIA program that
compiles one of the two shared files already links
`:deepstream_apps_common`, so no rule of the build changes but that
library's list of sources. `sink_type_admits_seek` is defined in the same
source and not at the end of `deepstream_sink_bin.cpp`, where the sinks'
other functions are: that file carries `LicenseRef-NvidiaProprietary`, and
the seven lines are this repository's text out of a file that does not.

**Whose text moved.** `PipelineApp.cpp` and `deepstream_app.cpp` are built
on the sample's files. `scripts/application_residue.py` at `3abc05a0f`, with
the new source named beside the 74 files it measures, gives
`deepstream_seek.cpp` this row: 167 lines; no base in the manifest, so it is
measured against the closest file of the pinned commit,
`src/3rdparty/gst-v4l2/gstv4l2videodec.c`, a decoder element of the SDK's
that makes no row of the report, with 1% of its runs there and 0% of that
file's in it; and by column:

- *In the base, 10*: its five `#include` lines, and the five lines that end
  `SeekLink`, a `return FALSE;`, three closing braces and `return TRUE;`,
  which that file has as a run too.
- *Elsewhere in 9.2, 5*: `#include <string>`, the line that asks a pad for
  its peer, the `if` that reads the fence hook's variable, and a `return
  FALSE;` with its brace. Each is a run that some file of the SDK has; none
  of those files is the sample application's.
- *Earlier only, 0*.
- *First commit, 85*: lines no release has, which the script finds first in
  this file's own first commit.
- *Later commits, 44*: lines of the moved runs whose text the script finds
  in `PipelineApp.cpp` as later commits of this repository wrote it there.

Of the base's lines that share a run of ten code tokens with the sample,
none is in a moved range of `PipelineApp.cpp`; of `stop_sources_for_seek`
one is, the pause, and it stays. So the new source opens with no notice and
has no line of the manifest.

The rows of the five files the unit edits move with it. `PipelineApp.cpp`:
10,851 lines where the base has 10,950, 812 of them elsewhere in 9.2 where
818 were, and 8,619 of later commits where 8,710 were; its 506 lines in its
base and its 4 of the first commit are as they were. `deepstream_app.cpp`:
2,795 lines and 728 of later commits, one fewer each. The two typedefs'
first lines were their bases' lines, `typedef struct {`, and are this
repository's now: `deepstream_sources.h` has 122 lines in its base where it
had 123, and `deepstream_streammux.h` 36 where 37, which takes that header
of 69 lines from 86% of its runs in its base to 77%. `deepstream_sinks.h`
has the declaration among its later commits' lines, 56 where 55. The three
headers keep their notices and their lines of the manifest, whose hashes are
their bases'. `docs/gpu-backend-provenance.md` is the report script's output
at this tree.

**Where the lines of the two files stand.** A line the base has at L stands
at:

| File | L at the base | Stands at |
| --- | --- | --- |
| `PipelineApp.cpp`, 10,950 lines, 10,851 at the head | 1 to 7395 | L |
| | 7404 to 10433 | L - 6 |
| | 10434 to 10649, inside `seek_runtime_sources` | 10428 to 10550: the orchestration's lines in their order, with a call where a run stood |
| | 10650 to 10950 | L - 99 |
| `deepstream_app.cpp`, 2,796 lines, 2,795 at the head | 1 to 2690 | L |
| | 2694 to 2796 | L - 1 |

`seek_runtime_sources` is 133 lines at the head, from line 10425, where it
was 226, from line 10431.

**The tests.** Two new targets and cases in two the base has, NVIDIA-only,
in the ordinary suite.

- `//src/apps/apps-common:seek_steps_test` links `:deepstream_apps_common`
  and asks NVIDIA's nine functions and `sink_type_admits_seek`. Its source
  bins are the test's own, made of GStreamer's `fakesrc`, `tee` and
  `identity`, with the two ghost pads the source bin makes for a source's
  sound, and what the sources feed is pads of no element that keep each
  event they are sent. *Step 1*: what is recorded for pictures alone, for
  pictures with a source's sound, and for the second source's sound; a pad
  the caller answers for is left out, linked or not, and refuses the seek
  where the caller does not answer for it; a pad without a target, a source
  beyond the sources' count and a bin that feeds nothing are refused; the
  record holds a reference of its own to each peer and releases it when it
  is destroyed, a refused seek's record included; and the walk gives back
  the reference it took to each pad it passed and to the bin. *The flush*:
  each peer is told once, before the sources' waits are ended. *The stop*:
  the bin at NULL and what a stopped playlist decoded with released; with an
  element that will not go to NULL, `FALSE`, and nothing released. *The
  unlink*: each pad of the record, with its reference given back, and a pad
  the sources no longer have passed over without a word from GStreamer. *The
  removal*: the bin out of its pipeline and the bin's record all zeros,
  where unit 18's questions answer as for sources never made; a bin another
  pipeline holds stays there with its record. *Create and configure* run
  over the bin `deepstream_source_bin.cpp` makes for a playlist of two
  chapters that nothing opens: one source for a count of one where two
  configurations stand, in the pipeline and at NULL; the mux's settings only
  where the launch parsed any; the callbacks held back; the fence hook's
  record with the variable and none without it; a fence that does not hold,
  where the hook's callback is queued, the playlist and the hook say so and
  the step fails; sources that already asked something of the main context
  not fenced, after their settings; a configuration no source can be made
  from; a pipeline that still holds sources of that name. *The links*: a
  source's two pads made again under their names and counted, holding the
  references the source bin's own pads hold, each pad fed and then told that
  the flush is over with the field, one link after the other; and six ways
  the step fails, each with what it prints and with nothing done after the
  failure. A step that handed GStreamer a pad the sources do not have would
  be told off in GLib's log and go on, so the cases that ask for no refusal
  expect no warning or critical there, and a step that is told off without
  end ends the test. *The start*: `FALSE` for a bin in no pipeline, the
  pipeline's state otherwise. *Admission*: each type of sink, with and
  without a browser's session.
- `//src/apps/hstream-cli:seek_callers_test` links the application's test
  library and defines the nine steps, unit 18's thirteen functions and
  `sink_type_admits_seek` itself: its definitions are the program's own and
  are the ones called, and the test fails if the application never asked
  them. Each writes down that it was asked and what it saw of the
  application then, and answers what the case set. So it holds what NVIDIA's
  side cannot show. The order: the nine calls and the three
  `HSTREAM_SEEK_PHASE` records, as one list. The application's test of a
  pad, handed with the application itself; the pipeline playing at the flush
  and paused at the stop; the bus emptied of what the old sources posted
  before the new ones are made; the playback offset at the target by then
  and not before; the launch's configurations, their count and its mux
  settings handed on; the positioning between the links and the start; the
  pipeline's start time at zero when the sources start. The tracker is told
  that each stream went and came, as many as the seam counts whatever the
  bin holds, between the links and the start, and a tracker that refuses
  ends the seek. Each of the seven steps that can fail ends the seek where
  it fails, with no later step called and the record released; the two that
  return nothing are not asked. `stop_sources_for_seek` pauses first, and
  leaves sources alone under a pipeline that will not pause. It makes the
  teardown watchdog before the pause: in a process of its own, with the
  watchdog's grace at one second, a pause that does not return and then a
  `SeekStop` that does not return each end the process with the watchdog's
  own status (since `01603e9e5`, after the review). The application's four
  test hooks stand where they stood among the steps. And the five reads: a
  relative seek's position and the refusal of sound that is read from a file
  of its own, and a completed seek's reported position for sources
  positioned at the start, for a playlist sought to its start and past it,
  and for plain sources, each with the seam answering one thing and the
  bin's member holding the other. Its pipelines are empty or hold one
  stand-in.
- `//src/apps/hstream-cli:pipeline_seek_admission_test`, with NVIDIA's own
  side, gains the sinks a seek runs under without a browser's session: the
  EGL and the DRM sink admit, the discard sink, the WebRTC sink and an
  archive refuse, and a requested sink that admits beside an enabled one
  that does not refuses.
- `//src/apps/hstream-cli:application_sources_askers_test`, unit 18's
  reading of the sources, has the seek's four functions in its table: they
  hand the bin on, name no member of it, and ask what the table says. At the
  head 15 functions of the three files ask the seam at 37 places; at the
  base the test with this table fails with 21 lines.

They pass on x86-64, and with them the tests the repository had that compile
one of the two files. None needs a GPU: each passes in a container that has
no device file of one, on the RTX 4090's host and on ripper, where CUDA
reports that it has no device.

**Sound, buses and servers.** None of the unit's tests makes an element that
plays or records sound, a bin that holds one, or a dump of a graph: by a
search of their sources, `seek_steps_test` makes `fakesrc`, `identity` and
`tee`, beside the bin NVIDIA's builder makes for a playlist,
`seek_callers_test` its own recorder and pipelines, and the admission test's
added cases nothing. The three were traced all the same, on ripper in the
clone at `aa54ef7ba`, each by itself in the container without a GPU's device
files, for `connect`, `socket`, `open` and `openat` of the test and of what
it starts. A test's connects, six or eight, are to two paths of CUDA's
multi-process service and two of a tracing library, and none of the four is
there; none is to a bus or to a sound server. Nothing is opened under
`/dev/snd` or `/proc/asound`, and under `/run` only udev's records of
devices are read. Which process starts CUDA, by a second trace with `execve`
and `clone`, on the RTX 4090's host in the container without the device, in
the clone at `3abc05a0f`: in each of the 3 tests the plugin scanner that
GStreamer starts for a new registry (2 tries at CUDA's service, 28 reads of
the driver's parameters, the render node), and `seek_steps_test` in its own
process too (1 try, 14 reads); the other two tests' own processes do not.
None starts the application. The application's launches under the holds have
an environment built from nothing, with a sound configuration of their own
that names a device that plays nothing (the session tool's
`silent-sound.conf`), a runtime directory of their own and no sound server's
address.

**Which definition a test holds.** Which definition a linked test holds was
read from the programs in both of Bazel's link modes, at `3af4c25f4` on
ripper, each test also run. `seek_callers_test` defines the 23 itself. In
the default mode, where a test loads its libraries' shared objects, the
program defines and exports the 23, so the application's library is bound to
them, and the test's own record of the calls says that they were the ones
called. With `--dynamic_mode=off` the linker reports no second definition,
the program holds neither of NVIDIA's two sources, and by the linker's map
the 22 functions it keeps come from the test's object; the twenty-third,
`InitialSeekPending`, is dropped with its one caller, which no case reaches.
Unit 18's `application_sources_callers_test` defines unit 18's thirteen and
none of this unit's ten: in the default mode NVIDIA's shared object answers
those there, and in the static one the linker takes NVIDIA's object and
keeps none of its functions, because no case of that test reaches a seek. So
that test holds nothing of this unit's callers; `seek_callers_test` does.
`seek_steps_test` asks NVIDIA's side, which is what it tests, and
`pipeline_seek_admission_test` asks NVIDIA's `sink_type_admits_seek`.

**Single edits.** The list was made by the shared tool before any run: 147
edits of `deepstream_seek.cpp`, every operator over the whole file, 41 on
the lines of `PipelineApp.cpp` the unit touched and 7 on those of
`deepstream_app.cpp`, 195 in all. Each was built on ripper and its tests run
in a container that has no device file of a GPU: `seek_steps_test` and the
admission test for an edit of NVIDIA's side; the askers' test,
`seek_callers_test`, the admission test and unit 18's callers test for one
of `PipelineApp.cpp`; the askers' test, `seek_callers_test` and
`sample_feature_hooks_test` for one of `deepstream_app.cpp`. At the tests'
commit of the first run, `5b97cb17d`, 178 failed a test, 1 did not build, 4
changed no byte of an x86-64 build and 12 passed every test. Of the 178,
`seek_steps_test` is the first to fail for 132, `seek_callers_test` for 42
and the askers' test for 4; one ends only by the test's own alarm: the loop
over the sources' count with its comparison turned, which does not end where
the count is zero. The 4 are the Jetson's branch of `sink_type_admits_seek`,
which an x86-64 build does not compile.

One of the 12 was in the application: `&& pending.target_ns == 0` deleted
where `try_complete_runtime_seek` asks `HasPlaylist`, so that a playlist
sought anywhere reports zero. `seek_callers_test` has a fourth case of the
completed seek's position for it since `3af4c25f4`, and the edit, run again,
fails it. The other 11 are in NVIDIA's side, and each was read:

- the walk's `g_value_reset`, after a pad that is left out and after one
  that is recorded, and its `g_value_unset` after the loop (lines 25, 48 and
  50 of `deepstream_seek.cpp`): GStreamer's iterator releases the object a
  value holds when it stores the next, and after the last reset the value
  holds none, so any one of the three can go and every reference is still
  given back, which the test counts;
- the test for a ghost pad without a target, and its `break` (lines 36 and
  37): the loop's own condition is false for no pad;
- the answer of `set_streammux_properties` ignored, and the `return FALSE`
  after it removed (lines 101 and 102): that function returns `TRUE` on
  every path, so the branch is not reached; what the application does with a
  `SeekConfigure` that fails is `seek_callers_test`'s;
- the fence hook's delay, 0 ms for 1 (line 106): the playlist schedules a
  callback after `max(delay, 1)` ms;
- the two tests for a ghost pad that was not made (lines 126 and 129):
  `gst_ghost_pad_new` gives none only for a target that is linked or has no
  direction, each target was made on the line before, and without the test
  the next call refuses the null pad and the step fails as it did;
- the release of the playlists' generation state before the bin's record is
  zeroed (line 89): named under what no check holds, with what would hold
  it.

**What no check holds.**

- **The release of the playlists' generation state in `SeekRemove`.** A seek
  without it leaks each source's list of chapters and its locks; the bin's
  record is zeroed either way, and no test of the repository counts
  allocations. The line is the base's, moved as it stood (line 89 of
  `deepstream_seek.cpp`), and the single edit that deletes it passes every
  test. A run of `seek_steps_test` under a leak checker would hold it; the
  repository runs no test under one.
- **The Jetson's branch of `sink_type_admits_seek` by a single edit.** The
  four edits of that branch change no byte of an x86-64 build and were not
  run on the Jetson. `seek_steps_test`'s admission case is compiled with
  that branch in a Jetson build and asks it there, and it passes on the
  board.
- **A seek on the Jetson, and a seek under the DRM sink anywhere.** Not run
  on the Jetson: a seek, because the only display on that board is its
  user's desktop session. What stands in its place there: the native build,
  the comparison by symbol and the unit's tests, which hold the steps and
  the admission with that board's branch and pass on the board; and the
  session `keys`, whose seek the discard sink refuses, which is the one
  answer of the seek the board can show: its 6 recordings are equal. No host
  of this work has a console for the DRM sink; `seek_steps_test` holds that
  sink's answer, and `pipeline_seek_admission_test` that the application
  admits a seek under it.
- **The desktop's seek check** (`HSTREAM_UI_E2E_CALIBRATION_SEEKS_ONLY=1` of
  `docs/hstream-ui-e2e-testing.md`) is not to be run: it drives the desktop
  application in its own window, and the X display this work may use, one of
  the host with no user's desktop session, is for the application's own
  windows. What is to stand for it: `hstream_ui_test`, which the suite ran,
  and the session `desktop-play`, a Play with the desktop's four preview
  windows that is paused, sought and switched among its channels, which was
  still to record when this was written.
- **A failure at seven of the nine boundaries with real decoders.** On the
  device a failure is injected after the removal and after the creation, by
  the application's two hooks, and the fence is tried by the playlist's; a
  failure of the other steps is held by the tests over stand-ins, where no
  decoder runs.
- **The seek that was not answered**, at the top: one of 585 at the head,
  not explained and not made again; and the base's one seek that failed by
  its deadline when slowed. Neither is shown to be the base's alone or this
  change's, and no test holds a seek against either.
- **A seek at normal speed.** The application refuses normal speed under a
  render sink without a window, so no scripted launch seeks at normal speed.
- **What a test does to its host.** `seek_steps_test` starts CUDA in its own
  process, and so reaches a GPU where one's files are. Traced where none is,
  in the container: its own process reads the driver's parameters 14 times,
  and the other two tests' own processes do not; theirs, and its, is also
  the plugin scanner that GStreamer starts where its registry is out of
  date, which reads them 28 times in a test and tries a render node, which
  is not there, 2 times. A test prints `Cuda failure: status=100` 10 to 12
  times there and passes. What `seek_steps_test` and the scanner open where
  the files are was traced once under the GPU's lock, at `3abc05a0f`:
  `seek_steps_test`'s own process opens the GPU's device files 10 times and
  reads the driver's parameters 5 times; the other two tests' own processes
  open none; and each of the three tests' plugin scanner opens them 446
  times. Apart from that hold and from the whole suite, this work's tests
  run in a container without the device's files, so that no test stands on a
  device another run is timing on. And each of the three opens the caller's
  GStreamer registry for writing where GStreamer finds it out of date: the
  repository gives its tests the caller's home so that a test does not scan
  every plugin again, and these are tests of that kind.
- **The order of the positioning's preparation and the arming of the
  playlist's seeks** between `SeekLink` and `SeekStart`. It is the base's
  order, and the review's single edit that exchanges the two passes every
  test. Read in the code, the order is free at a seek: with
  `hold_for_publication` the arming sets the playlist's pending flag
  whatever the offsets are and zeroes the fallback position, neither of
  which the preparation reads or writes; and of what the preparation writes
  the arming reads one thing that can change its course, whether offsets are
  configured, which decides its early return for a bin with no playlist to
  arm, where the preparation configures none. That both stand after the
  links and before the start is `seek_callers_test`'s.
- **The comparison by symbol leaves out** what no symbol covers: padding,
  the linkage table's stubs, unwinding and debug information; the hashes of
  the outputs cover them where an output is the same bytes.

**Measure.** The base against the head, by the gate every cut shows. The
base is `d3be06e64`, unit 18's code and tests. The unit's code is one
commit, `e40effa35`, and its tests came in three, `3abc05a0f`, `5b97cb17d`
and `3af4c25f4`, of which the two later ones each add cases to one test's
source and change no other file. The comparisons of outputs, command lines
and objects on x86-64 are of `d3be06e64` and `3abc05a0f`; `5b97cb17d`, built
on top of that in the same root, has 9,442 of 9,444 outputs the same bytes,
the two others being that test's object and program, and against the base
the same lists of what differs, path for path. The ROCm outputs, command
lines, kinds and test set are of `d3be06e64` and `3af4c25f4`. The branch
then takes unit 18's documents by a merge and adds this unit's. At the first
commit of those, `aa54ef7ba`, built on top in the same root on x86-64, 9,442
of 9,444 outputs are the bytes of `5b97cb17d`'s, the two others being
`SeekCallersTest.o`, `seek_callers_test`, which `3af4c25f4` changed; against
the base the lists of what differs are the ones at `3abc05a0f`, path for
path, and the 2,632 command lines both have are identical. Under ROCm 8,779
of its 8,782 outputs are the base's bytes there too, the 2,210 command lines
are identical, and 384 of 465 tests pass with the rest skipped as
NVIDIA-only, no test with another status than at the base. So the documents
change no output; what the branch adds after that commit is documents. The
objects compared were built on ripper; the programs that the sessions and
the launches ran are the RTX 4090 host's builds of `d3be06e64` and
`3abc05a0f`, `da7206a73daa` and `87eb1803631c` by the first twelve digits of
their SHA-256.

- **The outputs**, each side built from nothing in one output root: on
  x86-64 9,348 of the base's 9,428 are the same bytes at the head; 80
  differ; 16 are only the head's, the new source's objects and the two tests
  with their files. The objects that differ are 12: `PipelineApp.o` and
  `deepstream_app.o` in the targets that compile one, and the object of the
  test that gained cases. Besides them: the library's 2 archives, which gain
  the new object; 3 dependency files, of unit 18's source and of its test,
  whose objects are the same bytes: the header they read includes `<string>`
  now, and a dependency file lists what a source read in the order it read
  it; the 6 copies the build keeps of the three headers; the test library's
  2 `.lo` files; the two shared libraries that hold an object the unit edits
  or adds, each at two paths; and 51 programs. The programs and the two
  libraries were kept at both sides and compared by symbol, with what the
  linker fills in named or set aside. 44 programs hold the same symbols with
  the same bytes: every section has its size, no byte differs in a section
  of code, of data, of the linkage table or of unwinding, and the dynamic
  symbol table holds the same entries in another order; each needs the
  library that gained an object. 3 more have no function that differs:
  `deepstream_sample_features_test`, `pipeline_graceful_stop_test` and
  `sample_feature_hooks_test` compile `deepstream_app.cpp` themselves,
  define no `stop_sources_for_seek` at either side, and leave `SeekStop`
  undefined where they left `release_stopped_uri_playlist_decoders`. 6 hold
  other code: the library of NVIDIA's sides, the application,
  `configurator_guard`, the test library, `pipeline_seek_admission_test`,
  and `sample_features_in_static_library_test`, which links the test
  library's archive and holds one inline function of yaml-cpp,
  `YAML::Node::operator[]` for a key of nine characters, at another size
  (2,037 bytes and 2,053). Whose copy: at the head the test library's
  `PipelineApp.o`'s, the first of the 24 objects on the link line that
  define it; at the base that object's too, as the base compiled it, read
  from the line's order, the base's object not being kept: the 8 items ahead
  of it are the same bytes at both sides and define none. One program of the
  snapshots' targets links at neither side: the manual
  `configurator_scoreboard_uri_test`, which compiles `configurator.cpp` and
  links the application's libraries, leaves `nppiResize_8u_C4R_Ctx`
  undefined on x86-64 at the base and at the head alike, and no other action
  of either snapshot fails. Its 7 other outputs, objects, dependency files
  and manifests, are the same bytes at both sides; its program is in neither
  snapshot, so nothing here is said of that test linked. Under ROCm 8,779 of
  8,782 are the same bytes and 3 differ, the build's copies of the three
  headers of the model the unit edits; no object and no program is among
  them, so the two typedefs' new names change nothing a ROCm build compiles.
- **The compile command lines**: the 2,632 both have on x86-64 are
  identical, and 6 are only the head's, two each for the new source and for
  the two tests; the new source's is the line of the library's other sources
  but for the source. The 2,210 both have under ROCm are identical and
  neither side has one the other lacks.
- **The steps against the ranges they came from** (`-O0 -D__LINE__=0`, with
  line tables): for each of the nine pieces, the base's instructions whose
  line lies in the piece's range, in the order they stand in, against the
  instructions of the step's body. The base's nine pieces are 668
  instructions, and 584 of them stand in the head's functions in the same
  order, once an address is left out, a call or a datum is named by its
  relocation and a slot of the frame is a slot. What only one side has, each
  instruction counted for what it is: 24 are the test of a pad, the browser
  session's member and two calls at the base and a call through the caller's
  function at the head; 30 are the same instruction with another
  callee-saved register; 30 call the record's vector as `const`, which the
  base's own vector was not; 22 set what a step returns, where the base set
  the function's result or went on; 22 load a member of the application's
  context at the base and an argument, or a member of it, at the head, hand
  a register on, or, in `SeekStop`, test the answer of the bin's state
  change by itself, which was the second operand of the function's `||`; 18
  take the record's or the handle's address from an argument where the base
  took its own local's; 21 are jumps whose distance moved with those; and 7
  are the unwinding of `SeekLink`'s own frame. 3 slots of the first step do
  not pair with one slot of the head as they do elsewhere: each is in one of
  the two statements the move rewrote, the test of a pad and the record's
  push, where the comparison pairs a load of one thing with a load of
  another.
- **Unoptimised, by symbol** (the same objects): of 12,863 functions at the
  base and 12,873 at the head, 12,786 are the same instructions; 5 differ;
  72 are only the base's and 82 only the head's. The 5 are
  `seek_runtime_sources`, `seek_runtime_impl`, `try_complete_runtime_seek`,
  `stop_sources_for_seek` and the lambda of
  `runtime_seek_is_local_render_only`; that function itself and the
  library's negation of the lambda are the instructions they were, because
  the lambda returns a `bool` as it did. Only the base has the function's
  own struct for a link, its cleanup and what the compiler instantiated for
  the vector of them; only the head has the nine steps,
  `sink_type_admits_seek`, the header's record with the same instances at
  its type, and the application's function for the test of a pad. Inside the
  five, 21 places differ, a place being a run of instructions that differ
  with the runs within four instructions of it: 17 hold a call of the seam,
  the record's constructor and destructor among the 17 calls written there,
  with what stood behind the call at the base named only by the base; and 4
  hold no call: the release and the zeros that are behind `SeekRemove` now,
  the release of the decoders that is behind `SeekStop`, the cleanup of the
  temporary the base's own push made, and how `try_complete_runtime_seek`
  tests an answer that a function returned where it tested a member it had
  loaded.
- **Optimised, by symbol** (the build's options, `__LINE__` fixed): of 1,121
  functions both sides have by name, 1,103 are the same instructions and 18
  differ. 8 are edited: the four functions, the cold parts of three of them,
  and `runtime_seek_is_local_render_only`, into which the compiler puts the
  lambda at both sides (923 bytes and 924). `seek_runtime_sources` is 2,088
  bytes where it was 4,737, `stop_sources_for_seek` 189 where 195,
  `seek_runtime_impl` 4,360 where 4,359, `try_complete_runtime_seek` 366
  where 346. 7 are functions of `PipelineApp.cpp` the unit did not touch.
  Three, `initializeInstances`, `replace_stage_contexts` and
  `apply_web_rotation_controls`, are the same instructions: each loads one
  eight-byte constant of the object's pool, the comparison names an unnamed
  constant by sixteen bytes, and the constant that follows it in the base's
  pool is not in the head's. The Pipeline tab's two inspections, one with a
  cold part, and `configure_rink_mask_preparation_pipeline` differ in how
  the compiler laid them out in a translation unit that is 99 lines shorter.
  3 are inline functions of headers, two of yaml-cpp's and one instance of
  the library's vector of strings, which the compiler inlines into one
  caller more or one fewer; what refers to them in the object is the
  functions that configure a launch and the commands' own parsing. 16 names
  are only the head's, of 15 functions: the nine steps with two cold parts,
  `sink_type_admits_seek`, the record's destructor under its two names and
  its vector's growth, and the application's function for the test of a pad;
  none is only the base's. The steps are calls, not inlined: their callers
  are in another object of a build without link-time optimisation.
- **What runs while frames flow.** None of the functions the unit adds or
  edits runs for a frame or a buffer. The steps run on the seek worker, once
  a seek; `sink_type_admits_seek` and the two reads of `seek_runtime_impl`
  at a seek's command, and at the browser preview's statement of what it can
  do; `try_complete_runtime_seek` only while a seek is pending, at the
  message of its first output, at the pipeline's state changes and at the
  seek's poll. Of the unedited functions that differ in the optimised
  object, by the object's relocations: the inline ones are referred to from
  the functions that configure and initialise a launch, from the progress
  screen's graph at start-up, and from `prepare_runtime_property`, which
  runs at a property's command and once at a scoreboard selection's message;
  the application's own run at start-up, at a stage's change, at a browser's
  rotation command and at the Pipeline tab's commands. As shipped, with line
  numbers as they are, the linked application differs by symbol in 14 of
  those 18, the three that differ only in a constant's name being the same
  once linked, and so `YAML::detail::node::mark_defined`, of which the
  program holds 1,571 bytes at both sides where the head's `PipelineApp.o`
  has 173: another object's copy; and in 1 more, `recreate_pipeline_impl`,
  in nothing but the lines its messages name, which are six less: it runs
  when a whole pipeline is made again. That is ripper's build. The two
  programs the RTX 4090 ran are its own host's, made by another compiler,
  and by symbol they differ in the edited functions at the sizes ripper's
  have and in the same names that only the head has, but in another set of
  unedited ones: not in ripper's `inspect_pipeline_graph_runtime`, and in 4
  that ripper's list has not. `check_for_interrupt` (1,415 bytes and 1,422)
  is the main loop's timer of 400 ms: it runs while frames flow, and for no
  frame. `is_preview_overlay_command` (1,352 and 1,351) is asked at a
  command's line. Two destructors of abseil's result, of a model's asset
  (205 and 211) and of the game's owner (215 and 209), are referred to from
  a launch's configuration and its initialisation. The last three are inline
  functions, and at the head the program holds each of the four at the size
  its own `PipelineApp.o` has it at; the base's object is not kept on that
  host. Code is 2,256 bytes more at the head there, 2,144 on ripper.
- **The CUDA suite** on the RTX 4090's host: the base's run is unit 18's own
  of the same commit: 463 tests, 454 pass, 1 fails,
  `managed_publication_test`, and 8 are skipped. At `3abc05a0f`: 465 tests,
  455 pass, 2 fail, 8 are skipped. By id: the two tests only the head has
  pass; `managed_publication_test` passes;
  `dsfieldmask_load_existing_mask_test` and `scoreboard_selector_test` fail
  where they passed at the base and, a quarter of an hour earlier, in a run
  at `91831bb52`, a commit of this work that is on no branch: the tests'
  first version over code that differs from `e40effa35` by the lambda's `->
  bool` alone (465 tests, 457 pass, none fails). The three were then run by
  themselves ten times a side, the head's at `5b97cb17d`: at the base one
  fails (`scoreboard_selector_test` 1 of 10 runs) and the other 2 pass ten
  times; at the head the 3 pass ten times. At `3af4c25f4`, the tests' last
  commit: 465 tests, 457 pass, none fails, 8 are skipped; by id the two new
  tests pass, `managed_publication_test` passes, and every other test has
  the status it has in the base's run.
- **The unit's tests**: `seek_steps_test`, `seek_callers_test`,
  `pipeline_seek_admission_test`, the askers' test and unit 18's callers
  test pass ten times each on the RTX 4090's host at `5b97cb17d` and again
  at `3af4c25f4`, which adds one case to `seek_callers_test`. At that commit
  the six tests of the single edits' control also pass in four clones on
  ripper, and the four C++ tests in both link modes, without a GPU's device
  files. At `01603e9e5`, which adds the watchdog's case, the five pass ten
  times each on ripper, each run inside the container.
- **The sessions**, recorded with the session comparison at its commit
  `bf35f97ef`, the base's program and the head's in turn: `seek` (a seek
  forward, a relative one back to the start, one forward, one into the
  second chapter, one while paused, which is refused), ten recordings a
  side; `keys`, whose seek the discard sink refuses, and `mute`, with a seek
  between two mute commands, five a side; `browser-seek`, a seek in a
  browser's preview with no browser connected, three a side; and four
  written for this unit, three a side: `seek-edges`, a seek sent as soon as
  the pipeline runs, which is answered `ok`, and one while paused, which is
  refused; `seek-archive`, `seek-render-archive` and `seek-webrtc`, a seek
  under an archive, under a window with an archive and under the WebRTC sink
  without a browser's session, each refused with `nonlocal-output-active`.
  Recorded in turn, the base against itself, the head against itself and the
  base against the head are equal, 70 of 70. The nine sessions without a
  seek (`bounded-run`, `archive`, `low-memory`, `source-error`,
  `browser-preview`, `clean`, `backend`, `runtime-info`, `version`): three
  recordings of the head against the three unit 18 made of the same base
  program with the same tool, equal, 54 of 54. In the application's whole
  output, with what differs from run to run replaced, the lines only one
  side prints are of four kinds: `**PERF` lines, which a timer prints;
  GStreamer's `gst_segment_clip` assertion, which one recording in a few has
  at either side; the plugin scanner's two warnings in the recording that
  built a registry; and the inspector's graph record of `keys`, which has
  three texts among the base's five recordings. The raw values the
  comparison reads as any value are the same at both sides, but for one of
  the head's three `low-memory` recordings, whose run of three seconds ended
  before the timer's first progress record, so that the two values read from
  one are not there. Still to record when this was written: the three
  sessions with windows.
- **The seek itself**, on the RTX 4090. Scripted launches of the two
  programs in turn under the render sink without a window, the device's
  other programs read before and after each; the rule for setting a pair
  aside was written before the first launch that counts: a pair counts
  unless one of its launches did not run to its end or ran beside another
  program that held 300 MiB or more of the device. *The phases*: in each
  seek compared, the application's own records from the command to the
  answer are the base's in the base's order (`HSTREAM_SEEK_PHASE
  phase=sources-stop`, `sources-create`, the tracker's, `sources-ready`,
  `HSTREAM_SEEK_RECREATION`, the inspector's session, the playlist's
  positions, `HSTREAM_SEEK_TIMING`, `HSTREAM_SEEK status=ok`), with the
  lines between them as counts; the detector's `HSTREAM_SEEK_INFERENCE`
  comes and goes between two runs of one program and is tallied, not
  compared. *What a seek lands on*: the answer's position, the first frame's
  time, each source's chapter and position in it and the tracker's seed are
  the same at base and head in each: 0 of the 50 pairs of commands of the
  session `seek`, ten of which are the seek while paused, refused at both
  sides, and 0 of the 27 first seeks differ. *The time*: twenty seeks a
  launch across the recording (around each chapter's end, into the last
  second, to the end and past it, back to zero), two rounds, 40 pairs, none
  set aside and no launch beside another program on the device at its two
  readings; this is the measure's second attempt, the first having lost its
  pairs to the seek that was not answered. From the command to
  `sources-ready` the median is 0.517 s at the base and 0.493 s at the head,
  the median of the paired differences -0.019 s, the head slower in 15 and
  faster in 25; to the answer, which is the first frame after the seek,
  1.351 s and 1.264 s, -0.016 s, slower in 13, faster in 26 and equal in 1;
  no landing and no record differs in the 40. Which side is faster follows
  the order of a round: where the base's launch went first the head is
  faster to `sources-ready` in 16 of 20, where the head's went first in 9 of
  20; the second launch of a round is the quicker one, so the medians say
  that the two sides are alike and not that the head is faster. The host's
  load was read once, at that hold's start (3.99), not at each launch. Over
  the 27 pairs of a launch's first seek, none set aside: 0.469 s and 0.462 s
  to `sources-ready` (-0.004 s; 10 and 16), 1.762 s and 1.757 s to the
  answer (-0.005 s; 13 and 14). *One seek a launch* in other conditions, a
  launch a side: with sound, the seek answers `ok position_ns=20000000000`
  and lands as at the base; the second seek, which makes the whole pipeline
  again where sound is read from a file of its own, the same; two seeks back
  to back, of which the second is refused with `rejected
  reason=seek-in-progress` at both; a seek past the end, put into the last
  second, `ok position_ns=5186457837505` at both. In the ten cases that send
  a seek the whole output holds the same lines at both sides, but for the
  detector's record, which the head's launch with the two delays printed and
  the base's did not. The eleventh case, a seek at normal speed, sent none:
  the application refuses normal speed under a render sink without a window,
  in the same words at both sides. *The graph*, kept by GStreamer at one
  launch a side with sound: after the seek the two sides' graphs are equal
  as sets of lines, 1,997 lines, 78 elements and 204 links, the pads
  included; around the seek each side has the same number of elements before
  and after, the sources' own elements gone and come under the next names,
  and a source's sound pads are there again. Before the seek the two sides'
  graphs differ in 4 lines of 1,997: one source's converter and three links,
  negotiated in one dump and not yet in the other. A second launch a side
  shows that such lines come and go between two launches of one program:
  before the seek two launches of the base differ in 4 lines and two of the
  head in 4, the same kind; after the seek the base's two are equal as sets
  and the head's two differ in 1, the link from the second source's caps
  filter to its decoder, negotiated at both ends in one dump and at one in
  the other. The seek that was not answered is told after this list.
- **The failure paths.** One seek a launch with a hook's variable set, the
  base's program and the head's in turn; in each the driver's steps held at
  both sides, no process was left and the game was left unclaimed; the
  application's whole output holds the same lines once what differs from run
  to run is replaced, but for the launch with the two delays alone, where
  the head printed the detector's `HSTREAM_SEEK_INFERENCE` record and the
  base did not, a record that comes and goes between two runs of one
  program. *A failure after the removal*
  (`HM_TEST_PIPELINE_RECREATE_FAIL_AFTER_DESTROY`):
  `HSTREAM_PIPELINE_RECREATE status=injected-failure phase=after-destroy`,
  then the answer `failed reason=pipeline-recreate-failed`, `App run
  failed`, and the process ends with status 13, as at the base (13). *A
  failure after the creation*
  (`HM_TEST_PIPELINE_RECREATE_FAIL_DURING_CREATE`): `phase=during-create`,
  the same answer, status 13 at both. *The deadline*
  (`HM_TEST_RUNTIME_SEEK_TIMEOUT_MS` with the two delays past it): the
  answer `failed reason=pipeline-recreate-timeout` at both, then
  `HSTREAM_SEEK_RECOVERY status=ready` once the replacement plays, and the
  run goes on to its end with status 0. *The two delays alone*: the seek
  answers `ok position_ns=20000000000` at both. *The playlist's fence hook*
  (`HM_TEST_RUNTIME_SEEK_INJECT_REPLACEMENT_PLAYLIST_CALLBACK`):
  `HSTREAM_URI_PLAYLIST_CALLBACK status=replacement-fenced
  action=replacement-switch source=0` at both, and the seek answers `ok
  position_ns=20000000000`. The fence that does not hold, and a failure of
  each of the other steps, are the tests': `seek_steps_test` makes the fence
  fail over the builder's own bin, and `seek_callers_test` fails each of the
  seven steps that can fail and finds the seek ended there, no later step
  called and the record released.
- **The reference run**, both profiles, the two programs in turn: **in, and
  within the budget in both profiles.** Three pairs a profile on the RTX
  4090's host, base and head in turn with the order exchanged in the second
  pair, the base's program at `d3be06e64` and the head's at `3abc05a0f`,
  which are the two the seek's launches ran. Each of the 3 rounds counts:
  the device was empty and the host's one-minute load under 8 at both ends
  of each run (the highest 4.43), and in the device's readings by process,
  taken once a second through each run, no other process shows. Standard:
  the base 77.367 frames a second (the median of 77.370, 77.316 and 77.367),
  the head 77.243 (77.243, 77.080, 77.399); head less base by pair -0.16% at
  the median, from -0.31% to +0.04%; the device's memory 7,347 MiB above the
  level before at the base and 7,347 at the head. Low-memory: the base
  68.537 (68.469, 68.537, 68.626), the head 68.291 (68.547, 68.291, 67.996);
  by pair -0.36%, from -0.92% to +0.11%; 5,007 MiB and 5,007.
  `scripts/reference_run.py compare` over the three pairs of a profile says
  within the budget for the standard profile and within the budget for the
  low-memory one. The review's own hold agrees for the standard profile:
  three clean pairs, head less base +0.04%, +0.10% and +0.08%, the same
  7,347 MiB in its six runs, within the budget. A first hold of two rounds
  read the device at a run's two ends alone and is not counted: one pair
  began beside another program on the device, one under a load of 8.91, and
  in the two that were clean by their ends one run's peak of the device's
  memory stood 391 and 783 MiB above its pair's, which a program that came
  and went during a run explains and the ends do not show. The seek's times
  below time a seek, not the frames. The Jetson's frame rate is not measured
  for this unit.
- **The Jetson**, natively, base `d3be06e64` and head `3af4c25f4`. *Built
  and compared*: 9,360 of the base's 9,440 outputs are the same bytes, 80
  differ and 16 are only the head's: x86-64's lists path for path, but for
  the two shared libraries, which stand under that machine's directory; the
  program that links at neither side is the same manual test. The 2,630
  compile command lines both sides have are identical, and 6 are only the
  head's. Unoptimised by symbol, 5 functions differ of 12,863 names: the
  same five, and the same names at one side alone, as on x86-64. *As
  shipped*, the board's own objects by symbol: of 983 functions both sides
  have, 15 differ. 5 are edited: the four of the seek and
  `runtime_seek_is_local_render_only`; they run at a seek's command and on
  the seek worker, and `try_complete_runtime_seek` only while a seek is
  pending. 4 are the application's own, unedited: the Pipeline tab's
  inspection of an element and `is_preview_overlay_command`, each called
  from the handler of a command's line;
  `configure_rink_mask_preparation_pipeline`, at start-up; and
  `recreate_pipeline_impl`, in nothing but nine numbers, the lines its
  messages name. 6 names, of four bodies, are inline functions of headers:
  one of yaml-cpp's and two destructors of a status's value, called while a
  launch is configured and initialised, and the instance of a vector of
  strings that x86-64 has too. None runs for a frame or a buffer. *The
  unit's tests* and four that compile a shared file pass on the board, 8 of
  8. *Sessions*: `keys`, `bounded-run` and `source-error` under the discard
  sink, three recordings a side in turn, in three holds, each with the
  checks around it (no kernel line of the GPU's, the GPU answering
  afterwards, the desktop session alive). `keys` and `bounded-run` are
  equal, 6 recordings of 6 each, base against itself, head against itself
  and base against head. `source-error` is not equal by the tool. Its
  verdict for the series is 13 of 18 recordings that ran to their end and
  are equal, 4 that differ and 1 set aside, and the five are this session's.
  In its words "4 of 5 recordings differ" from the base's second, the base's
  third among them; a side against itself, 1 of the base's 2 differs and 1
  of the head's 3. Each differs in one record, the player overlay's count of
  renders at the run's end: 823 and 824 at the base and 826, 825 and 826 at
  the head. On that board the count is 823 to 826 over the 44 recordings of
  the session that this work's units keep, with more than one value in 8 of
  the 10 sets of one program that hold two recordings or more; on the RTX
  4090's host it is 826 in all 241. So on that board the count varies
  between two runs of one program, and the tool, which keeps it, cannot call
  two such runs equal. Of the sixth recording, the base's first, the tool
  says "the table does not classify HSTREAM_CALIBRATION" and sets it aside:
  its launch began to prepare a rink mask, which no other launch of the
  series did, and the recording's own memory limit of 8 GB ended it there;
  it is the base's program, and why that launch found its saved mask
  unusable was not found. Not run there: a seek, because the only display on
  that board is its user's desktop session, and nothing timed: the board's
  frame rate is not measured for this unit, and the RTX 4090's reference run
  in both profiles is the performance measure.
- **The ROCm test set**, by id: 384 of 463 pass at the base and 384 of 465
  at the head, and the rest are skipped as NVIDIA-only; the 2 only the head
  has are the two new tests, skipped, and no test changes its status.
- **Target kinds**: under ROCm (rocky, at `3af4c25f4`) 1,390 rules, of which
  a ROCm build has 1,063 and leaves out 327 as NVIDIA-only, where the base
  has 1,387, 1,063 and 324: the three more are the two tests and the wrapper
  of one. Under CUDA (ripper, at `3abc05a0f`) a build has 1,232 of the 1,390
  and leaves out 157 as AMD-only and 1 by a constraint of its own. No
  problem at either.

**The seek that was not answered.** The hold that first timed the seek was
to make two rounds of twenty seeks a launch. Its first launch, the base's,
answered twenty. Its second, the head's, sent its first seek at the first
progress record and no answer came in 120 s; the driver's interrupt did not
end the run and it was killed 20 s later, which left the game claimed, so
the hold's other two launches did not run: that attempt lost its pairs, and
the forty above are a later hold's. No stack and no core were taken. What is
kept is the launch's output with the second of each line, and the
application's own event log, which names each line's thread. By it the three
phase records are the seek worker's; `HSTREAM_SEEK_RECREATION
status=published`, the two lines of the first source's turn and GLib's line
at that source's decoder restart are the main thread's; the second source's
lines, and that GLib line a second time, never came; and after `User
Interrupted..` neither the `status=failed ... reason=pipeline-stopped` that
the main loop's timer prints for a pending seek nor the end came in 20.6 s.
So the record says: after the nine steps had returned, on the main thread,
in the second source's turn of the playlist's positioning
(`seek_uri_playlist_initial_positions` of `deepstream_source_bin.cpp`),
before that source's decoder was started again: at the source's mutex, in
its first flushing seek, or in its decoder's change to NULL.

*Why nothing ended it.* No watchdog covers the positioning: the seek's only
one is around the pause and `SeekStop`. The seek's deadline is read in
`advance_runtime_seek`, which runs on the main thread, and so does the timer
of 400 ms that acts on an interrupt. All of that is the base's, so the
positioning is not bounded at the base either.

*A reading, which is not shown.* Each source's first decoded buffer is held
by a blocking probe on the decoded pad, which only the main thread removes,
at the positioning's end. The positioning takes the source's decoder to
NULL, and that waits for the decoder's streaming thread to leave its pads. A
thread that stands in the probe at that moment is never released. That the
cause lies there, in a function this unit does not touch and whose object is
the same bytes at both sides, is no more than that reading; and the
comparison by instructions is of the unoptimised objects, where the program
that stopped is the optimised one, in which `seek_runtime_sources` is 2,088
bytes for 4,737. The review read the steps against the base's lines for what
the worker holds across a step, where the probes, the signals and the
barrier are armed and cancelled, and which waits come before a return, and
found no interleaving that the head makes possible and the base does not.

*Counted* by the seeks that replaced their sources, the ones that can stop
there, on that host. This unit's launches and recordings: the head 223, of
which 222 were answered, and the base 239, each answered. The review's three
holds, from the outputs it kept: 362 at the head and 341 at the base, each
answered. Together one of 585 at the head and none of 580 at the base, which
does not tell the two sides apart. The other cut units' recordings of that
host hold 528 more, each answered.

*What was tried to meet it again*, base and head in turn each time. The
launch that stopped had a slow start: its first progress record names 56.9
frames a second where the 96 other scripted launches that were not slowed
name 84.3 to 88.7, and that hold's two launches took 0.736 and 0.717 s to
`sources-ready` where the 54 that repeated the seek took 0.413 to 0.559. The
same first seek in 27 launches a side was answered in each, which at one in
some hundreds is no reproduction that failed. The playlist's own wait
between its two sources' turns, one seek a launch with the wait at 30, 60,
80, 90, 100, 110, 130 and 160 ms, 8 launches a side: the lines of the two
turns stand 0.109 to 0.200 s apart there, in no launch less than the wait
asked for, where they stand 0.091 to 0.116 s apart in 58 launches without
it, and every seek was answered `ok`. A slow start made on purpose: the
application on one processor with a busy loop beside it on that processor,
which is what the review's second hold found to make the start slow, and
with two loops in the last round; twenty seeks a launch, 4 launches of the
base and 4 of the head in turn. Their first progress records name 70.9 to
73.4 frames a second at the base and 70.8 to 73.7 at the head, and their
first seek took 0.69 to 1.02 s and 0.65 to 1.16 s to `sources-ready`. At the
head 80 of 80 seeks that replaced their sources were answered `ok`. At the
base 76 of 77 were, and one failed: in the launch with 2 loops, `@seek 0`,
sent as soon as the seek past the end was answered, was answered `failed`
with `first-frame-timeout` after 11.1 s, and the application ended. Its
three phase records, `published` and both sources' positioning lines are
there, and then no frame came until the seek's deadline. So the base,
slowed, has a seek that stalls after the steps too, where the deadline runs;
it is not the same place. No answer took thirty seconds, so no stack was
taken. And the review's holds: twenty seeks a launch as they are, then
slowed in that way, then the session `seek`.

*What would settle it*: one more with every thread's stack, at either side,
which the scripted launches keep where an answer does not come in thirty
seconds; or a bound on the positioning that reports where the main thread
stands, which the seek lacks at the base too.

**The merge of master.** The branch took master `8de67d9e5` in `3183fec1a`:
units 8, 13, 14, 15 and 18 of this plan as they were merged, and eight
changes beside them. Four files conflicted, each resolved by a script that
holds both sides' text word for word: `AGENTS.md` (two adjacent paragraphs,
master's, with this unit's one corrected sentence put back), this plan's
risks bullet (master's sentences with this unit's tail),
`src/apps/hstream-cli/BUILD.bazel` (both sides' test rules) and the
provenance report (its script's output at the merged tree). Git's own tree
of the two parents differs from the merge's in 5 paths: those four and
`src/apps/apps-common/BUILD.bazel`, where unit 18's comment said that
`:deepstream_apps_common` names the sources' side last, which is the factory
table's place since unit 15. The askers' test merged without a conflict and
was read by hand: it is unit 18's later reading with this unit's four
functions in its table; it passes over the merged files, and 9 edits of the
four functions' text, each reading the bin in a way the reading says it
sees, each fail it. Master did not edit the cut's five functions: their text
is the same at the base and at master, and at the head and at the merge.
Master's three calls of `pause_web_preview_transport` stand in
`handle_runtime_command_line`, none in a function of the cut.

The merge is measured without the device, master against the merge in one
output root a configuration.

- **Outputs.** On x86-64 9,440 of master's 9,524 are the same bytes, 84
  differ and 16 are only the merge's: the unit alone's 80 and 16, path for
  path, and 4 programs that master added and that load the library that
  gained an object (`archive_encoder_io_mode_test`,
  `browser_session_application_test`, `browser_session_test`,
  `render_window_sink_test`), each the same by symbol. Under ROCm 8,816 of
  8,819 are the same bytes, and the 3 that differ are the unit alone's three
  header copies. The compile command lines both sides have are identical,
  2,650 and 2,214.
- **By symbol.** Unoptimised, 5 functions differ of 12,857 names, and the
  functions that differ and the names only one side has are the unit alone's
  lists. Optimised, 17 of 1,128 differ: the unit alone's 8 edited names, and
  its 15 that only the merge has, each of those with the size it has alone.
  `seek_runtime_sources` is 2,103 bytes for master's 4,756 (alone, 2,088 for
  4,737) and `seek_runtime_impl` 4,363 for 4,358 (alone, 4,360 for 4,359):
  master changed neither's text, and what the compiler puts into them of
  what they call is master's. `try_complete_runtime_seek`, the one edited
  function that runs at a message, and only while a seek is pending, is 366
  bytes for 346, as alone. Of the unedited functions whose layout differs, 5
  are among the unit alone's seven of the application, and two destructors
  of a status's value take the place of its three inline ones; by the
  object's relocations they run at start-up, at a stage's change and at a
  command.
- **Tests.** The unit's five pass ten times each on ripper, each run inside
  the container. The 10 tests of this repository that the merge has and the
  base had not, less this unit's two and one that starts the application,
  and unit 18's three, pass once on the RTX 4090's host, each inside the
  container without the device. The three tests that start the application
  on the device ran at the end of a hold of the GPU's lock, as one short
  job, at `b60405bc4`: 3 of 3 pass, `factory_table_launch_test` (14
  launches), `application_launch_test` (58 launches),
  `backend_identity_launch_test` (17 launches), and nothing of theirs was
  left running. Without a device, in the container, two of them pass at the
  merge (`application_launch_test`, `backend_identity_launch_test`) and the
  third, `factory_table_launch_test`, fails for want of the device's own
  answers, as it must.
- **Kinds.** Under CUDA 1,407 rules, of which a build has 1,249 and leaves
  out 157 as AMD-only and 1 by a constraint of its own. Under ROCm 1,407,
  1,068 and 339 NVIDIA-only, where master has 1,404, 1,068 and 336: the
  three more are this unit's two tests and the wrapper of one. No problem at
  either.
- **The ROCm test set** at master and at the merge: at master 474 tests, 387
  pass and 87 are skipped as NVIDIA-only; at the merge 476, 386 pass, 89 are
  skipped and one timed out. By id: the 2 tests only the merge has are this
  unit's two, skipped; 473 have the status they have at master; and
  `find_obsolete_mp4s_test`, a Python test of a script that neither the
  merge nor the wording touches, timed out once in the set's run, where four
  tests run at a time, and passes ten of ten alone at both sides, one run at
  a time (4.8 to 5.6 s at the merge and 4.3 to 8.1 s at master).
- **The CUDA suite** was not run at this merge: at a merge it is a job of
  the device, run only when fewer than three stand at the GPU's lock, and
  the tests above, the ROCm test set and the builds of `//...` in both
  configurations stand for it.

On top of the merge, `b60405bc4` rewords sentences of this plan and two
comments of the unit's sources, each with its number of lines kept: x86-64's
9,540 outputs and ROCm's 8,819 are the merge's bytes, and the provenance
report is the same bytes. The tests' commit `01603e9e5` follows, for the
review: the watchdog's case in `seek_callers_test` and one comment of
`SeekStepsTest.cpp`; 3 of the x86-64 outputs differ from the commit before
it, that test's object, dependency file and program, and the unit's five
tests pass ten times each on ripper, each run inside the container.

**The second merge of master.** After the review the branch took master
`634f81204` in `7e9d7b9ed`, on top of `01603e9e5`: units
[21](#unit-21-sinks-and-audio) and
[16](#unit-16-model-preparation-and-the-sampler) of this plan, the sinks'
seam and audio and the model preparation and the sampler, and the changes
merged beside them. Five files conflicted, none of them code, each resolved
by a script that holds both sides' text word for word: `AGENTS.md` (the
sentence that lists NVIDIA's sides: both units' items stand),
`docs/amd-gpu.md` and this plan (one sentence each that unit 21 and this
unit had corrected: master's words), `src/apps/apps-common/BUILD.bazel` (the
comment over the library's options, where each of the two had added a
sentence about its own source: both, as one) and the provenance report (its
script's output at the merged tree). Git's own tree of the two parents
differs from the merge's in 6 paths: those five and unit 18's test of the
functions that ask the sources. That test allowed `create_pipeline` one
member of the source bin, `multi_src_bin.sub_bins`, in the call of the audio
builder. Unit 21 hands the builder the bin itself, so the allowance held
nothing, and this merge takes it out: the test passes over the merged files,
15 functions at 37 places, and over them with the `deepstream_app.cpp` of
the commit before the merge it fails with the line that names
`create_pipeline`'s read.

Master edited one of the cut's five functions. In `seek_runtime_sources`
unit 21 made the three lines that take an audio branch to READY one call,
`hmaudio_bin_reset_for_seek`, inside the loop this unit leaves in the
application between the browser session's detach and `SeekUnlink`. The merge
has the call there, as master has: between the commit before the merge and
the merge the function's text differs in those 4 lines alone, the lines that
differ between the two masters, and the text of the other 4 is the same.
Unit 16's functions are none of the five; its case of the sampler in
`PipelineSeekAdmissionTest.cpp` stands beside this unit's cases of the
sinks, merged by git.

It is measured without the device, master against the merge in one output
root a configuration, by a shorter list than the first merge's.

- **Outputs.** On x86-64 9,515 of master's 9,604 are the same bytes, 89
  differ and 16 are only the merge's: the unit alone's 80 and 16, path for
  path, and 9 programs that master added and that load the library that
  gained an object, the first merge's 4 and 5 more (`hmaudio_bin_test`,
  `sink_bin_questions_test`, `configurator_audio_start_test`,
  `model_preparation_test`, `pipeline_render_audio_mute_test`), 9 of the 9
  the same by symbol at master and at the merge. The 2,684 compile command
  lines both sides have are identical. Under ROCm 8,816 of 8,819 are the
  same bytes, the 3 that differ are the unit alone's three header copies,
  and the 2,214 command lines are identical.
- **By symbol.** Unoptimised, 5 functions differ of 12,719 names, and the
  functions that differ and the names only one side has are the unit alone's
  lists and the first merge's. Optimised, 26 of 1,114 differ: the first
  merge's 8 edited names and its 15 that only the merge has, each of those
  at the size it has alone. `seek_runtime_sources` is 2,086 bytes for
  master's 4,722 (at the first merge, 2,103 for 4,756): the three lines that
  are one call now were inside it at both sides. `seek_runtime_impl` is
  4,363 for 4,358, `stop_sources_for_seek` 189 for 195, and
  `try_complete_runtime_seek`, the one edited function that runs at a
  message, and only while a seek is pending, 366 for 346: each as at the
  first merge. The unedited functions whose layout differs are not the unit
  alone's list, nor the first merge's: what the compiler puts where in a
  translation unit follows what master holds there. Across this merge they
  are 16 names, 5 of inline functions and 11 of the application's own, where
  the first merge's log has 7: 6 differ across both merges and 10 only
  across this one. The 6: a destructor of a result, the three that hold the
  same instructions and name a constant otherwise, the Pipeline tab's graph
  inspection and `configure_rink_mask_preparation_pipeline`. The 10: four
  instances of yaml-cpp's and the library's templates,
  `selected_benchmark_detector` and `publish_paused_layout_frame`, each with
  its cold part, a lambda of `configure_source_preview_sinks`, and
  `is_preview_overlay_command`. By the object's relocations they are
  referred to from what configures and initialises a launch, from the
  commands' own parsing, from the preview's configuration and from error
  paths; none runs for a frame, a buffer, a message or a timer.
- **Tests.** The unit's 5 pass once on ripper, each run inside the
  container, and so do the 19 tests of this repository that the merge has
  and this unit's base had not, less this unit's two and the 2 that start
  the application on the device (`factory_table_launch_test` and unit 16's
  `model_preparation_launch_test`, which were not run at this merge), with
  unit 18's three. The ROCm test set was not run again: the set made at
  `b60405bc4` stands, because this merge changes no ROCm object of the
  unit's, whose difference under ROCm is three header copies, and the unit's
  tests are NVIDIA-only. The CUDA suite was not run at this merge either,
  and nothing of it was run on the Jetson.
- **Kinds.** Under CUDA 1,419 rules, of which a build has 1,261 and leaves
  out 157 as AMD-only and 1 by a constraint of its own. Under ROCm 1,419,
  1,068 and 351 NVIDIA-only, where master has 1,416, 1,068 and 348: the
  three more are this unit's two tests and the wrapper of one. No problem at
  either.

**What unit 29 needs to know.** The nine signatures are answerable by a
source that stays in the graph. `SeekBegin` records the one pad such a
source feeds, or nothing, and returns `TRUE`; `SeekFlush` flushes that peer
and wakes the source's pump; `SeekStop` stops the pump or does nothing;
`SeekUnlink` has nothing to do; `SeekRemove` returns `TRUE` and must not
zero what the source keeps, because the application then asks unit 18's
questions of the same handle; `SeekCreate` and `SeekConfigure` return
`TRUE`; `SeekLink` ends the flush at the peer with the same field;
`SeekStart` lets the pump run. The target does not come through the steps:
it reaches the source through the positioning calls and
`arm_uri_playlist_initial_seeks`, which the orchestration makes between
`SeekLink` and `SeekStart`, and the application's two hooks and its pause
stand where they stood, so an AMD side gets the same failure paths without
writing them. The steps are called on the application's seek worker, never
on a source's own thread.

### Unit 20: sources: errors and teardown

Not built. Its row is in [the order](#the-order).

### Unit 21: sinks and audio

Built. Files: `deepstream_sinks.h`, `deepstream_dsfieldmask.h` and
`deepstream_dsfieldmask.cpp` of `src/apps/apps-common`;
`DeepStreamApplicationSinks.cpp`, `deepstream_hmaudio_bin.cpp` and
`deepstream_hm_bin_helpers.h`, new, beside them; `deepstream_app.cpp`,
`PipelineApp.cpp` and `configurator.cpp` of `src/apps/hstream-cli`; four
tests' sources with their targets, `SinkBinQuestionsTest.cpp` and
`HmAudioBinTest.cpp` (with `testdata/hmaudio_bin_graphs.txt`) in the first
directory, `PipelineRenderAudioMuteTest.cpp` and
`ConfiguratorAudioStartTest.cpp` in the second; the six calls of the
hardware test `UriMultiplePipelineTest.cpp`; the two build files; and the
records of a source built on NVIDIA's (`third_party/deepstream/MANIFEST`,
the pin's `BUILD.bazel`, `scripts/application_files.txt`). It is three
commits, each of which builds and passes its tests by itself: the sink
fields, the builders' move, the audio bin's reads. A fourth, after the
review, moves the six functions of the sinks out of the end of
`deepstream_sink_bin.cpp`, where the first had put them, into
`DeepStreamApplicationSinks.cpp`, and leaves that file as master has it.

**The two seams** are functions of two headers the manifest already holds,
and neither header names anything of NVIDIA's that it did not name before.
Each function takes the record a builder fills as a handle and answers for a
record that was never filled, which is zeros: a backend without the thing
answers as the last column says.

| Declared in `deepstream_sinks.h` | The question | NVIDIA's side | A bin never made |
| --- | --- | --- | --- |
| `sink_bin_element(bin)` | which element stands for these sinks in the graph: what an instance adds, links to and probes at its pad `sink` | `bin->bin` | none |
| `sink_bin_takes_stitched_canvas(bin)` | whether the sinks take the stitched canvas beside Program, on that element's pad `stitched_sink` | `bin->stitched_queue != NULL` | no |
| `sink_bin_tee(bin)` | which element hands every picture to the branches; pacing takes its pad `sink` for where a picture enters | `bin->tee` | none |
| `sink_bin_branch_sink(bin, branch)` | the sink element of the branch made for the configuration's sink `branch` | `bin->sub_bins[branch].sink` | none |
| `sink_bin_branch_queue(bin, branch)` | the queue that holds that branch's pictures ahead of its sink | `bin->sub_bins[branch].queue` | none |
| `sink_bin_first_input_pad(bin)` | the pad at which the first branch that has one takes its buffers, with a reference: where the latency probe goes | the search of `create_pipeline`'s loop, moved | none |

| Declared in `deepstream_dsfieldmask.h` | The question | NVIDIA's side | No audio bin |
| --- | --- | --- | --- |
| `create_hmaudio_bin(parent, config, bin, sources, sink_configs, sinks)` | make this instance's audio branches; `sources` is the source bin's record where it was that record's `sub_bins` | the builder, moved; it reads `sources->sub_bins` itself | nothing is put in the graph |
| `hmaudio_bin_set_render_muted(bin, muted)` | mute or unmute the local sound; how many branches took it | the body of the mute command's loop over an instance: `hmaudio_render_sinkN_volume` by name | 0 |
| `hmaudio_bin_paced_outputs(bin, browser_transport, device_sinks, transports)` | what paces playback here: the sinks that play on a device and, where asked, the encoders of a browser's audio track, each appended with a reference; whether any was | the one walk of `configure_paced_local_playback` | no, nothing appended |
| `hmaudio_bin_reset_for_seek(bin)` | take the audio branches to a fresh sample epoch at a seek; whether that was done | READY, then the parent's state | yes |
| `hmaudio_bin_seek_to_start(bin, start_time_ns)` | put standalone audio at the launch's start; whether the seek was made | `hm::seek_element` on the bin | yes |

NVIDIA's side of the six is a source of its own,
`DeepStreamApplicationSinks.cpp`, in `deepstream_apps_common`, last among
that library's sources and compiled by its command line.
`deepstream_sink_bin.cpp` fills the record the six read and stays NVIDIA's
side of seam 3 by [choice 6](#the-ten-choices-and-how-they-were-made), but
the six do not stand in it. It carries NVIDIA's proprietary tag, and its
notice speaks of modifications to it as well; the six are this repository's
text (five reads of one member each, and the search for the latency probe's
pad, which `create_pipeline` made: of its statements one line, the loop's
`for`, is the sample's); and the other cut units keep NVIDIA's side in a
source of its own. The unit's first commit had appended the six to that
file; the commit that moved them out left it master's, byte for byte, so the
unit changes no file that carries the tag. The new source holds statements
that stood in `deepstream_app.cpp` under its base's notice, so it is built
on that base, the sample's `deepstream_app.c`: it opens with the same notice
and the manifest has a `rebuilt` line for it. By the residue script's five
columns its 33 code lines are one in that base, none elsewhere in the pinned
commit or in an earlier release alone, 2 a first version's and 30 later
commits' (`residue/residue-move.md`), and `deepstream_sink_bin.cpp` has
master's row again. NVIDIA's side of the audio seam is a source of its own,
`deepstream_hmaudio_bin.cpp`, in `deepstream_apps_common` beside
`deepstream_dsfieldmask.cpp` and compiled by that file's command line: the
builders are called by the application and by `UriMultiplePipelineTest.cpp`,
which links that library, and they call the source bin's and the sink bin's
functions (`link_uri_source_audio_src`, `link_webrtc_rtp_src_to_sink`,
`render_playback_realtime`), which are sources of the same library.

**Where the plan was wrong.**

- *Four functions and the builder, not five functions.* The plan's fifth use
  of the audio bin, "the link to a sink", was `deepstream_app.cpp:2503` in
  its count. That read stood in a block under `#if 0`, 13 lines of
  `create_pipeline`, which names `config.hmaudio_config.enable` (an array
  since), the enumerator `DEST_RTSP` (no source has one) and the member
  `pipeline.hmaudio_bin` (no such member): it has not compiled since the
  audio configuration became an array, and the plan's scripts, which strip
  comments and strings, do not read the preprocessor. No statement of the
  application links the audio bin to a sink: each link of an audio branch to
  a sink is made inside the builders, which move whole. A fifth function
  would have had no caller, so the block is removed, with the three sink
  fields and the one read of the audio bin it held, and the seam is the
  builder and four functions.
- *Six questions of the sinks, not three.* The plan names "the sink element
  of a branch, its tee, whether a branch exists". The 36 reads ask three
  more things: the sinks as one element (the instance adds it, links to it
  and probes it), a branch's queue (pacing sets its limits), and the latency
  probe's pad, whose search falls back from a branch's sink to the branch's
  own bin: that fallback is NVIDIA's topology, so the search moves whole and
  the application asks for the pad. No function hands out a member for its
  own sake: the muxer, the payloader, the converter, the encoder and the
  stitched tee have none.
- *About 730 lines* are 843 by the token comparison, and two things among
  them are not the audio builders' alone: the two element-making macros and
  `link_to_tee` are also the stitcher's builder's, which stays. They are one
  private header, `deepstream_hm_bin_helpers.h`, that both sources include;
  `link_to_tee` is in an unnamed namespace there, as it was in the file, so
  each source has the function it had.
  [Unit 17](#unit-17-windows-and-preview-sinks) needs the same header for
  the builder it moves and adds it with the same bytes.
- *One field's function.* The count gives the sink field at line 159 of
  `deepstream_dsfieldmask.cpp` to `add_tee_output_ghost_pad`. It is
  `find_sink_sub_bin`'s, whose first line begins with an attribute the
  grouping script does not take for a function's. `add_tee_output_ghost_pad`
  reads no sink field, is the stitcher's builder's alone and stays.

**State behind the seams.** None is added. The sink bin's record and the
audio bin's stay members of the pipeline's instance record, filled by the
builders and read through the functions. The sink bin's own file-level state
(whether playback is at normal speed, the RTSP servers) is where it was. One
piece of process-wide state moved with the builders: the counter in
`link_audio_pad_to_muxer` from which the ghost pads at a muxer get their
names (`audio_in_N`), a static of that function, which stands in
`deepstream_hmaudio_bin.cpp` now.

**The places.** By the plan's scripts at the unit's base, read again by hand
(`places/fields-by-function-base-5e8e6f249.txt` of this unit's evidence):

- *46 sink-bin fields*, as the plan has them. 39 are in the application's
  own functions: `create_pipeline` 16, `configure_paced_local_playback` 10,
  `create_processing_instance` 5, `create_demux_pipeline` 3,
  `pause_pipeline_for_model_initialization` 2, `recreate_pipeline_impl` 2
  and `destroy_pipeline` 1. 36 of them became calls of the six functions,
  and 3 stood in the block under `#if 0` and went with it. 7 are inside the
  audio builders (`sink_sub_bin_is_created` 4, `find_sink_sub_bin`,
  `find_enabled_sink_sub_bins` and `collect_hmaudio_sink_targets` one each)
  and moved with them.
- *The audio bin's 13 reads*: pacing 2, the mute command 1, the seek 3, the
  configurator's start 6 in three places, and the one under `#if 0`. The 12
  that compile are behind the four functions.
- *The 7 source-bin fields* are in `create_hmaudio_bin` (`config` once,
  `src_elem` four times, `uri_audio_tee` twice) and moved with it. The
  eighth is the call's: `create_pipeline` handed the builder
  `multi_src_bin.sub_bins`, which the plan's script counts among
  [unit 18](#unit-18-sources-flags-counts-and-elements)'s six of that
  function. The call hands `&multi_src_bin` now and reads no field; unit
  18's test of the functions that ask the sources allowed
  `create_pipeline` that one access, which nothing used, until
  [unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission)'s
  merge of this unit took the allowance out.
- *Beyond the count.* A third record inside the builders:
  `HmAudioSinkTarget` holds a branch of the sink bin, which the branch
  builders read 8 times (its muxer, its payloader or FLV muxer, its sink);
  it moved with them. Two lookups by type and by factory name inside the
  audio bin (a device's audio sink is a `GstAudioBaseSink`, the browser's
  audio encoder is `opusenc`) are behind `hmaudio_bin_paced_outputs`. Pacing
  also finds `playback_clock` by name inside the sinks' element; that name
  is `PreviewRouteGraph`'s and portable, so what is cut there is the element
  the name is looked up in. A fourth record that the shared code reads into
  as it read into the audio bin was looked for, in each chain of `.` and
  `->` off the instance records of the four files (`tools/chains21.py`,
  `logs/instance-chains-move.txt`), and none was found: beside the sink
  bin's branches that unit 17 cuts, what is read into there are the small
  bins a builder of either backend fills (the display's and the detector's),
  and the audio configuration, which the parsers fill on both.

**What moved.** By the token comparison of this unit's evidence
(`tools/moved22.py`; `moved/tokens-move.txt`: master `2e66a00b8` against the
unit's head before it took master again, `0a05d4298`), which takes line
ranges of master's `deepstream_dsfieldmask.cpp` and finds each as one
unbroken run of tokens in a new file: 9 ranges, 843 lines, 5,148 tokens.
Lines 57 to 73 (the two macros) and 119 to 136 (`link_to_tee`) are
`deepstream_hm_bin_helpers.h`; lines 77 to 80, 82 to 117, 152 to 176, 178 to
684 and 1562 to 1798 are `deepstream_hmaudio_bin.cpp`, where one line of the
1562 to 1798 range is not in a run: the builder's fourth parameter,
`NvDsSrcBin* src_sub_bins`, is `NvDsSrcParentBin* sources` there, and one
added line, `NvDsSrcBin* const src_sub_bins = sources->sub_bins;`, gives the
moved body the name it uses. The lines are that master's; later master has
one line more above them, an include. What is left of master's file without
those ranges differs from the head's file in three include lines: the
header's include is added, and the includes of `ProgramWatchPlayout.h` and
`pipeline_utils.h`, which the moved builders alone used, are gone.

The statements that became NVIDIA's side of a function are compared the same
way: the probe's search, the mute's body and the reset at a seek each after
one rename, of the record's path; pacing's walk after five (the record's
path, the two vectors, the browser's flag, and the statement that notes
whose sinks pace, which is the function's answer now). The probe's search is
`create_pipeline`'s loop but for the two statements that add the probe and
release the pad, which stay behind the function's answer, and the `break`,
which is the function's `return`. The mute's body is the loop's body with a
count of its own. Pacing's walk is the walk, with the two vectors and the
browser's flag as parameters. The reset at a seek is the condition, and the
start's seek is the condition of the configurator's three statements, of
which the second tested the bin before two tests of the configuration and
tests it behind them now: the two read the parsed configuration and change
nothing, so the same instances are sought.

The four shared files are 912 lines shorter than master's:
`deepstream_dsfieldmask.cpp` 852 (1,799 to 947 at the head),
`PipelineApp.cpp` 33 (10,968 to 10,935), `deepstream_app.cpp` 24 (2,797 to
2,773) and `configurator.cpp` 3 (9,958 to 9,955). `PipelineApp.cpp` also
loses its include of `gst/audio/gstaudiobasesink.h`, which the moved walk
alone used. `deepstream_sink_bin.cpp` is master's file;
`deepstream_hmaudio_bin.cpp` is 945 lines, `DeepStreamApplicationSinks.cpp`
71 and `deepstream_hm_bin_helpers.h` 59.

**What stays in `deepstream_dsfieldmask.cpp`** is the builders of the
stitcher's, the play tracker's and the cropper's bins with their helpers,
`add_tee_output_ghost_pad` among them. In `create_pipeline` the call of the
builder stays where it was: the audio bins are made after the instance bin
is added to the pipeline and before the browser's signaling starts and the
demux's pad is linked.

**The callbacks.** The builder connects `pad-added` to three elements, in
five statements, each with one element of the audio bin as its data and no
allocation: to the bin's own `qtdemux` (for its decoder, or for its queue
where nothing is decoded), to its own `decodebin`, and to the source's
element where the source has no audio tee (for the converter, and for the
queue in the branch that does not run). The callbacks run on the streaming
thread that adds the pad. They are the functions they were, connected with
the data they had, and the audio bin and the source's element live as long
as they did.

**Whose text moved.** `deepstream_dsfieldmask.cpp` is built on the sample's
bin builder, `deepstream_dsexample.c`, and so is the new source. By the
residue script's five columns, measured with the listed files at master
`2e66a00b8` and at the first merge (`residue/residue-base2-all.md`,
`residue/residue-final-all.md` of this unit's evidence),
`deepstream_dsfieldmask.cpp` has 241 code lines in its base, 240 elsewhere
in the pinned commit, 3 in an earlier release alone, 290 that a first
version in this repository's history had and 701 that later commits wrote
before the move, and 197, 117, 2, 147 and 278 after it: 734 code lines left,
44 of them the base's, 123 text of the pinned commit elsewhere, one an
earlier release's, 143 a first version's and 423 later commits'.
`deepstream_hmaudio_bin.cpp`, 945 lines, has 36, 130, 2, 155 and 463; of its
155 first-version lines 118 are `deepstream_dsfieldmask.cpp`'s first
version's and 12 `deepstream_dsfieldmask.h`'s. What it has of the sample is
the frame of a bin builder in `create_hmaudio_bin` (the bin made, the error
macro, the label `done` and the failure's line), so it opens with the notice
`deepstream_dsfieldmask.cpp` opens with, and the manifest records it on the
same base: three lines name `deepstream_dsexample.c` now.
`deepstream_hm_bin_helpers.h`, 59 lines, holds no line of a sample's builder
(2 lines in its closest file of the commit and 10 elsewhere: an include and
the closing lines of a macro and of a function) and carries no notice.
`DeepStreamApplicationSinks.cpp`, 71 lines, has 33 code lines: one in its
base, the sample's `deepstream_app.c` (the loop's `for`), none elsewhere in
the pinned commit, none in an earlier release alone, 2 that count as a first
version's and 30 that later commits wrote (`residue/residue-move.md`).
`deepstream_sink_bin.cpp` has its row of master again, 1,035, 121, 2, 19 and
937; with the six at its end it had 1,035, 122, 2, 19 and 968. At the head,
with master's later lines (`residue/residue-merge3-all.md`), the rows of the
unit's files are these but for one line: `deepstream_dsfieldmask.cpp` has
118 lines elsewhere in the pinned commit, an include that master added.

**Where the lines of the shared files stand**, for the units that cut the
same functions. `seek_runtime_sources` is
[unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission)'s:
its three lines that took the audio bin to READY are one statement, `if
(!hmaudio_bin_reset_for_seek(&instance.hmaudio_bin)) return FALSE;`, inside
the loop over the instances that was there, and the unit changed nothing
else of the function. In `create_pipeline`, `destroy_pipeline`,
`pause_pipeline_for_model_initialization` and `recreate_pipeline_impl` the
unit changed the sink's reads. The source's it left:
[unit 18](#unit-18-sources-flags-counts-and-elements)'s questions, which
master has since the second merge, and unit 20's reads stand as those units
have them, but for the builder's argument in `create_pipeline`, which is the
source bin itself. [Unit 17](#unit-17-windows-and-preview-sinks)'s 16 sink
fields in the preview and the windows are as they were; four of its
questions are `sink_bin_branch_sink`'s and `sink_bin_element`'s.

**The tests.** Four targets, NVIDIA-only, in the ordinary suite. Each needs
no GPU, and its own process reaches no device, bus or server of the host
(`tools/trace-under24.sh`, `tools/trace_sum24.py`,
`logs/sound-trace-ripper-sound1.txt`): traced for `connect`, `socket` and
every file opened, twice each under Bazel on the x86-64 build host and
inside the container without a GPU (the audio test by hand there, the other
three twice each under Bazel), in 15 whole runs the test's process makes no
`connect` call and no socket and opens nothing under `/dev/snd`,
`/proc/asound`, `/run` or `/var/run`. Of the host's it opens shared
libraries and GStreamer's plugins, the loader's cache, GnuTLS's
configuration, the time zone, `/dev/urandom`, entries of `/proc` and of
`/sys/devices/system`, and it lists `/dev`, `/dev/dri` and the plugin
directories, which is GStreamer's check that its registry is current. The
real-time kit daemon's journal has no line for ten runs of each of the four
under Bazel, nor for ten of the audio test by hand
(`logs/sound-journal-ripper-sound1.txt`). Where the registry is out of date
GStreamer first runs its plugin scanner, a process of its own that loads
every plugin of the host, as for every test of the repository that
initialises GStreamer: what those plugins open is theirs (on that host the
GPU's device files, the render nodes and udev's database; inside the
container udev's database alone), and no sound device, bus or sound server
is among it.

- `sink_bin_questions_test` asks the six of a bin never made, of bins it
  fills branch by branch (each question's own member; and the probe's
  search: a branch without a sink, a sink's own pad with its reference, a
  sink's pad ahead of its branch's bin's, the bin's where the sink has none,
  a branch with neither passed over, the first of two, the last branch) and
  of the bin `create_sink_bin` makes for a browser's shared target. Up to
  that bin the questions are held to making neither GLib nor GStreamer
  complain: a search that asks a branch's bin that is not there answers as
  before, and is complained of.
- `hmaudio_bin_test` runs `create_hmaudio_bin` for 95 cases: no bin (seven
  ways); the source's audio tee into each kind of sink; a browser's private
  session paced and not; a configuration's ways of naming its sinks; a
  decoder's pad that appears later; a file of its own as it was encoded and
  decoded for another sink; a batch viewer's and a batch preview's playout
  bounds, and a bound where neither is; a device; a bin that cannot be begun
  (a parent that has an element of its name, a source whose own bin is not
  there); a sink whose branch, muxer or endpoint is missing or takes no
  sound; each of the 19 factories the builders ask for taken out of the
  registry, as on a host that lacks the plugin, in each setting in which
  such a host gets as far as asking (26 cases); for the factories of a
  sink's branch, an element without pads registered in the factory's place
  (18 cases), which is what makes `link_elements` fail; and a parser and an
  encoder with a sink pad alone and an encoder whose pad takes pictures, for
  a link that fails with a pad on one side and on both; and, added after the
  review, a tee with a sink pad alone, which links to what is before it and
  gives a branch no pad, and a decoder that adds a second audio pad when its
  first is linked. Each case is written down as its result, what the builder
  said on standard output and on standard error while it worked, and, for
  the bin it made, each element by name with its factory, each property
  whose value is not a newly made element's, and each pad with its peer.
  Those 3,461 lines are compared with a file printed at the unit's base,
  where the builder stood in `deepstream_dsfieldmask.cpp`, by the same test
  source with the fourth argument written as the base takes it: a difference
  is a difference from the builder before the move. The text holds nothing
  that is GStreamer's own count or default, and nothing a build or a run
  owns (a source line's number in a message, an address, a failed link's
  caps): the same 3,461 lines are printed under GStreamer 1.24.2 and under
  1.28.2 (the 93 cases the review read, by the repository's build at the
  base on monster and ripper and by a build made by hand on rocky; the two
  cases added since, by hand on rocky and, in the review, on ripper: the
  same lines at the base as at the head). The elements before the bin's tee
  get no stand-in without pads: the SDK's linking macro reads the pads of an
  element that did not link without asking whether it has any, at the base
  as at the head; the tee's stand-in has a sink pad for that reason. The
  test then asks the four functions of a bin never made, which may make
  neither GLib nor GStreamer complain, and of bins it fills: three monitors'
  volumes muted and unmuted beside elements that are no monitor's; the walk
  with and without the browser's flag, past an element that no factory made,
  leaving the bin and its elements with the references they had; a bin that
  records the states it is asked for (READY and then its parent's, a refused
  READY, a bin without a parent); a bin that seeks and one that cannot. The
  test gives itself a sound configuration of its own before GStreamer is
  initialised: `ALSA_CONFIG_PATH` names a file it writes into its own
  directory (a null device for playing and recording, no control device,
  nothing of the host's included). One of its cases needs it: the builder's
  callback for a decoder's pad dumps the graph, the dump reads the ALSA
  sink's card name, and for that name ALSA reads its configuration, which on
  a desktop names a sound server's plugin. After the cases the test fails
  where an ALSA plugin is mapped into the process; and for a run that fails
  so, the addresses a sound server's client asks (`PIPEWIRE_REMOTE`,
  `PULSE_SERVER`, the two bus addresses) name files in the test's directory
  and `XDG_RUNTIME_DIR` is unset. With the statement that names the
  configuration taken out, inside the container, the test fails on that
  check alone and its only `connect` calls are to those names and to the
  name service cache's socket, none of which is there
  (`logs/sound-mutant-rocky-gst128.txt`; rocky, by hand, GStreamer 1.28.2).
  The golden file holds no card's name, and the sound configuration changed
  no line of it.
- `pipeline_render_audio_mute_test` runs `set_render_audio_muted_runtime`
  over contexts it fills: the refusal's words where nothing plays, a context
  without a pipeline and one of another stage passed over, the record's
  count over two instances, the stage that plays.
- `configurator_audio_start_test` runs `Configurator::post_config_pipeline`
  on each of its three ways (exactly paired cameras, positioned playlists, a
  paused pipeline) with audio bins that seek and that cannot: which
  instances are sought, what a failed seek ends with, which launches seek
  nothing.

`create_pipeline`'s, pacing's, the seek's, the model pause's and the
recreation's places have no test at the level of a function: they run where
a pipeline has been made. What they have is the comparison by symbol, the
graphs, the sessions and the launches below, each at master and at the
merge.

**The sweep.** The list of single edits is made by the shared tool before
any is run (`sweep/mutants.tsv`, at `f08d3f57a`): 901 mutants, 815 of
`deepstream_hmaudio_bin.cpp` (every place of the file, each of the tool's
operators) and 86 on the lines the unit changed in the four other files (18
on the six functions of the sinks, which stood at the end of
`deepstream_sink_bin.cpp` then, 34 in `PipelineApp.cpp`, 13 in
`configurator.cpp`, 21 in `deepstream_app.cpp`; the default operators). Each
is built on ripper and the unit's four tests are run against it, four
mutants at a time, each test in a process namespace of its own with the file
systems read-only but its scratch and with no GPU in reach, after the
unedited tree passed the same way (`logs/sweep-ripper.log`,
`sweep/results.tsv`). The whole list ran at `f08d3f57a`, against the tests'
first text: 600 fail a test, 279 pass every test and 22 have the unedited
build's bytes. The 279 ran again at `86903296e`, where 85 fail, and the 194
left at `3f0a80332`, where 39 fail. The two commits change tests and the
golden file alone, and their cases are for what a case can reach of the
survivors; a failure at an earlier commit stands, since the tests only
gained cases and lines. After the review the six functions stand in a source
of their own, and the same 18 edits, made there (`sweep/mutants-sinks.tsv`),
each fail `sink_bin_questions_test` at the second merge
(`sweep/results-sinks-merge2.tsv`); and the audio builders' test has two
more cases, with which 5 of that file's 101 survivors fail at `03d83aa01`
(`sweep/results.tsv`; the review's rerun at its own commit with the two
cases has the same five). At the end 729 fail a test, 150 pass every test
and 22 have the unedited build's bytes: of `deepstream_hmaudio_bin.cpp` 697
fail, 96 pass and 22 have the same bytes; of the six functions of the sinks
the 18 fail, where they stood and where they stand; of `configurator.cpp`
the 13 fail; of `PipelineApp.cpp` one fails and 33 pass; of
`deepstream_app.cpp` the 21 pass. The survivors are named by line under
"What no check holds".

**Measure.** Master `2e66a00b8` against the merge `f08d3f57a`, which holds
the unit's three commits, and each of the three against the one before it
where a part is measured by itself. After the merge stand two commits that
change two tests and the golden file, a documents' commit, and what the
review brought: a test's own sound configuration, the six functions of the
sinks in a source of their own, two more cases, and two more merges of
master with the documents' commit after them. Where a measure is of another
commit than those two it is named, and what was measured at the later merges
is under "Master, taken three times". "Master" and "the merge" are these two
commits throughout; the unit's base, `5e8e6f249`, is named where it is
meant. Two hosts built them: the outputs by hash, the command lines and the
comparisons by symbol are of ripper's builds (`hstream-cli`
`86e1d16b98b08219` at master, `48122f6aebc09e42` at the merge), and the
suite, the recordings, the graphs, the archives and the launches are of
monster's builds of the same commits (`0be23242ef84b298`,
`95a9a7fd9853caa7`). The logs and the tools are this unit's evidence; the
files of the unit's own hardware runs carry `u21` (the RTX 4090) or `j1`
(the Jetson) in their names.

- *Each commit by itself*, x86-64: at each of the three the application, the
  hardware test whose calls the second changes and the unit's tests that the
  commit has are built, and those tests pass (`logs/test-ripper-part-1.log`
  to `-3.log`).
- *Compiled, by symbol*, x86-64 (ripper), the unit's six sources at `-O0
  -D__LINE__=0`, function by function (`tools/objcmp.py`, which compares a
  function's instructions with every place the assembler left for the linker
  named by what its relocation names). The base against part 1: 20,346
  functions are the same instructions, 7 differ, which are the functions
  that hold the calls (`create_pipeline`, `destroy_pipeline`,
  `create_demux_pipeline`, `create_processing_instance`,
  `configure_paced_local_playback`,
  `pause_pipeline_for_model_initialization`, `recreate_pipeline_impl`), and
  the six of the sinks seam are new. Part 1 against part 2: 20,357 are the
  same, among them the builders' functions in their new object;
  `create_pipeline` differs by the call's argument; `create_hmaudio_bin`
  stands under its new signature, and its instructions are the base's and
  three more, the added statement, once stack slots, its own name and the
  places of its strings are taken out (`tools/builder_o0_diff21.sh`: 1,742
  instructions and 1,745, at part 1 against part 2 and at master against the
  merge; `moved/create_hmaudio_bin-x86-o0-diff-c1-c2.txt`,
  `-base2-final.txt`). Part 2 against part 3: 20,355 are the same, 4 differ
  (`configure_paced_local_playback`, `seek_runtime_sources`,
  `set_render_audio_muted_runtime`, `Configurator::post_config_pipeline`)
  and the four of the audio seam are new. Master against the merge: 20,342
  are the same, those ten differ, the builder has its new signature and the
  ten functions of the two seams are new (`logs/objcmp-ripper-x86-part1.txt`
  to `-part3.txt` and `-whole.txt`).
- *Optimised*, the same sources as shipped but for `__LINE__`
  (`-D__LINE__=0`): on x86-64 38 functions differ between master's objects
  and the merge's (`logs/optimised-ripper-x86-whole-l0.txt`; sizes in bytes
  at master and at the merge). 14 hold edited code: eight of the ten edited
  functions (`create_pipeline` 12,406 and 12,425, `destroy_pipeline` 1,406
  and 1,441, `create_processing_instance` 2,178 and 2,174,
  `configure_paced_local_playback` 2,787 and 1,854, `seek_runtime_sources`
  4,737 and 4,697, `recreate_pipeline_impl` 6,627 and 6,627,
  `set_render_audio_muted_runtime` 1,791 and 294,
  `Configurator::post_config_pipeline` 1,824 and 1,810), the cold parts of
  five of them (166 and 150, 72 and 72, 130 and 106, 391 and 393, 206 and
  206, in that order without `create_processing_instance`,
  `recreate_pipeline_impl` and the mute), and `createMainLoop` (8,243 and
  8,211), which holds `pause_pipeline_for_model_initialization` and calls
  `sink_bin_branch_sink` at the merge. The tenth, `create_demux_pipeline`,
  is no symbol of the optimised objects either. One is a moved function,
  `create_audio_branch_queue`, 473 and 658: `link_to_tee` is no function of
  the new object, where it has one caller and the optimiser puts it there. 7
  are inline functions of headers: the two destructors of
  `YAML::detail::iterator_value` (in `configurator.o` 285 and 282), the two
  of a status that holds a game's owner (215 and 211),
  `configure_rink_mask_preparation_pipeline` (1,116 and 1,081), a method of
  `std::mersenne_twister_engine` (363 and 363) and a copy of
  `YAML::Node::operator=` specialised for its object (475 and 331). For the
  weak ones whose size differs, the linked `hstream-cli` keeps
  `PipelineApp.o`'s copy at both sides (`tools/weak21.py`,
  `logs/weak-ripper-x86-l0.txt`): the status's destructors 215 then 211,
  `configure_rink_mask_preparation_pipeline` 1,116 then 1,081, and
  `iterator_value`'s destructors `PipelineApp.o`'s unchanged 166, not
  `configurator.o`'s. 16 are functions of `PipelineApp.cpp` and
  `configurator.cpp` whose source did not change, compiled otherwise because
  the file around them did: `inspect_element_properties_runtime` with its
  cold part (2,977 and 2,881; 234 and 166),
  `Configurator::lock_current_stitching_artifacts` (1,420 and 1,420),
  `is_archive_recovery_path` (1,563 and 1,371; cold 126 and 118),
  `retire_archive_recovery_guards` (2,424 and 2,400; cold 204 and 208),
  `archive_cleanup_target_has_pending_transaction` (2,955 and 2,955),
  `Configurator::log_enabled_bins` (1,709 and 1,709), three parts of
  `configure_source_preview_sinks` (763 and 760, 1,331 and 1,293, 272 and
  268), a lambda of `Configurator::configure_program_watch` (1,708 and
  1,761; cold 184 and 194) and one of `recover_stale_archive_work_files`
  (1,249 and 1,216; cold 66 and 66). None of the 38 runs for a buffer or is
  called by a function that does (`tools/reach21.py`,
  `logs/reach-ripper-x86-final-l0.txt`): the six objects have 15 functions
  that run for a buffer, the pad probes and the callbacks for a batch and
  for completed output; by the calls these objects make by name they reach
  19 functions, themselves among them, and none of the 38 is one of the 19.
  No function of what is left of `deepstream_dsfieldmask.cpp` differs, and
  none of `deepstream_sink_bin.cpp` but the six new ones it has at the
  merge. The text of the optimised objects, in bytes at master and at the
  merge: `deepstream_dsfieldmask.o` 67,361 and 41,678;
  `deepstream_hmaudio_bin.o`, new, 29,872; `deepstream_sink_bin.o` 57,390
  and 57,715; `PipelineApp.o` 814,500 and 810,928; `configurator.o`
  1,099,039 and 1,098,829; `deepstream_app.o` 40,927 and 40,976;
  `hstream-cli` 17,253,776 and 17,254,012 (`logs/sizes-ripper-x86.txt`).
  What the optimiser did with them is what the timed runs below cover.
- *Outputs by hash*, x86-64 (ripper), master from nothing with no cache and
  the merge on top of it in the same root, `//...` with the manual rules
  that reach a changed file: 9,300 of master's 9,416 outputs are the same
  bytes at the merge. Of the 116 that differ, 34 are objects, each of one of
  the unit's five edited sources or of the hardware test whose calls it
  changes, and no object of another source differs
  (`tools/shacmp_sources.py`,
  `logs/shacmp-sources-ripper-x86-base2-final.txt`); 12 are dependency
  files, three of them of tests that include `deepstream_dsfieldmask.h` and
  whose objects are the same bytes; the rest holds those objects or names
  the unit's files: 4 archives, 4 shared objects, 52 programs, 4 copies of
  the two headers and 6 lists of the pin's tests' files. 30 are the merge's
  alone: the new source's objects, the four tests with their files, and
  `configurator.cpp` compiled for one of them. One manual rule does not link
  at either commit, `configurator_scoreboard_uri_test`. The compile command
  lines both have are identical: of `//...`, 1,974 at master and 1,986 at
  the merge, with the 1,974 both have identical; and 1,972 identical for
  each of the three commits against their base
  (`logs/cmdcmp-ripper-cuda-*.txt`). The manual rules are in no such table:
  their outputs are among the hashed ones, their command lines were not
  compared.
- *The six functions of the sinks in a source of their own* (`0a05d4298`,
  after the review; the first merge against it): in one output root on the
  x86-64 gate host, with no cache, of the merge's 9,446 outputs 9,406 are
  the same bytes; of the 40 that differ 4 are objects, the sink bin's two,
  which are master's bytes again, and the two tests' that the test commits
  changed, and the rest holds them (2 archives, 2 shared objects, 25
  programs, a dependency file, 6 lists of the pin's tests' files); 4 are
  new, the new source's objects and dependency files
  (`logs/shacmp-ripper-x86-final-move.txt`). By symbol the unit's sources
  have the same instructions in 20,363 functions at `-O0 -D__LINE__=0` and
  in 2,089 as shipped but for `__LINE__`, none gone and none new, the six
  among them in the new source's object
  (`logs/objcmp-ripper-x86-final-move-o0.txt`, `-l0.txt`); the objects of
  `PipelineApp.cpp`, `configurator.cpp` and `deepstream_app.cpp` are the
  same bytes; no weak function's size differs; and the two linked
  `hstream-cli` have the same instructions in each of their 11,742
  functions, the same data objects and the same imported and exported
  symbols, one symbol more, the new source's name, and 16 bytes less of
  padding in `.text` (`tools/symcmp.py`,
  `logs/symcmp-ripper-x86-final-move-l0.txt`). The RTX 4090's host's own two
  builds, which the holds launched, compare the same way, and the new object
  is the last input of its library's group on the link line, every other
  input where it was (`logs/objcmp-monster-move-shipped.txt`,
  `logs/objcmp-monster-move-o0.txt`, `logs/symcmp-monster-move.txt`,
  `logs/link-monster-move.txt`). Under ROCm 8,771 of 8,781 outputs are the
  same bytes, and the 10 are four marks of the licence check and six lists
  of the pin's tests' files (`logs/shacmp-rocky-rocm-final-move.txt`). The
  same 18 single edits of the six, made where the functions stand now, each
  fail a test ("The sweep").
- *The CUDA suite* (monster): 461 tests at master, 452 pass, 8 are skipped
  and one timed out, `web_preview_signaling_test`; 465 at the merge, 457
  pass, 8 are skipped and none fails; the four more are the unit's. By
  itself `web_preview_signaling_test` passes five times of five at master
  and at the merge; those runs are ripper's
  (`logs/test-ripper-base2-wps.log`, `logs/test-ripper-final-wps.log`). The
  unit's four tests pass ten times each at the merge
  (`logs/test-monster-final-tests10.log`), and at `3f0a80332`, where two of
  them have more cases, on monster and on ripper
  (`logs/test-monster-dev8.log`, `logs/test-ripper-dev7.log`). The target
  kinds at the merge: 1,391 rules, a CUDA build has 1,233 of them and leaves
  out 157 as AMD-only and one by a constraint of its own, with no problem;
  at master 1,384 rules, of which a CUDA build has 1,226
  (`logs/kinds-cuda-ripper-base2.log`, `-final.log`): the seven more are the
  unit's four tests and the three dependency wrappers they name.
- *Nothing for AMD changes* (rocky, `--config=rocm`, the same root, no
  `LD_LIBRARY_PATH`): 8,769 of the 8,781 outputs of `//...` and
  `hstream-cli-streaming` are the same bytes. The twelve that differ are the
  two headers' copies among the model's headers (`deepstream_sinks.h`,
  `deepstream_dsfieldmask.h`), four marks of the licence check and six
  runfiles manifests of the pin's three tests, which name one more file. No
  object, archive, library or program differs. The 1,654 compile command
  lines are identical. The ROCm test set: 461 tests at master and 465 at the
  merge, 384 pass at both and none fails; the four more are the unit's,
  which a ROCm build leaves out, so 81 are skipped where 77 were. The target
  kinds at the merge: 1,391 rules, a ROCm build has 1,062 of them and leaves
  out 329 as NVIDIA-only, with no problem; at master 1,384 rules, of which a
  ROCm build has the 1,062 and leaves out 322
  (`logs/kinds-rocm-rocky-base2.log`, `-final.log`): it leaves out the seven
  more.
- *The reference run* (RTX 4090, `scripts/reference_run.py`, master and the
  unit's head `0a05d4298` launched in turn, the device's other programs read
  at both ends of each run, a pair set aside where another program held 300
  MiB or more at one of its four readings): in the standard profile, three
  clean pairs of master and the head `0a05d4298`
  (`logs/budget-turn-monster-u21-standard/summary.txt`, `pairs.txt`):
  77.249, 77.273 and 77.319 frames a second at master and 77.290, 77.315 and
  77.225 at the head, the head minus master pair by pair +0.05%, +0.05% and
  -0.12%; the application's CPU seconds 42.2, 40.5 and 40.3 against 40.6,
  40.2 and 40.5; 7,347 MiB of the device above the level before in each of
  the six runs; no other program on the device at a reading and a one-minute
  load under 8 at each; the script's `compare`: within the budget. In the
  low-memory profile, three clean pairs
  (`logs/budget-turn-monster-u21-low/summary.txt`, `pairs.txt`): 66.435,
  68.945 and 68.715 frames a second at master and 68.647, 68.509 and 68.452
  at the head, the medians 68.715 and 68.509 (-0.30%), the head minus master
  pair by pair +3.33%, -0.63% and -0.38%, where the first pair's difference
  is master's slow run (66.435) and not a fast one of the head's; CPU
  seconds 42.2, 40.6 and 41.1 against 41.3, 39.9 and 40.9; `compare`: within
  the budget. The device's memory there: four of the six runs peak at the
  same level, 5,007 MiB above the 15 MiB of an idle device (master's first
  and third, the head's third, and the head's second, whose level before was
  144 MiB and which reads 4,876 above it); master's second run reads 779 MiB
  above that level and the head's first 1,565 MiB above it. A peak of that
  size is two and four times a plugin scan's on that device, about 390 MiB;
  no other program is on the device at the start or the end of a run, and a
  run of master has such a peak as a run of the head has.
- *An archive run with sound*, the reference run's command with the Program
  master in the 3840x2160 copy's place and `pipeline.hmaudio.enable=1`, by
  the same rule: made in the review, not by this unit: four pairs of master
  and the merge, the device read by process every second, and no other
  process on it at any second of the eight runs: 77.236, 77.182, 77.221 and
  77.093 frames a second at master and 77.291, 77.266, 77.081 and 77.006 at
  the merge, by pair +0.07%, +0.11%, -0.18% and -0.11%; 7,525 MiB of the
  device above the level before at both; the script's `compare`: within the
  budget. The eight archives are one file: 505,564,176 bytes, 3,597 video
  and 2,812 audio packets, with the same times, sizes and hashes of both
  streams.
- *The sessions* (RTX 4090, the session comparison at its commit
  `bf35f97ef`, master and the merge recorded in turn): `mute` three
  recordings a side and the seven others that need no window twice a side:
  34 recordings of 8 sessions ran to their end and are equal, master's among
  themselves, the merge's among themselves and master's against the merge's
  (`logs/sessions-u21-monster-base.txt`, `-head.txt`, `-both.txt`). The
  whole output of each recording with its numbers taken out
  (`logs/whole-u21-monster.txt`) has three lines that only one side prints,
  each of a kind master's own recordings differ by: a line of GStreamer's,
  `gst_segment_clip: assertion 'segment->format == format' failed`, is in
  one of the merge's three `mute` recordings and in one of master's two
  `archive` recordings; and one of master's two `browser-preview` recordings
  names the two cameras' decoders in the other order in the inspector's
  graph (`avdec_aac0` with `avdec_aac1`, `nvv4l2decoder0` with
  `nvv4l2decoder1`), which GStreamer numbers as they are made. The bounded
  sessions deliver 300 pairs in each recording at both sides, and renders
  equal launches in each (`logs/raw-u21-monster.txt`). `desktop-play`, the
  ninth session, takes a window: recorded on an X display of the host with
  no user's desktop session, twice a side in turn, master against the head
  `0a05d4298`, its 4 recordings ran to their end and are equal, master's
  among themselves, the head's among themselves and master's against the
  head's; the whole output of each has the same 150 distinct lines, and no
  line is printed at one side alone (`logs/sessions-u21w-monster-base.txt`,
  `-head.txt`, `-both.txt`, `logs/whole-u21w-monster.txt`).
- *The graph, for each kind of sink* (RTX 4090): the application's own dumps
  of its graph (`GST_DEBUG_DUMP_DOT_DIR`), each case with sound and without,
  master beside the merge. Thirteen cases (the discard sink; a render sink
  without a window; the Program master; the 3840x2160 and the mobile copies;
  the three together; the stitched archive; the four archives; a render sink
  beside the master; the browser's private session; a WebRTC sink; an RTSP
  sink; an RTMP sink), 26 launches a side
  (`logs/graphs-diff-u21-monster.txt`, `logs/graphs-audio-u21-monster.txt`).
  The graph as built, which is the application's first dump, is the same
  text at master and at the merge in the 26, with addresses and the launch's
  own directory taken out. With sound it holds the audio bin and its
  elements, the same ones in the same order at both: 7 for the discard sink,
  8 for one archive, 14 for the three and 17 for the four, 10 for a render
  sink and 13 for one beside the master, 11 for the browser's session, for a
  WebRTC sink and for an RTSP sink, 8 for an RTMP sink; without sound it
  holds none. The exit statuses and the numbers of dumps are the same at
  both: 0 and three dumps in 22 launches; the two of a render sink with
  sound end at both where the pipeline is set to PAUSED, after one dump
  (these launches name no sound device), and the two of the RTMP sink end at
  both for want of a server. Given the session tool's silent sound device,
  in the hold with the display, a render sink with sound and one beside the
  master run to their end at master and at the head `0a05d4298`: status 0
  and three dumps in the four launches, and the graph as built is the same
  text at both (`logs/paced-graphs-u21-monster.txt`). The later dumps are of
  a graph that runs: of the 48, 17 are equal as sets of lines and 31 differ
  in values a run draws for itself: an RTP payloader's first timestamp and
  sequence number (the audio branches' two payloaders among them), which
  camera's decoders GStreamer numbered first, and whether a camera's
  converter had its memory type by the time of the dump. One launch a side
  was made, so these are not told apart from a difference at the merge by
  two runs of master: the graph as built is what is compared as text. In the
  two launches that end at PAUSED the failure's message names its line:
  `<createMainLoop:3297>` at master, `<createMainLoop:3279>` at the merge.
- *The archives* (RTX 4090): one archive of each kind with sound, master
  twice and the merge once, five seconds of video. The Program master, the
  3840x2160 copy, the mobile copy, the stitched archive, the master in an
  MP4 of its own for its edit list, and the master from the recording's
  start (`logs/archives-cmp-u21-monster.txt`; the launches' accounts under
  `archives/u21-monster`). The 18 launches end with 0. A file's account is
  the streams, the counts of frames and packets, the first timestamps, the
  packets' times and sizes by hash, each stream's data by hash and the edit
  lists: 44 lines, 45 for the MP4. For each of the six kinds the account is
  the same in the three launches: no line moves between master's two
  launches and none differs at the merge. Each of the 18 files has 300 video
  packets and 234 audio packets, and the 40 names a launch leaves under its
  directories are the same in the three.
- *What no session does*, one launch a side (RTX 4090): eleven kinds of
  launch, three seconds of video each (`logs/probes-cmp-u21-monster.txt`;
  each launch's output, exit status and what it left under
  `probes/u21-monster`). The exit status is the same at master and at the
  merge in each of the eleven, and so are the names of the files left. *0 at
  both*, in seven: `pipeline.hmaudio0` with a file of its own into the
  discard sink; sound asked for a sink that is not enabled; the mute command
  sent before the pipeline plays, in a run without a local monitor (both
  answer `runtime command failed: no local render-audio branch is active`)
  and in one with it (both answer `HSTREAM_RENDER_AUDIO muted=1
  branches=1`); the model pause's test hook; sound from the default input
  device; and the SDK's latency measurement switched on, where the probe on
  the first sink's input pad prints 180 batches at both. *13 at both*, in
  three: a sink that cannot be made, with the same 42 lines but for the
  numbers in them (the failure's messages name their lines:
  `<create_processing_instance:1420>`, `<create_pipeline:2386>` and
  `<createPipelines:2004>` at master read `:1421`, `:2362` and `:1986` at
  the merge); and the two launches of a file's own sound into the Program
  master, from the recording's start and from one minute in, which end at
  both with "Pipeline EOS finalization timed out; encoded output may be
  incomplete". The file each of those leaves holds a length of sound of its
  own, far beyond its three seconds of video: launched again
  (`tools/probes_runs22.py`, `logs/probes-runs-u21-monster.txt`; the head's
  later launches are of `0a05d4298`'s program), from the start 1,262, 1,795
  and 5,123 audio packets in master's three launches and 2,181 and 3,406 in
  the head's two; from one minute in 3,618 and 10,984 at master, 3,874 and
  12,392 at the head. The video is the same 180 packets in the launches
  whose packets were kept, and each shorter file is the beginning of each
  longer one, packet for packet (times, size, hash). Master's own launches
  differ by more than master's from the head's: nothing differs at the head.
  In the review four more launches from one minute in showed the same. *3 at
  both*, in one: normal-speed playback with sound under a render sink
  without a window is refused before a pipeline is made ("--render-realtime
  cannot be combined with --headless-render-video"). It ran nothing of
  pacing's set-up; the launches in a window did ("Normal-speed playback with
  sound", below). The lines that one side alone printed in the first
  launches are each a launch's own, by the later launches (the same log):
  the performance timer's line reads `**PERF:  0.00 (0.00)` with nothing
  after it in one of master's two launches of each of three kinds (the
  file's sound into the discard sink, the input device, the latency
  measurement), and a rate with the run's progress in master's other launch
  and in the head's two; GStreamer's `gst_segment_clip: assertion
  'segment->format == format' failed` is in one of master's three launches
  of a file's sound from the start and in one of the head's two; and with
  the monitor the SDK's converter prints its two lines about its caps twice
  in two of master's three launches, and three times in the third and in the
  head's two. How these launches are kept from the host's sound: each is
  given the session tool's silent sound configuration. `ALSA_CONFIG_PATH`
  names its `silent-sound.conf`, in which ALSA's null device is the default
  for playing and for recording and no system configuration is included, so
  the host's sound configuration, a sound server's part of it too, is not
  read by the application's sound sink or source. One launch at the head
  under a trace of its `connect` calls (the mute command under a render sink
  with the monitor; `probes/u21-monster/head/mute-early-t1/connect.txt`)
  makes two in all, neither to a sound server nor to a message bus, and both
  to a name that is not there; and the real-time kit daemon's journal on
  that host has no line in the windows of the holds whose launches were
  given this configuration (`logs/rtkit-holds-u21-monster.txt`). The null
  device keeps no time: what a device that keeps time would pace is in no
  launch.
- *Normal-speed playback with sound*, in a window and without one (RTX 4090,
  an X display of the host with no user's desktop session): three seconds
  from one minute in, the silent sound device, master, the head `0a05d4298`,
  master, three ways (`tools/gpu-window22.sh`;
  `logs/paced-cmp-u21-monster.txt`, `logs/paced-graphs-u21-monster.txt`;
  each launch's output and dumps under `probes/u21-monster`). The nine
  launches end with 0. The pacing owner's own log
  (`GST_DEBUG=paced-playback:6`) records 180 pictures' intervals at the
  sinks' tee and admits sound 142 times in each of the nine, and is asked
  for a time 507, 507 and 506 times in the application's own window
  (`--enable-sinks=RENDER --render-realtime`), 677, 675 and 676 in a
  browser's private session with no window (`--enable-sinks=WEBRTC
  --web-preview-run-id`), and 687, 686 and 687 in the desktop's preview (a
  window of this unit's own, never mapped, given to the application as its
  Program channel). What the set-up does to the graph is read from the
  application's dumps: the first is the graph as built, before the set-up,
  and the last the graph that plays. Between the two the same properties
  change, to the same values, in the three launches of each way. In the
  application's own window: the render sink's processing deadline, 15 ms to
  0 (the attach of a synchronized sink); its branch's queue to 2 buffers
  with no limit of bytes or time (the branch queue's read); the device
  sink's deadline, its buffer time, 16,683, and its latency time, 4,170,
  with a queue new ahead of it (the device sink's attach). In the desktop's
  preview the same marks, on the render terminator. In the browser's
  session: `playback_clock`'s deadline (the clock sink's attach) and a queue
  new ahead of the audio encoder (the transport's attach); no queue takes a
  branch's limits there, so the branch queue's read does not run in that way
  (in the review a debugger counted its entries there: none). The graph as
  built is the same text in the three launches of each way, and no line of
  the output, the pacing owner's set aside and numbers taken out, is printed
  by the launches of one side alone. The later dumps differ in what a run
  draws for itself, as under "The graph": which camera's decoders were
  numbered first, a payloader's first timestamp, a sink's offset on the
  playback clock, how full a queue is, what had its caps by the time of the
  dump. The silent device keeps no time, so what a device's clock paces is
  in no launch. The launches end with 0, so what ran is the way that
  succeeds, at master and at the head, with one effect on the graph; no
  launch took a return that ends the set-up early.
- *The manual hardware tests on the unit's path* (RTX 4090, at master and at
  the merge): `uri_multiple_pipeline_test`, which runs the audio builder on
  real sources, `uri_multiple_mux_inputs_test`,
  `uri_playlist_frame_limit_test`, `program_4k_archive_gpu_test` and
  `program_h264_archive_gpu_test` pass at both
  (`logs/test-monster-manual-uri-base.log`, `-head.log`,
  `logs/test-monster-manual-encoder-base.log`, `-head.log`).
  `pipeline_stitching_calibration_lifecycle_test`, which goes through the
  model pause and the recreation after a calibration, and `clip_length_test`
  pass at both as well (`logs/test-monster-manual-life-base.log`,
  `-head.log`, `logs/test-monster-clip-base.log`, `-head.log`).
- *The Jetson* (natively, `--config=jetson-qt`): master from nothing with no
  cache and the merge on top of it in the same root: 9,198 of master's 9,307
  outputs are the same bytes; of the 109 that differ 32 are objects, each of
  one of the unit's sources, and 30 are the merge's alone
  (`logs/shacmp-sources-stubby-jetson-qt-base2-final.txt`). By symbol at
  `-O0 -D__LINE__=0`, 20,341 functions are the same instructions, the same
  ten differ and the new and the gone are the ones of x86-64
  (`logs/objcmp-stubby-jetson-qt-whole.txt`); optimised with `__LINE__`
  fixed at 0, 26 differ: 9 that hold edited code, the same moved one, 536
  bytes and 668, 9 inline functions of headers and 7 unedited functions of
  the application (`logs/optimised-stubby-jetson-qt-whole-l0.txt`). The
  1,972 compile command lines both have are identical
  (`logs/cmdcmp-stubby-jetson-qt-base2-final.txt`). The unit's four tests
  pass natively at the merge and at `3f0a80332`, three times each there
  (`logs/test-stubby-final-tests.log`, `logs/test-stubby-tests3.log`). On
  the board's GPU three of the nine sessions were recorded, `archive`,
  `bounded-run` and `keys`, three recordings a side in turn: 18 recordings
  of 3 sessions ran to their end and are equal
  (`logs/sessions-j1-stubby-both.txt`). The six others were not recorded
  there: `mute`, `seek` and `desktop-play` take a render sink, which no
  launch is given on that board; `source-error`, `browser-preview` and
  `browser-seek` were not made there. The whole output of the 18 has one
  line that only one side prints, the board's decoder's
  `VideoErrorInfo_OutputBufferUnavailable`, in one of the merge's three
  `keys` recordings; 3 of the 23 `keys` recordings other units made at their
  bases on the board have it (`logs/jetson-decoder-line.txt`). The Program
  master with sound, master twice and the merge once: the three launches end
  with 0 and the 46 lines of the account are the same in the three: 300
  video and 234 audio packets, their times and sizes by hash and each
  stream's data by hash (`logs/archives-cmp-j1r-stubby.txt`; the board's own
  ffprobe reads nothing of the files, so the account is made on rocky from
  copies). No frame rate was measured on the board for this unit. As shipped
  there but for `__LINE__`, 26 functions differ between master's objects and
  the merge's, in the classes above: 9 that hold edited code
  (`create_pipeline`, `destroy_pipeline`, `create_processing_instance`,
  `configure_paced_local_playback`, `seek_runtime_sources`,
  `recreate_pipeline_impl`, `set_render_audio_muted_runtime`,
  `Configurator::post_config_pipeline`, and `createMainLoop`, which holds
  `pause_pipeline_for_model_initialization`); the moved
  `create_audio_branch_queue`; 9 inline functions of headers (the destructor
  of `YAML::detail::iterator_value` twice,
  `YAML::detail::node::mark_defined`, the destructor of a status that holds
  a game's owner twice, a method of a tree keyed by a string, `vic_refusal`,
  `is_preview_overlay_command` and
  `configure_rink_mask_preparation_pipeline`); and 7 unedited functions of
  the application (`inspect_element_properties_runtime`, `perf_cb`,
  `archive_cleanup_target_has_pending_transaction`,
  `scaled_render_sink_dimensions`, `Configurator::log_enabled_bins`,
  `Configurator::recording_configuration`,
  `Configurator::configure_source_bit_depth`). For the weak ones whose size
  differs the linked `hstream-cli` keeps, at both sides, `configurator.o`'s
  copy of `vic_refusal` (2,496 then 2,500) and `PipelineApp.o`'s of
  `is_preview_overlay_command` (1,124 then 1,060) and of `iterator_value`'s
  destructors (its unchanged 160); of `mark_defined` it keeps a copy of
  1,380 bytes at both, which at the merge is `configurator.o`'s
  (`logs/weak-stubby-jetson-qt-l0.txt`). None runs for a frame. By their
  callers in the source (`logs/unedited-callers-jetson.txt`):
  `createMainLoop` runs once a stage; seven run where a launch is
  configured; `inspect_element_properties_runtime` and
  `is_preview_overlay_command` at a command; `perf_cb` from the performance
  timer, once an interval. For the 26, by the objects (`tools/reach21.py`,
  `logs/reach-stubby-jetson-qt-final-l0.txt`): the six optimised objects
  have 15 functions that run for a buffer, the pad probes and the callbacks
  for a batch and for completed output, and by the calls these objects make
  by name they reach 19 functions, themselves among them; none of the 26 is
  one of the 19. The RTX 4090's reference run in both profiles is the
  performance measure, and one series for units 15 to 21 together is made on
  the board once they are on master.
- *Nothing of the new calls runs for a frame.* The six functions of the
  sinks are called where an instance is made (`create_demux_pipeline`,
  `create_processing_instance`, `create_pipeline`), where pacing is set up,
  in the model pause's test hook, where a replacement graph is given its
  windows, and at teardown; the four of the audio bin at a mute command,
  where pacing is set up, at a seek and at the launch's start. The builders
  run when an instance is made and their pad callbacks once for a pad. The
  probe that `create_pipeline` puts on the first sink's input pad runs for
  each buffer, as it did: it is the function it was, on the pad the search
  answers, which is the pad the loop found.

**Master, taken three times.** The first merge, `f08d3f57a`, takes master
`2e66a00b8` and is the gates' pair with it: what "Measure" gives without
another commit named. After the review the branch took master twice more,
each time by a merge made in a scratch clone and measured without the GPU.
The second, `c51ae2ca2`, takes master `8de67d9e5`, ten pull requests later:
https://github.com/cjolivier01/HockeyMONStream/pull/750,
https://github.com/cjolivier01/HockeyMONStream/pull/729,
https://github.com/cjolivier01/HockeyMONStream/pull/747 (unit 14),
https://github.com/cjolivier01/HockeyMONStream/pull/744,
https://github.com/cjolivier01/HockeyMONStream/pull/745,
https://github.com/cjolivier01/HockeyMONStream/pull/752,
https://github.com/cjolivier01/HockeyMONStream/pull/722 (unit 8),
https://github.com/cjolivier01/HockeyMONStream/pull/748,
https://github.com/cjolivier01/HockeyMONStream/pull/751 (unit 15) and
https://github.com/cjolivier01/HockeyMONStream/pull/753 (unit 18). The
third, `94c4e2abb`, takes master `274905fca`, one more
(https://github.com/cjolivier01/HockeyMONStream/pull/759, not of this plan:
a console library with its test, two lines first in `main` of
`PipelineApp.cpp`, a string in each of two other sources).

- *The second merge's tree.* git left three paths in conflict, and each is
  resolved by a rule, with both sides' lines whole
  (`tools/second-merge25.sh`, `tools/merge_resolve25.py`;
  `logs/second-merge-merge2.txt`). `AGENTS.md`, in two neighbouring
  paragraphs: master's change of the `WebPreviewTarget.*` paragraph stands,
  and the `PipelineApp.cpp` paragraph below it, which both sides changed in
  other sentences, is merged sentence by sentence (23 sentences where the
  merge base has 21). `src/apps/hstream-cli/BUILD.bazel`, where both sides
  put a test's rule in at one place: master's `render_window_sink_test`
  stands first and the unit's `pipeline_render_audio_mute_test` after it,
  each whole. `docs/gpu-backend-provenance.md`, a script's output: master's
  file in the merge, made again by its script in the documents' commit.
  Outside those hunks the three files are git's own merge, and the merge's
  tree differs from `git merge-tree`'s in those three paths and in no other.
  Two functions are edited on both sides, in other lines: `create_pipeline`,
  where master asks the factory table twice and the sources at five places,
  and where the unit's call of the audio builder hands `&multi_src_bin` (the
  place that [unit 18](#unit-18-sources-flags-counts-and-elements) left to
  this unit); and `Configurator::post_config_pipeline`, where master asks
  the sources in six hunks beside the unit's three calls of
  `hmaudio_bin_seek_to_start`.
- *Master against the second merge, by hash* (ripper, one root, no cache;
  `logs/shacmp-ripper-x86-master2-merge2.txt`,
  `logs/shacmp-sources-ripper-x86-master2-merge2.txt`): 9,419 of master's
  9,536 outputs are the same bytes at the merge. Of the 117 that differ 32
  are objects, each of one of the four edited sources that master has or of
  the hardware test whose calls the unit changes, and no object of another
  source differs, `deepstream_sink_bin.cpp`'s among the same; 12 are
  dependency files, three of them of tests whose objects are the same bytes;
  the rest holds those objects or names the unit's files: 4 archives, 4
  shared objects, 55 programs, 4 copies of the two headers and 6 lists of
  the pin's tests' files. 34 are the merge's alone: the two new sources'
  objects, the four tests with their files, and `configurator.cpp` compiled
  for one of them. One rule does not build, at both, and it is manual
  (`configurator_scoreboard_uri_test`, as at the first merge): every rule of
  `//...` builds. The compile command lines are 1,996 at master and 2,010 at
  the merge, and the 1,996 both have are identical
  (`logs/cmdcmp-ripper-cuda-master2-merge2.txt`).
- *By symbol at `-O0 -D__LINE__=0`*
  (`logs/objcmp-ripper-x86-master2-merge2-o0.txt`; `tools/objlists44.py`,
  `logs/objlists-ripper-x86-final-merge2-o0.txt`): 20,296 of master's 20,307
  functions are the same instructions, and the three lists are the first
  merge's, name for name: the same ten differ, the builder's old signature
  is gone, the same eleven are new. Each of the ten differs by as many bytes
  as at the first merge. `create_pipeline` is 9,179 bytes at master and
  8,898 at the merge, where it was 9,127 and 8,846: master's own change of
  it, 52 bytes, is on both sides. `Configurator::post_config_pipeline` is
  3,078 and 2,935, where it was 3,025 and 2,882: master's own, 53.
- *Optimised*, as shipped but for `__LINE__`
  (`logs/objcmp-ripper-x86-master2-merge2-l0.txt`): 36 functions differ,
  where 38 did at the first merge. 13 hold edited code: `create_pipeline`
  12,410 and 12,313, `destroy_pipeline` 1,406 and 1,441 with its cold part
  72 and 72, `create_processing_instance` 2,178 and 2,174,
  `configure_paced_local_playback` 2,787 and 1,854 with its cold part 130
  and 106, `createMainLoop` 8,251 and 8,219, `seek_runtime_sources` 4,756
  and 4,722 with its cold part 405 and 411, `recreate_pipeline_impl` 6,620
  and 6,629, `set_render_audio_muted_runtime` 1,791 and 294, and
  `Configurator::post_config_pipeline` 1,668 and 1,646 with its cold part
  178 and 174. One is the moved `create_audio_branch_queue`, 473 and 658. 8
  are inline functions of headers: the two destructors of
  `YAML::detail::iterator_value` (in `configurator.o` 282 and 285), the two
  of a status that holds an asset's specification (205 and 211), the two of
  a status that holds a game's owner (215 and 219),
  `configure_rink_mask_preparation_pipeline` (1,089 and 1,116) and a method
  of `std::mersenne_twister_engine` (363 and 363). 14 are of unedited
  functions of `PipelineApp.cpp` and `configurator.cpp`:
  `inspect_pipeline_graph_runtime` (8,186 and 8,202),
  `inspect_element_properties_runtime` with its cold part (2,977 and 3,107;
  234 and 166), `retire_archive_recovery_guards` with its cold part (2,424
  and 2,360; 204 and 204), `durably_publish_archive_cleanup_fallback` (1,571
  and 1,603), `enabled_source_video_paths` (3,491 and 3,549),
  `Configurator::log_enabled_bins` with its cold part (1,613 and 1,581; 130
  and 122), `Configurator::recording_configuration` (837 and 833), a lambda
  of `Configurator::configure_program_watch` with its cold part (1,729 and
  1,708; 190 and 184) and the two destructors of a record local to
  `Configurator::map_stitch_max_output_width` (256 and 256). None of the 36
  runs for a buffer or is called by a function that does: the seven objects
  have the same 15 functions that run for a buffer, which reach 19 by name
  (`logs/reach-ripper-x86-merge2-l0.txt`). `create_pipeline` is 12,410 bytes
  at master and 12,313 at the merge; at the first merge it was 12,406 and
  12,425, so master's own change of it is 4 bytes, and on this master the
  unit's change leaves the function 97 bytes smaller where alone it left it
  19 larger: the optimiser's layout, in a function that runs once where a
  pipeline is made. `Configurator::post_config_pipeline` is 1,668 and 1,646;
  it was 1,824 and 1,810, and master's own change of it is 156 bytes. In the
  linked `hstream-cli` 11,770 functions are the same instructions and the 50
  names that differ are each in the objects' three lists; the 1,015 data
  objects and the imported and exported symbols are the same
  (`logs/symcmp-ripper-x86-master2-merge2-l0.txt`, `tools/linked44.py`). For
  the weak functions whose size differs the program keeps `PipelineApp.o`'s
  copy at both sides (`logs/weak-ripper-x86-master2-merge2-l0.txt`).
- *The tests in the merged tree* (ripper, each run inside the container
  without a GPU, with a `/tmp` of its own): the unit's four tests pass ten
  times of ten each (`logs/test-ripper-merge2-contained.log`). Once each,
  the tests of the units cut ahead that master brought:
  [unit 15](#unit-15-the-factory-table)'s six that need no device,
  [unit 18](#unit-18-sources-flags-counts-and-elements)'s three and
  [unit 14](#unit-14-the-browser-session)'s three pass
  (`logs/test-ripper-merge2-unit15.log`, `-unit18.log`, `-unit14.log`), and
  so do the three other tests master added, `session_comparison_test`,
  `web_preview_target_resume_test` and `runtime_worker_storage_test`
  (`logs/test-ripper-merge2-others.log`; that run also names eight tests of
  the pinned `hm-cupano` repository, which the suite of GPU tests names and
  the list's query took in: they need a device, were started without one and
  fail there, and nothing is claimed of them). Unit 15's seventh,
  `factory_table_launch_test`, starts the application on the device: it
  passes once on the RTX 4090, under the device's lock
  (`logs/test-monster-merge2-launch.log`).
- *Kinds, and ROCm.* A CUDA build has 1,253 of the merge's 1,411 rules and
  leaves out 157 as AMD-only and one by a constraint of its own; a ROCm
  build has 1,068 and leaves out 343 as NVIDIA-only; no problem in either
  (`logs/kinds-cuda-ripper-merge2.log`, `logs/kinds-rocm-rocky-merge2.log`).
  Under ROCm, master against the merge in one root: 8,807 of 8,819 outputs
  are the same bytes, and the twelve are the two headers' copies, four marks
  of the licence check and six lists of the pin's tests' files; no rule
  fails to build at either; the 1,658 compile command lines are identical
  (`logs/shacmp-rocky-rocm-master2-merge2.txt`,
  `logs/cmdcmp-rocky-rocm-master2-merge2.txt`). The ROCm test set has 474
  tests at master and 478 at the merge; 387 pass at both and none fails; the
  four more are the unit's, which a ROCm build leaves out
  (`logs/suite-ids-rocky-master2-merge2.txt`).
- *The CUDA suite was not run at the second merge.* What stands for it is
  above: the ROCm test set at master and at the merge, the unit's tests ten
  times, the earlier units' tests once, and every rule of `//...` building
  in both configurations. The first merge's suite is under "Measure".
- *The third merge* (`94c4e2abb`): git merged it by itself, and its tree is
  `git merge-tree`'s (`logs/second-merge-merge3.txt`). Master against it in
  one root by hash (ripper; `logs/shacmp-ripper-x86-master3-merge3.txt`):
  9,419 of master's 9,536 outputs are the same bytes, 117 differ and 34 are
  the merge's alone, the paths of the second merge's pair; no object of
  another source differs, and the one rule that does not build is the same
  manual one at both. By symbol at `-O0 -D__LINE__=0`, master against the
  merge, the three lists are the second merge's, name for name and size for
  size (`logs/objcmp-ripper-x86-master3-merge3-o0.txt`,
  `logs/objlists-ripper-x86-merge2-merge3-o0.txt`). Optimised, the second
  merge's objects against the third's
  (`logs/objcmp-ripper-x86-merge2-merge3-l0.txt`): 2,083 of 2,095 functions
  are the same instructions; the 12 that differ are `main` with its cold
  part, where master's two lines are, and ten functions of `PipelineApp.cpp`
  beside it; none is one of the 15 functions that run for a buffer or of the
  19 those reach (`logs/reach-ripper-x86-merge2-merge3-l0.txt`). In the
  merged tree, each inside the container, the unit's four tests pass once,
  and so do the 15 others that passed at the second merge and the two that
  master's change extends, `runtime_console_test` and
  `calibration_failure_test` (`logs/test-ripper-merge3-own.log`,
  `logs/test-ripper-merge3-ahead.log`). The kinds are the second merge's: of
  1,411 rules a CUDA build has 1,253 and a ROCm build 1,068, with no problem
  (`logs/kinds-cuda-ripper-merge3.log`, `logs/kinds-rocm-rocky-merge3.log`).
  Under ROCm, master against the merge: 8,807 of 8,819 outputs are the same
  bytes, the same twelve differ, and no rule fails to build
  (`logs/shacmp-rocky-rocm-master3-merge3.txt`); the ROCm test set, run once
  at the merge, has the second merge's 478 tests with the same result for
  each, 387 passing (`logs/suite-ids-rocky-merge2-merge3.txt`). No test that
  starts the application on the device was run at it: the unit has none of
  its own, unit 15's passed at the second merge under the lock, and master's
  change since is two lines of `main` and a console library. The Jetson's
  gate is of the first merge; of a device, the second merge has that one
  test's run and the third nothing.

**What no check holds.** The sweep's 150 mutants that pass every test at
their last run, by the line each edit begins on, in the files as they stand
at the first merge (`f08d3f57a`): the audio builders' source has the same
lines at the head, and the lines of the two application files have moved
with master's later changes. `tools/unheld21.py` of this unit's evidence
holds this list to the sweep's results: each survivor is in one entry, and
each entry's number is the number of survivors on its lines
(`logs/unheld-check.txt`). None is called the same as the code but the 22
that have the unedited build's bytes.

*`deepstream_hmaudio_bin.cpp`*

- `:74`, `:78`, 2 mutants: the caps a failed link's message names for its
  two elements, as text. The test keeps of them whether there were any: the
  text is GStreamer's and changes with its version, and where the caps are
  not asked for, GStreamer writes `NULL` for them, which reads as caps. It
  would take a link that fails between two elements whose caps are the
  test's own on both sides.
- `:87-:97`, 10 mutants: the release of those caps and of their texts after
  the message, left out, and the release of a text made whether there is one
  or not, which for no text is nothing. It would take a leak checker: a
  count of references does not do it (below).
- `:157-:167`, 10 mutants: the same for the two pads and the two names that
  `link_audio_pad_to_muxer` holds.
- `:173`, `:218-:219`, `:236`, 4 mutants: tests for a sink's configuration
  or a branch's record that is not there. No caller hands one: both are
  members of arrays.
- `:245`, 1 mutant: an id below zero counted among the sinks a configuration
  names. No sink has such an id, so the same sinks are found.
- `:316-:317`, 2 mutants: a branch's queue that cannot be made. The bin's
  own queue is of the same factory and is made first, so a host without the
  factory does not come this far. (The two edits at `:353-:354`, a queue
  that cannot be joined to the tee, fail since the case of a tee that gives
  a branch no pad.)
- `:329-:330`, 2 mutants: a list of fewer than two elements to link. No
  caller has one.
- `:433-:438`, `:502-:507`, `:541-:546`, 15 mutants: three sets of caps made
  from literals: the test for their not being made, its message, its return,
  and their release. It would take an allocator that fails.
- `:527-:539`, 8 mutants: the names and the rate in the caps of the
  browser's audio track. The endpoint keeps them for its offer and no
  element has them: it would take a peer and the offer's text.
- `:611-:614`, 4 mutants: a sink that takes raw sound meeting a branch that
  is encoded. The builder decodes whenever a sink takes raw sound, so the
  test at `:611` is not true for a configuration it is given.
- `:630`, `:634`, 3 mutants: a kind of sink that takes sound and has no
  branch builder. `hmaudio_supports_sink` lets through the kinds that the
  five tests before these lines name, and no other.
- `:653-:664`, 4 mutants: `isAudioPad` asking for a pad's possible caps
  where it has current ones (the same answer), a pad with no caps at all,
  and the caps' release.
- `:680`, `:682`, `:684`, 3 mutants: in the callback for a decoder's audio
  pad that appears when the converter's pad is linked already: the test for
  that pad being linked taken as true (a pad that is not linked has no peer,
  and nothing is done), the test for its peer taken as true (a linked pad
  has one), and the peer's release left out. The three other edits of these
  lines (`:680` and `:682` taken as false, the unlink at `:683` left out)
  fail since the case of a decoder's second audio pad.
- `:689-:699`, 9 mutants: what is said of a decoder's pad that cannot be
  linked. `assert(false)` follows at `:700`: a case there would end a build
  that has assertions, so no case goes there.
- `:702`, `:716`, `:719`, 3 mutants: releases in the two pad callbacks.
- `:780`, `:795`, `:817`, 3 mutants: an operand that the other operand
  implies (`is_src_file` holds wherever the source is a file, and whether to
  decode is asked for a file alone): the same decisions.
- `:785-:786`, 3 mutants: `gst_bin_new` giving no bin.
- `:832`, `:846-:851`, 8 mutants: the branch for a source bin's sound
  without a converter. The bin has a converter whenever its sound is not a
  file's, so the `else` at `:843` does not run.
- `:926`, `:928`, 2 mutants: the walk's value given back after each element
  and after the walk. The next element's value releases the one before it,
  and after the last the value holds nothing.
- `:108-:124`, 11 mutants (same bytes): the two helpers that nothing calls,
  which the compiler leaves out.
- `:195`, 1 mutant (same bytes): the Jetson's name for the render sink,
  which x86-64 does not compile. It would take the Jetson's build: no mutant
  is run there.
- `:200-:201`, 2 mutants (same bytes): `hmaudio_supports_sink` asked without
  a configuration. Its one caller hands the address of an array's member,
  and the optimiser drops the test.
- `:700`, `:754`, `:833`, `:844-:845`, `:855-:856`, 8 mutants (same bytes):
  assertions, which the suite's build compiles out.

*`PipelineApp.cpp`*

- `:706-:756`, 30 mutants: the set-up of normal-speed playback in
  `configure_paced_local_playback`: which instance's sinks pace, the refusal
  of two monitors, the tee's pad, the browser's clock sink, and each
  synchronized branch's sink and queue. The function is in an unnamed
  namespace and is called where a pipeline has been made, so no test without
  a pipeline reaches it. Normal-speed playback with sound runs the lines of
  the way that succeeds, in a window and in a browser's session, at master
  and at the head, with one effect on the graph ("Normal-speed playback with
  sound"); the returns that end the set-up early run in no launch, and no
  edit of these lines is run against a launch.
- `:10484`, 3 mutants: the seek's reset of the audio bin in
  `seek_runtime_sources`. The sessions with a seek run it at master and at
  the merge (`seek`, `mute`, `browser-seek`); no test seeks a pipeline.

*`deepstream_app.cpp`*

- `:1389-:1400`, 8 mutants: `create_processing_instance`: the sinks' element
  added to the instance and linked, the stitched canvas's pad, the probe at
  the sinks' pad. Every launch runs these lines, and what they build is what
  the graphs compare.
- `:2198`, 2 mutants: what `create_pipeline` does with the audio builder's
  answer. Every launch with sound runs the line with a builder that
  succeeds; no launch has one that fails.
- `:2227-:2230`, 4 mutants: the latency probe put on the first input pad.
  The launch with the SDK's latency measurement on runs them and counts the
  probe's batches, 180 at both sides.
- `:1307-:1314`, `:2100`, `:2148`, 5 mutants: the instance on the demuxer
  and the tiled display's latency probe. No launch runs them: no
  configuration of the repository turns the tiled display on
  (`tiled-display: enable: 0` in its three structural files). They have the
  comparison by symbol at `-O0` alone.
- `:2587`, 2 mutants: the probe taken off the sinks' pad at teardown. Every
  launch runs it and no output shows whether it did: it has the comparison
  by symbol at `-O0` alone.

For the 54 of the two application files it would take an edited application
launched in a pipeline, on a GPU; the sweep's edits were run with no GPU in
reach. What those lines have is what is measured on the unedited code: the
functions' instructions by symbol, and the sessions, the graphs and the
launches as each entry says. In the review the 54 also pass the six other
tests of the repository that compile those two files, and four edits made
there by hand pass the unit's tests as these do (`PipelineApp.cpp:10484`,
`deepstream_app.cpp:1389`, `:2216`, `:2230`).

The list is what the tool's operators make of the lines it was given. It has
no edit of a declaration's initialiser, so none of the read in the model
pause's test hook (`PipelineApp.cpp:774`: the launch with that hook and the
lifecycle test run it), in the recreation after a calibration (`:10265`: the
lifecycle test) or of the browser's sink for its signaling
(`deepstream_app.cpp:2216`: the WebRTC launches of the graphs and the
browser's sessions); none of the headers' declarations or of the build
files, whose effect is in the outputs and the command lines above; and it
moves no statement after its neighbour.

A release that is left out is held by no test, and a count of references
cannot hold it: with a weak reference taken to each element and pad of a
case's pipeline before the pipeline is let go, 2,415 objects of the 93 cases
are still there afterwards, the same ones with the builder as it stood at
the unit's base and as it stands now (`logs/outlived-rocky-gst128.txt`; an
experiment on the test, not committed). The builders keep references as they
stand, the bin's tee's request pads first.

No test starts a pipeline: what the audio branches do with sound, a state
other than the ones the reset asks for, and a device are in the sessions,
the archives and the launches alone. The graphs' text leaves out what is
GStreamer's by version, so a property that a builder sets to the value a new
element already has is in no line.

**Not done here.** No AMD side of either seam:
[unit 26](#unit-26-sinks-and-audio) writes them, and until then no ROCm
target compiles a source that defines one. The 16 sink fields of the preview
and the windows are [unit 17](#unit-17-windows-and-preview-sinks)'s, the
broker's sink was [unit 13](#unit-13-sample-features)'s, the encoder probe
and the 3D sink's name [unit 15](#unit-15-the-factory-table)'s, and which
sinks a seek may run under is
[unit 19](#unit-19-the-seek-the-replacement-of-the-sources-and-admission)'s.
`NvDsHmAudioBin` still has a member that nothing reads (`fakesink_bin`), and
the two helpers that nothing calls (`find_sink_sub_bin`,
`find_enabled_sink_sub_bins`) moved as they were.

### Unit 22: the application links for AMD

Not built. Its row is in [the order](#the-order).

### Unit 23: configuration

Not built. Its row is in [the order](#the-order).

### Unit 24: sources

Not built. Its row is in [the order](#the-order).

### Unit 25: detector, mask, tracker

Not built. Its row is in [the order](#the-order).

### Unit 26: sinks and audio

Not built. Its row is in [the order](#the-order).

### Unit 27: pause and commands

Not built. Its row is in [the order](#the-order).

### Unit 28: preview

Not built. Its row is in [the order](#the-order).

### Unit 29: seek

Not built. Its row is in [the order](#the-order).

### Unit 30: calibration

Not built. Its row is in [the order](#the-order).

### Unit 31: the rest of what the launcher has

Not built. Its row is in [the order](#the-order).

### Unit 32: cutover

Not built. Its row is in [the order](#the-order).

### Unit 33: the AMD package

Not built. Its row is in [the order](#the-order).

### Unit 34: retire the AMD launcher

Not built. Its row is in [the order](#the-order).

## What ships on AMD meanwhile

The ROCm build's `hstream-cli` is the AMD launcher, with its default runner
and the shared graph, until unit 32. `make perf-rocm` and the desktop do not
change.

Work on it that stops:

- The cutover of its default runner to the shared graph, and what was owed
  for it: the streaming list in `amd_program_lifecycle_test`, the managed
  telemetry test on the shared graph, the desktop's cases as that cutover's
  gate.
- First-party structural files for AMD. `configs/amd_streaming_archive.yaml`
  stays as it is until unit 34.
- The configurator's split and a first-party reader of its document. No
  logic moves out of `PipelineApp.cpp` into a library so that a second
  application can call it.
- Closing the launcher's gaps to what the NVIDIA application already has:
  the options it lacks, 17 of the application's 58, the typed tone
  transaction, the five refused rows, the stitched archive in calibration
  playback. A feature that is new to the shared application is another
  matter: the lock-step rule, below.
- New tests that hold an answer only the launcher gives.

Work that continues:

- The elements and owners that become AMD sides: `hminfer`, `hmtracker`,
  `hmfieldmask`, the HIP converter, the VA readers, the bridge, the sink, the
  model cache, the runtime selection. A feature or a fix there serves both
  routes.
- Defects in what ships. The launcher is what AMD users run for 31 units.
- Qualification: the detector's gate, the colour policy, the conformance
  cases, sound devices.
- Desktop work that does not depend on which runner plays.

**The lock-step rule.** `AGENTS.md` asks that a change to processing
behaviour, configuration, metadata, runtime controls or a plugin's
interface comes with its AMD half and a regression for both backends.
Elements, plugins and shared libraries are not touched by this plan and
stay in lock-step as written. A feature that lives in the four files is
different. For 31 units it reaches no AMD user: they run the launcher, and
before unit 22 the application does not build for AMD at all. As written,
the rule would ask for the same feature on the launcher, which is the work
listed above as stopping. The other reading is that until the cutover the
feature's AMD half is its place in the one application: refused there by
name until its seam has an AMD side, then a lifecycle case. The count of 34
units holds only under the second reading, and it is the one taken (choice
8). The runtime half of a change that lives in the application's own
files, `PipelineApp.cpp`, `configurator.cpp`, `deepstream_app.cpp` and the
bin builders, has its AMD half in the one application's units and is not
also built into the AMD launcher. Everything else the change touches is
made for both backends as always: a baseline key, a desktop or browser
control, a command's definition, a shared element, library or plugin. The
34 units and unit 32's gate were sized on December 24, 2026, so a feature
added to those files later is in no unit and in no row unless its pull
request puts it there: it names the seam and the unit that will carry the
AMD half, and adds the feature's row to unit 32's gate. `AGENTS.md` says so
where it states the rule. The exception ends at the cutover, unit 32.

Features added to those files since, each with its seam, the unit that
carries its AMD half, and its row at unit 32's gate:

| Feature | Seam | Unit | Row at unit 32's gate |
| --- | --- | --- | --- |
| The scoreboard timeline (`rink.scoreboard.readings.record`, `docs/scoreboard-readings.md`) | The application takes the play cropper's `hstream-scoreboard-reading` messages in the bus's synchronous handler (`deepstream_app.cpp`), keeps them, writes one file when the run ends well and registers it for publication (`PipelineApp.cpp`); the configurator names the directory. The cropper's message, the file's format and the publication's `scoreboard` kind are shared and built for both | 26, with publication | A managed run with the key set publishes `<game-id>_scoreboard-N.jsonl` under its archives' number, holding the readings its `HSTREAM_SCOREBOARD_READING` records show |
| The look-ahead camera (`rink.camera.look_ahead.enabled`, `docs/look-ahead-camera.md`) | The application asks the shared `ResolveLookAheadLaunch` whether the run plans, makes the plan once it has opened the recording the run replays, and tells the play tracker that the run plans (`PipelineApp.cpp`, `configureInstances`). The launch check, the planner, the reader's plan, the planned-camera metadata, the replacement tracking element and the play tracker's use of it are shared and built for both | 31, with telemetry and rink framing | A Program run that replays a recording's tracks with the key set prints `HSTREAM_LOOK_AHEAD_CAMERA status=planned`, and the `program` frames it records are, to a hundredth of a pixel, the ones `look_ahead_camera_plan` gives for that recording, where the run has the bundled baseline's look-ahead settings, which are the ones the tool plans with |

No AMD package ships from the launcher before unit 33 (choice 9). Nothing
in the plan needs one.

At unit 34 the launcher's tests go with it, with one exception. The Python
lifecycle harness, 4,071 lines, drives a CLI by its records, so it stays.
Its cases run against the one application from unit 24, each as the gate of
the unit that delivers it, and both lists run whole at unit 31. A case that
holds a launcher-only answer is deleted. `docs/amd-gpu.md` loses its sections on the
two runners and keeps their hardware results. `AGENTS.md` loses its two
paragraphs on the AMD CLI.

## What it changes for the open list

The 25 entries of "What is still open" in the description of
[https://github.com/cjolivier01/HockeyMONStream/pull/701](https://github.com/cjolivier01/HockeyMONStream/pull/701).
An entry is removed when its work is no longer done by anyone, changed when
the work moves to a unit of this plan or takes another form, and left
otherwise. One application removes 3, changes 11 and leaves 11.

| # | Entry | Effect |
| ---: | --- | --- |
| 1 | The shared graph as the standard ROCm CLI's runner | Removed. The cutover is not made. The default runner keeps its limits until unit 32 |
| 2 | Which structural file the ROCm desktop names | Changed. The application's own file, rebuilt at unit 7, for both backends |
| 3 | Memory on the 8 GiB card | Left. Measured again at units 26 and 32 |
| 4 | Laplacian blending with other than eleven levels | Left. Unit 24 reads where the refusal is |
| 5 | Five refused rows | Changed. Single-panorama playback and a run with a stage off are the application's and come with units 24 to 26. The other three are AMD sides' work |
| 6 | Tests that hold the default runner's answers | Removed |
| 7 | Desktop cases on the shared graph | Changed. They are part of unit 32's gate, against the one application |
| 8 | The AMD package and the installed comparison | Changed. Unit 33, from the one application |
| 9 | Ten NVIDIA options and the typed tone transaction | Changed. The options exist from unit 22, each refused by name until its unit delivers it; the transaction is the application's handler at unit 27 |
| 10 | Shared-graph recordings refused by original-camera replay | Changed. The one application writes the application's launch envelope. Unit 31 says whether the reason for the refusal is gone |
| 11 | `review_sigint` and `review_sigterm` at the cutover gate | Changed. At unit 32's gate |
| 12 | Detector BF16 and INT8 | Left |
| 13 | The experiment task's GPU stages on a ROCm profile | Left |
| 14 | AMD patterns for `CalibrationFailure` | Left |
| 15 | The stitched archive in Stitched calibration playback | Changed. The application's calibration-only graph has its sinks; unit 30 |
| 16 | The cases not run | Left. Run against the one application |
| 17 | A Stop during the playback restart reports a failure | Removed at unit 32: the line is the launcher's. A defect in what ships until then |
| 18 | The two backends begin on neighbouring source frames | Left. Each keeps its own rule, inside its source (choice 7) |
| 19 | Detector qualification | Left |
| 20 | A colour policy | Left |
| 21 | Conformance cases; other configurations through the shared elements | Changed. Other configurations are what the application brings |
| 22 | Milestone 10 | Left |
| 23 | Milestone 11 | Changed. `--encode-job` and with it `hstream-job` come at the cutover. The browser's session and the web adapter's NVIDIA-only libraries stay |
| 24 | Milestone 12 | Changed. The whole launcher is retired, both runners, at unit 34 |
| 25 | Audio on AMD | Left |

## Risks, and what would make this wrong

**Size.** Twelve seams. When the plan was written, 322 places to cut in
four shared files, and 106 calls to 60 functions for AMD sides to answer.
59 tagged files replaced or
rebuilt and 8 untagged ones rebuilt, with 356 lines of residue. 34 units, 11
of them under the application gate. 14,320 lines of AMD launcher retired at
the end, and about 10,700 kept as AMD sides.

- **The process model.** The stereo source is driven by its caller's
  thread, and so is the order of a run: the launcher's loop serves commands,
  waits for room, reads a pair and pushes it, and a pause, a seek and the
  end are steps of that loop. Under the application a pipeline drives: the
  source runs a thread of its own, and a pause, a seek and an end of stream
  arrive as state changes and messages. That is the size of units 24, 27
  and 29. The outputs are closer than that. Each has a thread already,
  takes its pictures from an element in the graph and posts its failure to
  the graph's bus; what unit 26 adds is the end of a stream that waits for
  a file's commit and a pause that reaches the output's own pipeline. The
  behaviours that cost most on AMD sit across exactly this line: the pause
  protocol, the paced picture and its sound, the capture behind a seek.
- **Eleven cuts in shared NVIDIA code.** Their gate is built: the budget,
  the configurator comparison and, since unit 8, the session comparison,
  which holds what the application prints and leaves behind and no picture.
  The largest moves are `configure_source_preview_sinks`, 630 lines, the
  start-up, 354 as unit 11 moved it, and the surgery of the seek, which
  unit 19 moved in nine pieces while the lines around them stay. Eleven is
  a floor.
- **Three AMD code paths for 31 units.** The default runner, the shared
  graph and the one application. The launcher's lifecycle lists and the
  desktop's cases pass against the first two and must pass against the third.
  Twelve AMD test targets under `src/apps/hstream-cli` drive the launcher.
- **The residue is small and sits in one file.** 290 of the 356 lines are in
  `deepstream_dsfieldmask.cpp`, which builds the bins of this repository's
  own elements. The units proceed on the reading that the text is the
  owner's (choice 1). Each unit's list is in its description, where he can
  read it. Since
  [December 25](#december-25-all-the-units-their-merging-and-performance)
  a unit's pull request is merged once its review rounds are complete, and
  the reading stays his to overrule at any unit: a file whose list he does
  not accept is then rewritten. No AMD build compiles
  `deepstream_dsfieldmask.cpp` before unit 22. `PipelineApp.cpp` is not at
  risk: six lines.
- **Where the two applications differ on purpose.** Six places. For a start
  between two frames AMD takes the pair at or after it and NVIDIA the frame
  that holds it. AMD runs a command when its line ends, NVIDIA at the byte.
  AMD takes a fraction of a second as a time limit, NVIDIA whole seconds.
  AMD keeps FP32 where NVIDIA's low-memory profile picks FP16. AMD's cleans
  start no runtime. AMD seeks in any run that writes nothing, NVIDIA only
  when every sink renders. Each is kept behind its seam (choice 7), which
  costs five places in cut units. Making one the same would change what
  ships on one backend, and is a change of its own, later. The launcher's
  five other answers at a seek are not differences on purpose and are not
  kept: they change on AMD at the cutover, and unit 29 lists them.
- **The model is NVIDIA's shape.** `NvDsSinkEncoderConfig` holds NVENC's
  bitrate units and keyframe properties, `NvDsGieConfig` an `nvinfer` file,
  `NvDsTrackerConfig` a low-level library. The AMD sides translate 181
  members of five structs. NVENC and VA disagree, and the design already
  lists where.
- **Plugins.** The NVIDIA CLI stages its plugins from
  `//src/gst-plugins:hstream_runtime_plugins` and refuses to start in a
  Bazel tree without six of them. The AMD launcher links its elements in,
  and the desktop stages none for it (`HStreamWindow.cpp:5034`). Unit 11
  puts that behind the start-up call, and the package follows.
- **The desktop, the job exporter and the web.** The desktop starts its
  build's CLI and reads its records; it has 10 branches by backend and its
  test 17. `hstream-job` exports `--encode-job`, which only the application
  takes. HockeyMONWeb's supervisor reads the same records. A record the
  launcher prints and the application does not, or the reverse, shows there.
- **The Jetson.** Its SDK was 9.1.1 when this was written and has been
  9.2.0, the pin's version, since December 2, 2026. The replaced text is the
  same in both. A rebuilt file's base is 9.2's, and its content is what the
  Jetson compiles today.

What would make the route wrong: an AMD source that cannot hold the
frame-rate floor or the 8 GiB card once it follows a pipeline; a cut whose
NVIDIA cost the budget does not cover; places the search did not see that
come to many more cuts than eleven; or a unit whose residue the owner does
not accept, in a file the application cannot do without.

## The ten choices, and how they were made

This section held ten things the plan left to the owner. On December 24,
2026 he was shown the ten, with a recommendation beside some of them. He
answered "do what you think should be done", and then "do what you think
should be done wrt 1-10". So the choices below are this plan's own, made on
that word. Nothing more is read into his words. Each choice is his to
overrule, and the first stays in front of him unit by unit.

1. **The residue.** 356 lines in 17 of the files to rebuild, 111 in
   `deepstream_dsfieldmask.h` and 4 lines of
   `configs/ds_hockey_app_config.yaml` came with a file's first commit and
   are in no release. The units proceed on the reading that this text is
   the owner's. The reasons: every commit of the history is under his
   names; 401 of the 471 lines are in the two files that build this
   project's own stitcher, play-tracker, cropper and audio bins, and no
   release has such a file; the rest are a few lines each in files that
   later commits kept changing. What keeps it his decision in fact: each
   unit of the files work, 2 to 7, lists the residue lines of its own files
   in its description, by file and line, and he merges each unit himself.
   Unit 2 has none. A unit whose residue he does not accept is not merged.
   One of those two files, the header, turned out at unit 3 to have been
   written from a sample header: no release has a file with those bins, but
   one has the file it began as. [Unit 3](#unit-3-rebuild-the-models-headers)
   records that and what it did about it, which is no part of this choice.
2. **The 72 lines that an earlier release has and 9.2 does not.** A rebuilt
   file takes 9.2's text for such a line where NVIDIA's object stays equal,
   by the measure units 2 to 6 already use, tried one line at a time or by
   bisection, in both configurations. Where 9.2's text would change the
   object, the line stays as it is and is listed with the unit's residue.
   So does a line for which there is no 9.2 text: one that 9.2 dropped, or
   one that a later commit wrote and that matches an earlier release by
   chance. The 72 are in units 3 to 6. So the rule changes nothing that
   NVIDIA runs. What the files work does change there is the `--version`
   line of choice 4 and the line numbers that sources print in their error
   messages.
3. **The licence of his changes inside a rebuilt file.** The repository's
   default, as `LICENSING.md` states it: GPL-3.0-or-later. A rebuilt file
   is `Apache-2.0 AND GPL-3.0-or-later`.
4. **`--version`.** The version header becomes 9.2's in unit 2, and the
   line reads "deepstream-app version 9.2.0".
5. **`WebRtcSignaling.cpp`.** It loses the tag at unit 5, as
   `deepstream_dsfieldmask.h` does at unit 3 under choice 1. Its first
   commit is `4cab29871`, on master. Unit 5's description lists the lines
   that came with that commit and are in no release: 108 of its 619 code
   lines today. 439 more hold text that commit took from the sink bin, 38
   were written since and 34 are 9.2's text. The residue script learns a
   file created on master, so that the list is printed and not made by
   hand.
6. **The source bin and the sink bin.** Not rebuilt. They stay tagged and
   stay NVIDIA's side of the seam.
7. **The six places where the two applications differ on purpose.** Each is
   kept behind its seam: the port changes nothing that either backend does
   today. Making one of them the same is a change of its own, later, with
   its own reasons. Five of the six are decided in the shared code today,
   so keeping them puts a place into a cut unit. The table is the plan as it
   stood on December 25, 2026; a cut that is built says in its own section
   how it kept its difference, and the table is not brought up to date:

   | Difference | Where it is kept | Unit |
   | --- | --- | --- |
   | A start between two frames: AMD takes the pair at or after it, NVIDIA the frame that holds it | Inside each source's own positioning. No shared line | 24 |
   | A command at its line's end on AMD, at its byte on NVIDIA | The key handler reads a byte and acts on it (`PipelineApp.cpp:5537-5541`, `:9669`). The start-up call says where a command ends | 11 |
   | A time limit as `SECONDS` or `HH:MM:SS`, fractions included, on AMD; as whole seconds on NVIDIA | `--time-limit` is an integer option (`:4199-4205`) held in `time_limit_seconds_`, which 28 lines name. The start-up call says which form the option takes, and the limit travels as a length | 11 |
   | FP32 on AMD where NVIDIA's low-memory profile takes the FP16 detector | The profile's upgrade at `configurator.cpp:4939-4948` asks model preparation | 16 |
   | AMD's cleans start no runtime | The start-up call is given the command line and may finish the launch | 11 |
   | A seek in any run that writes nothing on AMD, only under render sinks on NVIDIA | The test of a sink's type at `PipelineApp.cpp:7666-7674` becomes a call of the sinks seam | 19 |

   For the sixth, the AMD side keeps admitting a seek in any run that
   writes nothing.

   The seek's other answers are not kept. A reading of this plan found
   that the launcher's seek case holds five more answers that the shared
   seek gives otherwise: a place past the run, the words for a run that
   records telemetry, the recording's last pair, how a time limit counts
   across seeks, and a seek queued before the first pair. This choice was
   made the same day, on the same word, and is the plan's own in the same
   way. The five are not purposes: they are two programs that answered a
   question apart, and one application exists to end that. On AMD the seek
   gives the application's answers from unit 29 on. Unit 29's description
   lists each as a change of AMD behaviour at the cutover, for the owner to
   read before he merges it, and the harness's cases change where they hold
   the launcher's own answers.
   [The table of the five](#the-order) is with the order.
8. **The lock-step rule until the cutover.** The second reading. The
   exception covers the runtime half of a change that lives in the
   application's own files: `src/apps/hstream-cli/PipelineApp.cpp`,
   `configurator.cpp` and `deepstream_app.cpp` beside it, and the bin
   builders, `src/apps/apps-common/deepstream_dsfieldmask.cpp` and the
   `deepstream_*_bin.cpp` files there. That half has its AMD half in the
   one application's units and is not also built into the AMD launcher.
   Everything else such a change touches is made for both backends as
   always: a baseline key, a desktop or browser control, a command's
   definition, and any shared element, library or plugin. The pull request
   that makes the change names the seam and the unit of this plan that
   will carry its AMD half, and adds the feature's row to unit 32's gate.
   `AGENTS.md` says all of this where it states the rule, with whose
   choice it is and that it ends at the cutover, unit 32.
9. **An AMD package from the launcher before unit 33.** None. Nothing in
   the plan needs one.
10. **The history.** Done. The annotated tag `history/pre-squash-pull-2` is
    on GitHub at `0e383deeb`, and
    `git fetch origin tag history/pre-squash-pull-2` brings the 1,609
    commits. The release scripts read tags named `v*` only, and the commit
    is not an ancestor of master, so `git describe` on master does not see
    it.

What stays open of the ten: nothing. What stays in front of the owner: the
residue list in the description of each of units 2 to 7, which he reads
when he merges it.

## December 25: all the units, their merging, and performance

On December 25, 2026 the owner gave a direction for the whole plan, in
these words: "ok, do all of the units, one uinit per PR, merge the PR once
review rounds complete. make sure no performance regressions." Nothing is
read into it beyond its three parts:

- Every unit is to be done, one unit per pull request.
- A pull request is merged once its review rounds are complete.
- No unit may make anything slower.

The section above is a record and stays as it was written. Where it has the
owner merge each unit himself, the second part now holds instead: the
residue list of each of units 2 to 7 stays in its description, where he can
read it, and the reading of choice 1 stays his to overrule at any unit.
[The order](#the-order) has the rule by which each unit shows the third.

**The pin stays the commit.** The same day the review of unit 2 found that
upstream has moved the tag the pin names: `refs/tags/v9.2.0` of
`github.com/NVIDIA/DeepStream` is `2a77198174`, a commit of November 5, 2026,
15 commits after the pinned `bbcd9ad3e`. The checkout the pin was made from,
on November 28, still has the tag at the pinned commit, which is why no
comparison had failed. The pin stays the commit `bbcd9ad3e`. That choice is
this plan's own. It is not one of the ten and rests on no word of the
owner's: he was told of it on December 25, 2026, and it is his to overrule.
The reasons are these. A commit does not move. The pin's files, the tables
of this document and every measure so far are of it, and a rebuilt file
keeps this repository's behaviour whichever text its base has, so the base
is bookkeeping. The 73 pinned files and the fourteen that unit 2 replaces are
the same bytes at both commits; six bases differ, which
[Rebuilt on the 9.2 counterpart](#rebuilt-on-the-92-counterpart) names. The
pin's tools hold a checkout to the commit and look at no tag
([unit 1](#unit-1-the-manifest-and-the-tools)).
