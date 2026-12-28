# DeepStream sources for the AMD build

These are files of NVIDIA's DeepStream SDK, copied without changes from
`github.com/NVIDIA/DeepStream` at one commit, the one its tag `v9.2.0` names
in the checkout the pin was made from. NVIDIA publishes them under
Apache-2.0; `LICENSE` is that repository's licence file, and each file keeps
its own notice.
`MANIFEST` names the repository, the commit and every file with its SHA-256.
It can also hold files of the application to the same commit where they
stand; "Files of the application" below says how.

The AMD build compiles them so that plugins written against DeepStream's batch
metadata build for both GPU backends from one source. They contain no GPU
code. NVIDIA builds compile nothing from this directory: they use the
installed SDK, whose libraries are built from the same sources. What they
read here is `MANIFEST`, for the patches their mux and demux get.

| Directory | SDK library | What it is |
| --- | --- | --- |
| `includes/` | | The SDK's public headers that first-party code includes |
| `src/utils/nvdsmeta/` | `libnvds_meta` | Batch metadata: pools, add, remove, copy, lock, the user-metadata type registry |
| `src/gst-utils/gst-nvdsmeta/` | `libnvdsgst_meta` | The `GstMeta` that carries batch metadata, and latency timestamps |
| `src/gst-utils/gstnvdshelper/` | `libnvdsgst_helper` | Stream events, batch queries, messages, the memory-type and interpolation enums |
| `src/utils/nvstreammux/`, `src/gst-plugins/gst-nvmultistream2/` | `libnvdsgst_multistream` | The mux and the demux. This repository builds `hstreamlosslessmux` and `hstreambatchdemux` from them with its own patches, on NVIDIA from the installed SDK's copy and on AMD from this one |

The first three libraries are linked into one shared library,
`//src/libs/dsbase:libhstream_dsbase_9_2_0.so`, because they register types
once per process. Nothing else may link them.

What NVIDIA does not publish is not here: the surface library
(`NvBufSurfaceCreate`, `NvBufSurfTransform` and the rest) and the buffer pool
behind `gst_nvds_buffer_pool_new`. The AMD build gets first-party versions of
the functions it uses.

## The pin is a commit

`MANIFEST` names a commit, `bbcd9ad3eca558a394318f8a6274e180a1f7bd60` of
October 22, 2026, and that commit is the pin. Its `tag` line, `v9.2.0`, is
the tag that named the commit in the checkout the pin was made from, on
November 28, 2026. It names the release, and so the installed SDK that
`--installed` compares with. A tag can be moved, and upstream has moved this
one: `refs/tags/v9.2.0` of `github.com/NVIDIA/DeepStream` is now
`2a77198174b5d815a57c9ebd1bfd89ca7700ccb2`, a commit of November 5, 2026, 15
commits later. When upstream moved it, git does not say.

So a checkout is held to the commit and never to a tag. The manifest names
the commit by its full id, forty hex digits, and every mode refuses a
manifest whose `commit` is anything else: a checkout would read whatever a
tag or a branch of that name points to.
`--compare` and `--upstream`, and `scripts/application_residue.py
--upstream`, read the commit's files wherever the checkout's `v9.2.0`
points and whether or not it has that tag, and refuse a checkout that does
not have the commit. They read the checkout's own objects: its replace refs
and a grafts file are not followed, the variables that name another
repository to git are not handed on, and a git command that fails there
stops the script and is named, with its status and git's own words. Where
the script has more to say of a failure, as that a checkout may lack the
commit, it says that as a guess beside git's words and not in their place.
A git that cannot be started, as where `PATH` has none, stops the script
with the command and why.
A checkout is named by the top of its work
tree: git reads a path from the directory it is started in, so a directory
below the top is refused, and so is a directory that is no checkout. The
commit is an ancestor of the tag as it is now and of `main`, so a clone has
it. Into a checkout that lacks it,

    git fetch origin bbcd9ad3eca558a394318f8a6274e180a1f7bd60

brings it.

Every file pinned here is the same bytes at both commits. 270 paths differ
between the two, and six of them are files that files of the application
are built on:

- `src/apps/common/includes/deepstream_streammux.h`
- `src/apps/common/src/deepstream_streammux.c`
- `src/apps/common/src/deepstream_config_file_parser.c`
- `src/apps/common/src/deepstream_secondary_gie_bin.c`
- `src/apps/sample_apps/deepstream-app/deepstream_app_config_parser.c`
- `src/apps/sample_apps/deepstream-app/deepstream_app_config_parser_yaml.cpp`

A `rebuilt` line records the hash such a file has at the pinned commit. A
file built on one keeps this repository's behaviour whichever text its base
has, so the base is a record. An installed 9.2.0 SDK has one text or the
other, by what it was built from and not by its date. Of the four on the
development hosts, the Jetson's, whose `version` file is of October 16,
2026, and meshy's, of November 30, have the pinned commit's text. Monster's
and ripper's, of October 28, have the text the tag names now, eight days
before that commit was made. Why each was built from the text it has is not
known here.

## Keeping it honest

The files are never edited here. A change the AMD build needs is made by the
build, on a copy, as the NVIDIA build already patches the SDK's mux. `MANIFEST`
names every one of them:

- `define`: a compile definition. `CUstream_st=ihipStream_t` is on the headers
  target: `nvbufsurftransform.h` forward-declares CUDA's stream type, and in a
  HIP process the stream type is HIP's. The others rename the mux's and the
  demux's types to `hstreamlosslessmux`'s and `hstreambatchdemux`'s, as the
  NVIDIA build does.
- `patch`: a patch, its SHA-256 and the pinned file or directory it applies
  to, in the order applied. Four are the mux and demux patches this repository
  applies on both backends, from `src/apps/apps-common`. The fifth,
  `patches/nvstreammux_no_cuda_includes.patch`, is for this copy only: the mux
  includes CUDA's runtime header and NPP and uses neither. Each patch says at
  its head what it changes and why.
- `notice`: what the first line of a changed copy becomes. Every pinned file
  opens its licence comment with a line that holds only the comment's start;
  the notice replaces that line, so no line number moves.

The build does not have a patch list of its own. One step,
`scripts/sync_deepstream_sources.py --apply`, copies the pinned mux, reads the
patches from the manifest, applies each with no fuzz and only if it has the
recorded hash, and writes the notice into every copy a patch changed. A copy
that opens differently, a patch that no longer fits, or a pinned file or patch
that is not the one recorded stops the build. The step writes only under its
output directory, through no link below it, and overwrites nothing. It
stages the files in a scratch directory under the names the pin gives them
and patches them there, so a patch sees the files of what the manifest says
it applies to and no others. The copies reach the output only when every
patch has applied: a request the step refuses, for where it writes, what it
reads or what it applies, leaves the output as it was. Writing the finished
copies out is not undone if it fails part-way, as on a disk that fills.

What a patch can reach is settled by where it is run, not by reading it. GNU
`patch` follows git's headers for copying and renaming, and writes where they
say. A patch for one file is run in a directory that holds only that file; a
patch for a directory is run inside that directory, where only its files are.
Whatever a patch adds, removes or turns into a link is then refused, so a
patch can change the text of the files it is for and nothing else. It is GNU
`patch`, which a build host must have, as the NVIDIA build's mux
always has.

The NVIDIA build runs the same step. `bazel/deepstream_mux.bzl` holds what the
two builds share: the rule that runs the step, the two lists of renames, the
labels of the four shared patches, and which of the installed SDK's files the
NVIDIA build patches and where each copy goes. The installed SDK's build file,
`buildfiles/third_party/deepstream.BUILD`, calls it on the SDK's own files:
`--from` says where a pinned directory's files are read from, `--file` where
one file's copy goes, and `--shared-only` leaves out the patch that is for the
pin's copy alone. Those files are not held to the manifest's hashes, because
an installed SDK may be another version than the pin, as the Jetson's was
until it got 9.2.0 on December 2, 2026. The patches are, and one that does
not fit the SDK's file stops the build. A copy a patch changed carries the
notice there too.

Three checks hold both builds to the manifest, each for what it can see:

- `scripts/sync_deepstream_sources.py --check` compares every file with the
  manifest, rejects a file the manifest does not list, and checks each file's
  licence notice. `//scripts:deepstream_pin_test` runs it.
- The same check reads the build files, as syntax and not as text:
  `BUILD.bazel` here, the two files it loads, `bazel/deepstream_mux.bzl` and
  `bazel/backend.bzl`, and the installed SDK's build file. It compares the definition lists and the
  patches they name with the manifest. To keep that possible, a definition is
  written only in a list whose name ends in `_DEFINITIONS` or `_RENAMES`,
  assigned once and used either as a target's `defines` or as
  `["-D" + name for name in LIST]`. Compiler options are written only in a
  list whose name ends in `_COPTS` or in the attribute itself, put together
  with `+`, and each is one of the few the check knows, none of which can
  define a name or bring in a file. Those are `COMPILER_OPTION` in the
  script: an option the build needs beyond them is added there, with a case
  in the script's test. The check refuses a list of either kind that is
  bound anywhere but once at the top of a file, or named anywhere but in
  those places, so that it cannot be changed after it is read. A place counts
  only in a call of a rule, and the rules are named: `RULES` in the script.
  Anything else, a function, a `dict` or a `struct`, may take a keyword of an
  attribute's name and hand on what it is given. Nothing in these files may
  bind a rule's name or `native`. The check refuses a
  definition or a forced include written out in any spelling, an option it
  does not know, a `features` attribute, since a feature can switch on
  options of the toolchain's, `defines`, `copts` or `features` named as a
  string, and a patch named inside a longer string. A build file may load
  `.bzl` files of this repository, which are then read the same way; it may
  not rename what it loads, and what a loaded file loads in turn is refused.
  The SDK's build file may load only what the pin's loads, and name a patch
  only by a label, both under this repository's name.

  The check covers what these files write. It does not read what a
  rule's command does, and cannot follow an attribute or an option put
  together from parts. Nor does it see what reaches a compile line from
  elsewhere: the definitions a dependency exports to what depends on it, the
  toolchain's own options, the command line and `.bazelrc`.
- `--verify` looks at the result instead. It applies the manifest's patches
  to a scratch copy and compares that, byte for byte, with the copies a build
  produced: a build that did anything else to them fails. A copy may be
  reached through a link, as each is in a test's runfiles; a link to a
  directory is reported, because what lies behind it is not compared, and a
  directory that cannot be listed is an error.
  `//scripts:deepstream_mux_copies_test` runs it on the ROCm build's copies,
  `//scripts:deepstream_mux_copies_sdk_test` on the NVIDIA build's.

`//scripts:sync_deepstream_sources_test` breaks a small pin in each way the
check, the apply step and the verify step must refuse, and expects each to be
named. It also asks the apply step to write outside its output, through a
link or over something, and checks that each request is refused and that no
refusal leaves a copy behind.

## Files of the application

The manifest can also hold a file of the application to the pinned commit.
Such a file is not copied here. It stays where the application keeps it,
under the name it has, so that no build file, include or object path moves.
A line names it from the repository's root and then by its path in NVIDIA's
repository, with two spaces between the hash and each path, as in a `patch`
line. Seventy-six files are listed. Fourteen are `replaces` files, all of
them under `src/apps/apps-common`. Sixty-two are `rebuilt`. Seventeen of
those are headers: sixteen there and
`src/apps/hstream-cli/deepstream_app.h`. Two of the headers are built on
one base, `src/apps/common/includes/deepstream_dsexample.h`: the header of
that name and `deepstream_dsfieldmask.h`. Nineteen are configuration
parsers: the sixteen sources of `src/apps/apps-common/deepstream-yaml`,
`deepstream_config_file_parser.cpp` beside them, and the application's
`deepstream_app_config_parser.cpp` and `deepstream_app_config_parser_yaml.cpp`.
Thirteen are other sources of `src/apps/apps-common`, each built on the
source of its name under `src/apps/common/src`.
Three more are sources that carried no notice.
`src/apps/apps-common/deepstream_dsfieldmask.cpp` has no file of its name
upstream: it is built on `src/apps/common/src/deepstream_dsexample.c`, the
bin builder it began as, which is `deepstream_dsexample.cpp`'s base too; one
of its functions follows the builder of `deepstream_dewarper_bin.c`, and a
line names one base. `src/apps/hstream-cli/deepstream_app.cpp` and
`PipelineApp.cpp` beside it are built on the sample application's
`deepstream_app.c` and `deepstream_app_main.c`. One more source is built on
`deepstream_app_main.c` as well:
`src/apps/hstream-cli/DeepStreamBackendIdentity.cpp`, which holds statements
that left `PipelineApp.cpp`, the sample's among them. And two more on
`deepstream_app.c`: `src/apps/hstream-cli/DeepStreamSampleFeatures.cpp`
and `src/apps/apps-common/DeepStreamSourceErrors.cpp`, which were split
out of `deepstream_app.cpp`. A third line names the bin builders' base,
`deepstream_dsexample.c`:
`src/apps/apps-common/deepstream_hmaudio_bin.cpp`, the builders of the
audio branches, which left `deepstream_dsfieldmask.cpp`. And a fourth names
`deepstream_app.c`: `src/apps/apps-common/DeepStreamApplicationSinks.cpp`,
what the application asks of an instance's sinks, with the search for the
latency probe's pad that left `deepstream_app.cpp`. Two more hold
statements that left `PipelineApp.cpp` and `deepstream_dsfieldmask.cpp`
with the plan's unit 17, each built on its source's base:
`src/apps/hstream-cli/DeepStreamApplicationPreview.cpp`, a third line for
`deepstream_app_main.c`, and
`src/apps/apps-common/deepstream_hmstitcher_preview.cpp`, a fourth for
`deepstream_dsexample.c`. One more left `deepstream_dsfieldmask.cpp` with
the plan's unit 21b, built on that source's base:
`src/apps/apps-common/deepstream_dsfieldmask_bin.cpp`, the mask bin's
builder, a fifth line for `deepstream_dsexample.c`. So three lines name
`deepstream_app_main.c`, five `deepstream_dsexample.c` and four
`deepstream_app.c`, each base with one hash. `LICENSING.md` names each with its upstream path.

The other two `rebuilt` lines are for configuration files:
`configs/ds_hockey_app_config.yaml` and
`configs/ds_hockey_configure_stitching.yaml`, the structural files the
application parses. Both are recorded with one sample configuration of the
commit, so the two lines name one upstream path and record one hash. Each
opens with that file's notice and the comment that names it, as `#` lines.
A third comment in each says where its text began, which is not that file:
the check reads a file's first two comments and holds nothing of a third.
`LICENSING.md` says why the recorded base is the plan's choice.

- `replaces HASH LOCAL UPSTREAM`: the file at `LOCAL` is the commit's file
  `UPSTREAM`, byte for byte, and `HASH` is its SHA-256. It carries upstream's
  notice, because it is upstream's file.
- `rebuilt HASH LOCAL UPSTREAM`: the file at `LOCAL` is this repository's,
  built on `UPSTREAM`, and `HASH` is the SHA-256 that file has at the commit.
  The base is not copied into the tree: nothing compiles it. The file opens
  with its base's notice, unchanged, and then a comment that says it was
  changed here and names `UPSTREAM`. Two files may be built on one base.

What the script holds of them, mode by mode:

- `--check` needs only the tree. It hashes a `replaces` file and reads its
  licence line, as it does a pinned file's. Of a `rebuilt` file it holds
  three things. The file opens, on its first byte, with a comment that is a
  notice as its base carries one: it states the manifest's licence in an
  SPDX line, has a copyright line (`Copyright (c)`, a year or two, and
  whose it is), and has the paragraph a file under that licence carries,
  word for word however its lines are broken. An SPDX line alone is no
  notice. The comment after it says that the file was changed, in four
  lines that the script holds word for word, `CHANGED` in the script:

      Changed by HockeyMONStream from the file NVIDIA published as
      UPSTREAM
      at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.
      The changes are under HockeyMONStream's own licence, which LICENSING.md states.

  with the base's path on the second line and nothing else there. And
  `LicenseRef-NvidiaProprietary` is nowhere in the file. A comment is a
  block comment or a run of `//` lines in a C or C++ file, and a run of `#`
  lines in a YAML file; a rebuilt file of another kind is refused until the
  script is told how it writes one, and so is a licence whose paragraph the
  script has not been told. What `--check` cannot hold with only the tree
  to read is that the notice is the base's own, with the base's years:
  `--compare` holds that. And nothing holds that the base a line names is
  the file the rebuilt one was built on.
- Every mode refuses a manifest in which a line's local path is under
  `third_party/`, two lines name one file, however its path is spelled, a
  path leaves the repository, or `commit` is not a commit's full id: the
  six modes that read the manifest, the build's `--apply` and `--verify`
  among them. `--upstream` writes where a line says, so these are refused
  before anything is read.
- The three modes that read such a file, `--check`, `--compare` and
  `--installed`, hold it to one rule. Its path is followed through every
  link, and so is the manifest's: the file has to be the one of its name
  under the root that the manifest's own path ends in. What that refuses,
  and does not read, where the manifest is not reached the same way: a
  file that is a link, into the tree or out of it, and a file under a
  directory that is a link. What it passes is a tree that is reached
  through links as a whole, because a build's tree is one: every file there
  is a link into one checkout, the manifest among them. The rule cannot
  tell such a tree from another that is laid out so. With the manifest and
  every file a line names linked into one sub-tree of the checkout,
  `--check` and `--compare` pass. With `third_party/`,
  `src/apps/apps-common/` and `configs/` linked to a mirror outside the
  repository, the three modes read the mirror. The rule is for the files of
  the lines: a pinned file under a directory of the pin that is a link is
  read where the link leads. A hard link is a file like any other. A file
  that is a link to itself, or that is below a directory that is one, is
  refused by name as a link that leads back to itself: tried on Python
  3.12 and 3.14, which read such a path differently.
  The build's two modes do not look: they are given the manifest and the
  patches and none of these files, and where a build step runs outside a
  sandbox the tree it stands in is one of links.
- `--upstream` is the one mode that writes, and it is held to more. Nothing
  below the repository's root on the way to a file it holds may be a link:
  not the file, and no directory above it. The files are the manifest,
  every pinned file and every file a line names, whether or not the run
  would write it, and the root is the directory two above the pin's, as
  the path given names it. So the root is one the manifest is reached from
  through directories alone, as each file is, and a write ends in the tree
  the path names. Each of the trees above is refused before anything is
  read from the checkout, though nothing in it differs from the commit:
  the sub-tree for its manifest, the mirror for `third_party/`, a linked
  directory of the pin for the pinned files under it, and a build's tree
  of links for every file in it. That is how the two are told apart: the
  modes that read go by where a path leads, which a build's tree needs,
  and the mode that writes by what the path is made of. The root itself
  may be reached through links. A directory that someone makes a link
  while the script runs is not defended against.
- `--compare` reads the pinned commit from a checkout. Each `UPSTREAM` has
  to be a regular file there: a path the commit does not have is refused,
  and so is a directory, a path that ends in `/`, or a link, whose bytes at
  the commit are only the path it points to. A `replaces` file equals it.
  A `rebuilt` line's hash is that file's, and the rebuilt file's first
  comment is that file's first comment byte for byte: a notice that says
  the same under another year is not the one the base carries.
- `--upstream` rewrites each `replaces` file from the checkout and records
  its hash, records the hash of each `rebuilt` file's base, and then makes
  the same comparison. It leaves a `rebuilt` file alone. It writes all it
  has to write or nothing, as far as a file system allows. It reads
  everything first, the pinned files included, and it rewrites only a file
  that is there: a path that is no regular file of the commit, or a
  `replaces` line for a file that does not exist, stops it with the tree as
  it was. A file that already has its bytes is left as it is. Of the others
  it looks at every one before it writes: a file that cannot be written or
  a directory nothing can be written in stops it there. Then it writes
  each new text to a file beside its target and, when all are written,
  renames them into place, the manifest last. A file written beside a
  target is made new: one of its name that is there already stops the
  script and is left as it is. A failure before the
  renames takes back what was written beside. What it cannot promise: a
  rename that fails after others have succeeded is not undone, and the
  manifest is then still the old one. The script then removes what it wrote
  beside the files not yet in place, says how many files are in place and
  stops; `--check` names the files that differ from the manifest, and
  `--upstream` can be run again. Where that removal fails too, as it does
  when the target's directory has lost its write bit since the script
  looked at it, the script still ends in its message and exits 1: it gives
  the count and names each file it could not remove, `.NAME.upstream-PID`
  beside its target, and each directory it had made that is still there,
  with what the directory holds: a file it could not remove, a file that
  was put in place, another such directory, or nothing, and then why it
  could not be removed. A directory that is gone when the script comes to
  remove it is not named, where nothing is at its path. Where a file is at
  its path by then, or where the directory goes after the removal failed
  and before it is listed, the script still names it as there, with the
  reason the removal gave. Those stay until they are removed by hand. One
  beside the manifest is, to the check, a file the manifest does not list:
  `--check` and a second `--upstream` exit 1 until it is gone. The same
  holds where the write bit goes while the files are still being written
  beside their targets: no file is in place, and what could not be taken
  back is named. A target that cannot be read stops the script before it
  writes.
- `--installed` compares the `replaces` files with an installed SDK of the
  pinned version, which keeps the repository's `src/apps/` under
  `sources/apps/`. It compares no base. An installed 9.2.0 SDK need not
  have the pinned commit's text: in monster's and ripper's, eight of the 74
  sample sources under `apps/common` and `deepstream-app` are the text the
  tag names now, and the manifest records the commit's.
  [The pin is a commit](#the-pin-is-a-commit) has the four hosts.
- `--apply` and `--verify` read past both kinds. The build is given the
  manifest and the patches, and none of these files.

`--check` reads such a file from the repository's root, and a test finds
there only what it is given. So `BUILD.bazel` names each file by its label
in one list, `APPLICATION_FILES`, and the `pin` filegroup, which the tests
are given, adds that list to its `srcs`. The check holds the two to each
other: it refuses a line whose file the list does not name, a file in the
list that no line names, a list that is not a plain list of this
repository's labels, and a `pin` filegroup that does not take the list
whole. The first is refused where the file is still at hand, in a checkout,
and not only where a test fails to find it. A file named there is exported
by its own package, or Bazel does not load the test.
`src/apps/apps-common` and `src/apps/hstream-cli` export the listed files to
this package and to no other. `configs` exported its files to every package
before two of them were listed, and still does.

A `replaces` file is written by `--upstream` and by nothing else. It keeps
upstream's layout, which is not `.clang-format`'s, and upstream's last byte:
`deepstream_preprocess.h` ends without a newline, as it does at the commit.
An editor that formats a file when it saves it, or adds the newline, makes
another file of it, and the check then names it. Two files at the
repository's root keep two usual tools off.

`.clang-format-ignore` names every `replaces` file and this directory's
sources. `clang-format` 18 and later then leaves a file alone that is named
on its command line. An editor that pipes a file through standard input
under the file's name is not covered: 18.1.3 formats the file all the same,
and 21.1.8 prints nothing and exits 0, so an editor that writes the output
back empties the file, and `clang-format-diff` without `-i` proposes to
delete every line. The check names the file either way.

`.gitattributes` marks the files the manifest hashes `-text`, and no other:
every `replaces` file, this directory's `LICENSE` and what is under
`includes/`, `src/` and `patches/`, and the four shared patches. Git then
converts no line end in one of them, whatever `core.autocrlf` says. This
directory's `BUILD.bazel`, `MANIFEST` and `README.md` stay text.

A file that gets a `replaces` line gets a line in each of the two.

A `rebuilt` file is this repository's, and is edited and laid out as its
other files are. What is held of it is in its first two comments. `--check`
holds that the first is a notice as its base carries one, with its SPDX
line, a copyright line and the licence's paragraph, and that the second
says in its four lines that the file was changed, with the base's path on a
line of its own. `--compare` alone holds that the first is the base's
notice byte for byte. Nothing holds that the base a file names is the right
one: a file whose line and whose comment both name another file of the
commit, with that file's hash, passes both. `clang-format` with this
repository's style leaves both comments as they are in the fifty-nine C++
files listed, so a rebuilt file has no line in `.clang-format-ignore`. It
has none in `.gitattributes` either: its line ends are not held. A checkout
that converts them still passes `--check`, and `--compare` then names the
file, because its notice is no longer its base's byte for byte.

The check reads the list as text, from its one assignment, and Bazel reads
a build file to its end. So the build file may do nothing with the name but
assign it once and add it to another list with `+`:
`APPLICATION_FILES += [...]`, `APPLICATION_FILES.clear()`, an item
assigned, another name given to it or a function handed it are each
refused, because each could give the tests other files than the check
read.

That reading is for a message, and it is not what holds the build. In a
checkout, before anything is built, it names a line's file that the list
lacks and a listed file that no line names. It cannot see what Bazel makes
of the build file. A `load` placed after the assignment binds
`APPLICATION_FILES` again, to a list of the loaded file, and a macro named
`filegroup`, loaded from a `.bzl` file, can leave labels out of the `pin`
file group: `--check` in the checkout passes on both. What holds a line's
file to the build is `//scripts:deepstream_pin_test`. Its `--check` reads
the files Bazel gave it, and it fails on a line whose file is not among
them: tried under Bazel with each of the two, the test failed and named
every file left out. It names such a file as one reached through a link
and not as a missing one: a file the test was not given has no link into
the checkout, so its path ends in the test's own tree.

### Measuring a file before it gets a line

`scripts/application_residue.py` says where a file's code is also found.
For each file it prints its base, the share of each one's code the other
has, and how many of the file's code lines are of each of five kinds. The
base of a file that the manifest holds is the file its `replaces` or
`rebuilt` line names: the script reads the manifest, measures the file
against that base, says so in the file's row, and names the closest file
where that is another. Five files have another: `deepstream_dsfieldmask.h`
is measured against `deepstream_dsexample.h`, which its line names, though
the file that shares the most runs with it is a sample application's
source, `deepstream_lpr_app.cpp`; `deepstream_dsfieldmask.cpp` against
`deepstream_dsexample.c`, though that file is `deepstream_dewarper_bin.c`;
`deepstream_hmaudio_bin.cpp` and `deepstream_hmstitcher_preview.cpp`
against `deepstream_dsexample.c` too, though those files are
`deepstream_dsanalytics.c` and `deepstream_source_bin.c`; and
`DeepStreamBackendIdentity.cpp` against `deepstream_app_main.c`, though
that file is `nvmsgbroker.cpp`. The base
of a file without a line is the closest file at the pinned commit, the
`UPSTREAM` a line would name.
The kinds:

- in the base;
- elsewhere in the pinned commit, with the file that holds most of each
  line;
- only in an earlier release, with the releases, and how many of those
  lines the file's first version already had;
- the first commit's: text that no release has and that was in the file's
  own first version in this repository's history, or in the first version
  of another of the files measured with it;
- a later commit's: the rest.

The fourth kind is the residue. The history cannot show such text being
written, except in a file that began as a copy: there it can show a line
being written in the file that was copied. The unit of the plan that
rebuilds a file lists these lines in its
pull request's description, by file and line, where the owner can read
them. The units proceed on the reading that the text is his; a unit's pull
request is merged once its review rounds are complete, and the reading
stays his to overrule at any unit
([the plan, December 25](../../docs/gpu-backend-one-application-plan.md#december-25-all-the-units-their-merging-and-performance)).
Whoever rebuilds a file also reads each earlier-only line. Such a line takes
9.2's text where there is one and NVIDIA's build stays equal with it, and
otherwise stays and is listed with the residue (the plan's choice 2).
[What the numbers are not](#what-the-numbers-are-not), below, says how the
lists are off.

**The second list.** The measure empties string literals and leaves
comments out. So a line of a first version that differs from a release's
only inside a string is counted as the release's, and a comment is not
counted at all: neither is in the first-commit list. The script prints a
second list for them, after the others. It reads the same files with
strings and comments kept, as runs of tokens: code tokens, each literal
whole, each word of a comment. A run stands in a text that has those tokens
next to each other, wherever either breaks its lines. It looks for the
first version's text that no source of the pinned commit or of an earlier
release has, in two units:

- A line of the file as it is. It is listed when it stands in the first
  version and in no release: as a line that differs from a release's only
  inside a string, with the release's line named, the base's first; as a
  line whose code is a release's and whose comment is not; as another code
  line; or as a comment line.
- A statement of the first version whose code no release has. Every line of
  the file whose code is all of such statements is listed for its
  statement, however the lines were broken since, and though the line by
  itself is text a release has: the caps filter's call in
  `deepstream_primary_gie_bin.cpp` is such a statement, and its lines
  `G_TYPE_INT,` and `0,` are listed for it. Where a later commit made such
  a statement a comment, the comment's lines are listed, as the two
  commented-out definitions in `deepstream_config.h` are. A statement is
  found where it stands in the file token for token: one that a later
  commit changed is not, and what the list then lacks is said below.

No line of the first-commit list is listed again. A code line is given with
its text and with what the other lists counted it as, and a comment line by
its number alone. A line that has code and whose comment holds code of the
first version is listed once, where it is listed for its code, and says
there that its comment holds such code: in the first-commit list if it is a
first-commit line, in the second list if that lists its code. Only a line
that is neither is listed with the comments that hold code. A line the
other lists count as a later commit's can be in the second list, where the
first version has the same text: a line that has moved, or one that a later
commit wrote as the first version has it elsewhere. For a file that began
outside the history, text its first commit carried in from another measured
file is looked for where that file's first version has it, and that file is
named. Of a configuration file, whose comment lines the measure leaves out,
the list has the comment lines that say something, that stand in the file's
first version and that no configuration file of a release has as a comment
line. A unit of the plan gives both lists in its pull request's
description.

**A source** is measured by runs of ten code tokens, the measure of
`scripts/sdk_provenance_report.py`, whose tokenizer the script imports. A
run does not tell a short line by itself: a line of fewer than ten tokens
is known only with its neighbours, and a line that a later commit wrote
beside it makes a line of the first version look like a later commit's. So
a line that the runs give to a later commit is looked at whole, where it
still stands as the first version had it. The first version's code lines
and the file's are aligned as a diff aligns them, and a line that the
alignment pairs with an equal line is such a line. It is counted as its
base's if the base has that whole line, as text elsewhere in the pinned
commit or of an earlier release if one of those has it, and otherwise as
the first commit's. The script lists the lines it counted this way, each
with what it was counted as. A line of the first version that has moved is
not told this way, because a line as short as `}` is a line of every file
and only its place says whose it is.

**A configuration file**, by its suffix `.yaml`, `.yml` or `.txt`, is
measured by the line: comment lines and blank lines are left out, white
space is collapsed, and a line is in the base, elsewhere in the pinned
commit, in an earlier release only, in a first version or in none, against
the configuration files of the pinned commit, of the earlier releases and
of the history. Its base is the one its manifest line records, and for a
file without a line the configuration file of the pinned commit that has
the most of its lines. A file of any other kind is refused by name.

Beside the residue the script prints the lines that only an upper bound
counts. A later commit wrote them, and a run of their text, or for a
configuration file the line, is also in the first version of some file the
history added, whatever the file is, and still somewhere in the history's
last tree. Text is copied out of a file into a new one more often than into
it, so these are not residue; they are given because a line can have come
from a file that came in whole. For a source the bound also holds a line
that is, whole, a line of the file's own first version and of no release,
and that stands elsewhere than that version had it: a first-commit line
that has moved, or a short idiom the file repeats. The upper bound is the
residue and these lines.

**Which files are measured together.** A file's first-commit lines can be
another file's, so its counts depend on the files measured with it: with
`--upstream` the three sources of the plan's unit 6 had 294 first-commit
lines, and 278 when they were measured by themselves, before the plan's
units 17 and 21 moved statements out of two of them; they had 145 after
those, and 141 by themselves, and have 136 and 132 since the plan's unit
21b moved the mask bin's builder out of one. The script therefore
always measures the files that `scripts/application_files.txt` lists, the
70 sources the plan measured, the eight sources that units of the plan have
added since, `DeepStreamBackendIdentity.cpp` of unit 12,
`DeepStreamSampleFeatures.cpp`, which unit 13 split out of one of the 70,
`DeepStreamSourceErrors.cpp`, which unit 20 split out of the same one,
unit 17's `DeepStreamApplicationPreview.cpp` and
`deepstream_hmstitcher_preview.cpp`, each with statements that left one of
the 70, `deepstream_hmaudio_bin.cpp` and
`DeepStreamApplicationSinks.cpp`, which unit 21 split out of two others,
and `deepstream_dsfieldmask_bin.cpp`, which unit 21b split out of one of
the 70, and the two structural configuration files, and prints the ones it is
asked for, or all of them. A file named that the
list lacks is measured beside them. The first lines of the output say how
many files were measured together. A unit that renames or removes a listed
file changes the list in the same commit; `--together` names another list.
A name is one file however it is spelled, in a list and on the command
line: `./x` and `a//x` are `x` and `a/x`, a list that names a file twice is
refused, and so is a name that leaves the repository. The list names every
file the manifest holds: the script stops where `scripts/application_files.txt`
lacks the file of a `replaces` or a `rebuilt` line, and
`//scripts:application_residue_test` holds this repository's list to its
manifest.

It reads every source and configuration file of the pinned commit from a
checkout, which `--upstream` names by the top of its work tree, `includes/`
as well as `src/`, where the report reads an installed SDK's `sources`. A
directory below the top is refused: git would list only the part of the
commit that is under it. `--sdk-sources` measures against sources in a
directory instead, and its counts differ; a base the manifest records is a
path of the pinned commit, so there every file is measured against its
closest file. The earlier releases' sources are not in the repository and
cannot be: 7.1 and 8.0 are proprietary.

Git is asked for the checkout's and this repository's own objects. Replace
refs and a grafts file are not followed: a graft of the history, as one
made for `git blame`, would otherwise put every file's first commit
elsewhere, in silence. The variables that name another repository to git
are not handed on. A git command that fails stops the script and is named,
with its status and git's own words, and none is read as an empty answer.
So does a git that cannot be started. A shallow clone of this repository
is refused, because git shows every file as added where a history is cut.
A shallow checkout of NVIDIA's repository is not: only the pinned commit is
read there.

The history is pull request 2,
[https://github.com/cjolivier01/HockeyMONStream/pull/2](https://github.com/cjolivier01/HockeyMONStream/pull/2):
1,609 commits, which master holds as the one
commit `8c1fdf27d`. `--history` names its last commit, and the script finds
the one commit by its tree. No branch holds that last commit, `0e383deeb`.
The tag `history/pre-squash-pull-2` keeps it and is the default. A fresh
clone has the tag, and a clone made before December 24, 2026 gets it with

    git fetch origin tag history/pre-squash-pull-2

A file's first version is found from its name today, back to the one commit
and on through the history, children before parents whatever their dates:

- by the renames git sees;
- by a move it does not see, where a commit deletes one file and adds one
  of the same name and kind, as `38b0229d8` did when it made fifteen C
  sources C++, took two headers out of `includes/` and reformatted all
  seventeen. At least half of the added file's runs have to be the deleted
  file's: the seventeen keep 92% or more. Below
  that a file of the name went and another came, as with the two
  replacements of `basic-tutorial`, which keep 8% and 22%;
- not through a copy: a file that a commit makes as a copy of another
  begins at that commit, as `gstdsfieldmask.cpp` does at `2959733a8`. The
  script says what it was copied from. A copy gives no other file a first
  version: its own is the file it was copied from as that then stood, with
  what later commits had written there;
- not past the last time it was added: a file that was removed and added
  again begins where it was added again.

A file that began outside the history, as `WebRtcSignaling.cpp` did when
master's `4cab29871` split it out of the sink bin, has its first version in
the commit where it began. What that commit carried in from another
measured file, as that file stood just before under the name it had then,
is that file's text and not the new file's own, and such a file gives no
other file a first version. A first version that git cannot give stops the
script: none is read as empty.

`//scripts:application_residue_test` runs the script on a small tree it
makes: a branch that master holds as one commit, with each of those cases
in it.

#### What the numbers are not

The lists are where a unit starts, and each is off in a known way. The
figures are of the 80 listed files, measured with `--upstream`, but for
two that are named where they stand: they are of the 76 files without the
two sources of the plan's unit 17, which hold what that unit took out of
`PipelineApp.cpp` and `deepstream_dsfieldmask.cpp`, without unit 20's
`DeepStreamSourceErrors.cpp` and without unit 21b's
`deepstream_dsfieldmask_bin.cpp`.

- **The first-commit list holds lines the first commit did not write
  whole.** A line is counted when a run of its tokens was a first
  version's, and the same line can hold later text. By the script's own
  token classes, of the first-commit lines that the runs count, 94 of the
  289 of `deepstream_dsfieldmask.cpp`, 19 of the 111 of
  `deepstream_dsfieldmask.h` and 98 of the 353 of the 51 files to rebuild
  also hold a token that no release and no first version has. The lines
  counted by the whole line, one, eight and one more, make those totals
  the 290, the 119 and the 354. `git blame -w -M`, through a graft of the
  history, gives 134 of the 290, 21 of the 119 and 3 of the 22 of
  `deepstream_primary_gie_bin.cpp` to later commits. The counts of
  `deepstream_dsfieldmask.cpp` and `deepstream_dsfieldmask.h` in this item
  are of the two files before the plan's units 17 and 21. The source has
  132 first-commit lines since the stitcher's preview sink, the audio
  builders and the mask bin's builder left it, where
  `deepstream_hmstitcher_preview.cpp` counts 7 lines,
  `deepstream_hmaudio_bin.cpp` 118, `deepstream_hm_bin_helpers.h` 10 and
  `deepstream_dsfieldmask_bin.cpp` 8 as that source's first version's,
  and the header has 122.
- **It also lacks lines the first commit did write, and the second list
  has them.** The measure empties string literals and leaves comments out.
  So a first-version line whose only text that no release has is inside a
  string, or that is a comment, is not in the first-commit list: the script
  counts the one as a release's and the other not at all. The second list
  is the script's answer, and its totals over the 80 files, measured with
  `--upstream`, are these. 56 code lines in 15 files differ from a
  release's line only inside a string: 14 in `deepstream_dsfieldmask.cpp`,
  such as `bin->bin = gst_bin_new("hmstitcher_bin");`, 9 in
  `deepstream_dsfieldmask_bin.cpp`, which `deepstream_dsfieldmask.cpp` had
  before the plan's unit 21b, 7 in
  `deepstream_hmaudio_bin.cpp`, six of which `deepstream_dsfieldmask.cpp`
  had before the plan's unit 21 and one of which is an `#include`, 6 in
  `DeepStreamApplicationPreview.cpp`, 4 in
  `gstdsfieldmask.cpp`, 3 in the sink bin, 2 each in
  `deepstream_common.cpp`, `WebRtcSignaling.cpp` and
  `DeepStreamBackendIdentity.cpp`, whose 2 are `#include` lines, and
  one each in
  `deepstream_dsexample_yaml.cpp`, `deepstream_primary_gie_bin.cpp`,
  `deepstream_config_yaml.h`, whose `#include "deepstream_dsfieldmask.h"`
  the review of the plan's unit 3 found, the source bin and
  `deepstream_hmstitcher_preview.cpp`, and two in
  `DeepStreamSampleFeatures.cpp`, one of which `deepstream_app.cpp` had
  before the plan's unit 13. 4 have a release's code and a comment that is not
  a release's. 20 are other code lines that stand in a first version and
  in no release: eight that the other lists count as a release's, each a
  statement that begins as one release statement and ends as another, as
  a value read as `guint` where the release reads `gint`, and twelve that
  they count as a later commit's, nine of them in
  `deepstream_hmaudio_bin.cpp`. 32 more lines in 3 files are listed for
  their statement alone, each by itself text a release has: 17 in
  `gstdsfieldmask.cpp`, 9 in `deepstream_primary_gie_bin.cpp`, where the
  caps filter's call has them, and 6 in `DeepStreamApplicationPreview.cpp`.
  Of those 112 code lines the other lists count 93 as a release's. 268
  comment lines in 20 files stand in a first version and in no release, 48
  of them in `deepstream_dsfieldmask.h`, 76 in the two configuration files,
  25 in `DeepStreamSampleFeatures.cpp`, 22 in
  `DeepStreamApplicationPreview.cpp`, 13 in `DeepStreamSourceErrors.cpp`, 11
  in `deepstream_hmaudio_bin.cpp`, 11 in `deepstream_dsfieldmask_bin.cpp`,
  8 in `DeepStreamBackendIdentity.cpp`, 7
  in `deepstream_hmstitcher_preview.cpp` and 3 in
  `DeepStreamApplicationSinks.cpp`, and 5 comment lines in 3 files hold
  code of a first version, as lines 86 and 88 of `deepstream_config.h` do.
  No line of the 80 files is marked for a
  comment that holds such code beside code that is listed.

  What the second list is not. It holds text to the file's own first
  version: a line that only another measured file's first version has is
  in it only for a file that began outside the history, whose first commit
  carried the line in. It holds a source to the releases' sources and a
  configuration file's comment lines to the releases' configuration files,
  and to no file of another kind. Of a configuration file it takes the
  comment lines that say something, and it holds one to the releases'
  comment lines alone. So a row of `#` is in no list, and a release's line
  behind a `#`, as `# rows: 2` is, is listed though a release has the line
  without the `#`. A list made by hand can decide both otherwise: unit 7's
  list of `ds_hockey_configure_stitching.yaml` has six rows of `#` that
  are not here, and sets aside six lines of the second kind that are here.

  A statement of the first version that a later commit changed no longer
  stands in the file token for token, and is found only by the lines of it
  that stand in the first version and in no release by themselves. A line
  of it that is, by itself, text a release has is not listed. On the 76
  files without the two sources of the plan's unit 17, the one of its
  unit 20 and the one of its unit 21b, 25 such lines are known; unit 17's
  two sources and unit 21b's one were not read for more. 22 are lines of
  unit 6's list
  (https://github.com/cjolivier01/HockeyMONStream/pull/728), which pairs
  statements by their likeness, 21 of them in `deepstream_dsfieldmask.cpp`:
  13 of a caps call whose last argument a later commit renamed (597 to
  609) and 8 of a `gst_bin_add_many` call in which it renamed two (613 to
  619 and 622). The other is line 84 of `deepstream_hmaudio_bin.cpp`, of a
  call that a later commit changed and moved; the plan's unit 21 moved it
  there with the audio builders.
  Three are the first lines of the property enum of `gstdsfieldmask.cpp`
  (47 to 49), in which later commits took names out and put others in.
  Unit 6's list has a 23rd line that the script lacks, line 631 of
  `deepstream_hmaudio_bin.cpp` since that move, and the
  script is right to lack it: it opens a call that master wrote on June 7,
  2026, which that list pairs by likeness with a call of the first version.
  A following by position was tried for this unit and taken out again. It
  listed a line that the whole-line alignment pairs with a first-version
  line of the same code where no release has the statement either line is
  of, and nothing tied those two statements to each other. It listed 24 of
  the 25, and with them `gstdsfieldmask.cpp:218` and `:219`, which open a
  call that master wrote on August 19, 2026, paired with the first two
  lines of a call the history removed on December 21, 2024. A list that
  names such lines as first-version text is worse for its purpose than one
  with this gap. A better following needs to know which commit wrote a
  line, and belongs with a reading of the earlier history.

  A statement, to the list, ends at a `;` or at a brace that no parenthesis
  holds, and a line that begins with `#` is one with the lines that
  continue it. That is not the language's grammar. An initializer in braces
  is cut at its braces, so what a line is decided by can be less than a
  statement of the language. A label is read with the statement after it,
  as the language reads it: `case PROP_UNIQUE_ID:` in `gstdsfieldmask.cpp`
  is listed for its statement, because the assignment after it is no
  release's, though the file's base has that line. A backslash that
  continues a line is a line break like any other, so a macro's lines that
  a release continues otherwise are the release's text. And a statement is
  a release's where a release has its tokens next to each other, whether or
  not as a statement of its own: `compute(a, b);` is, where a release has
  `x = compute(a, b);`. A `#` line inside a statement cuts it, so the end of
  a function header after an `#endif` in its parameter list, `gpointer
  user_data) {`, is a statement by itself, and every release's. On the 76
  files without the two sources of the plan's unit 17 and the one of its
  unit 20, seven lines whose
  statement no release has by itself are passed
  over this way, and each is a release's text or a later commit's: one is a
  release's statement that follows a `case` label there, three are the body
  of a release's macro written out as a function's statements, in
  `deepstream_hmaudio_bin.cpp` since the plan's unit 21 moved
  `link_elements` there, and three are that end of a header in
  `WebRtcSignaling.cpp`, in text that later commits wrote.

  For a file that began outside the history a statement is whose its code
  is and a line is whose its text with its comments is: a line carried in
  with another comment than it had is the new file's. A comment is its
  words: one that a later commit reworded is not in it. A comment line is a
  release's where a release's comments have its words next to each other,
  so a short one can be a release's though no release has that line. Two
  such lines are known, and a list made by the whole line has both: the one
  word of `// All` in `deepstream_dsfieldmask.h`, which every notice has,
  and `// Get capabilities` in `deepstream_common.cpp`, which a V4L2 header
  of the pinned commit has as `/* Get capabilities */`. And a line that a
  later commit wrote as the first version has it elsewhere is in the list,
  with the note that the other lists count it as a later commit's: the
  list says where text stands, not who put a line there.
- **A line of a first version that has moved is not looked at whole.** One
  that the runs give to a later commit is therefore not in the residue.
  Where no release has it whole it is in the upper bound's list, as
  `deepstream_hmaudio_bin.cpp:671` is, and in the second list, which
  says that the other lists count it as a later commit's.
- **The whole line is off in three ways.** The alignment can pair an equal
  line that a later commit wrote and leave the first version's own to the
  upper bound: so with 3 of the 17 lines counted whole as a first commit's,
  in the two bins that stay tagged, and the count is the same either way.
  Strings are emptied before whole lines are compared, as they are before
  runs: 8 of the 194 lines counted whole as a release's are no release's
  line as text, six of them one argument of a call, such as `"height",`,
  one this repository's own include and one a message whose words are
  this repository's, `deepstream_dsfieldmask.cpp:68`. And only a line
  that the runs give a later commit is looked at whole: in
  `deepstream_dsfieldmask.h` the line
  `};` is counted as text elsewhere in 9.2 twice and as the first commit's
  twelve times.
- **A configuration file that began as a copy** has first-commit lines the
  history shows being written. The script takes away what a file made on
  master carried in from another, and does not do so for a copy made in
  the history. `configs/ds_hockey_configure_stitching.yaml` has 15 such
  lines, 16 against the tag's `src/`. All but one were in the first file
  before the copy, where later commits had written them and its first
  commit none, and line 226 came with the copy. The plan's table followed
  the file through its copy and has none. Unit 7 gives both.
- **What nothing holds.** `scripts/application_files.txt` is held to the
  manifest and not to the plan: nothing holds that it is the plan's 70
  sources, the seven that its units 12, 13, 17, 20 and 21 have added since
  and two configuration files. Nothing holds that the base a
  `rebuilt` line names is the file its file was built on: the script
  measures against the base the line names and says where the closest
  file by runs is another, and a reader decides. And the tests of the two
  scripts hold what their cases say: a case stands for each of the five
  single edits that once passed both, which were the alignment with
  difflib's `autojunk` on, an upstream path that ends in `/` taken for the
  first file listed under it, the repository's root taken from the
  directory's name where the manifest itself is no link, a move accepted
  at a quarter of the added file, and a text written beside its target
  over a file that is there already.

## Moving the pin

To move the pin, or to add a file or a patch, edit `MANIFEST` (`-` stands for
a hash not yet known) and run

    scripts/sync_deepstream_sources.py --upstream /path/to/DeepStream

with a checkout that has the pinned commit. Then, before the change is
proposed:

- Name the commit by its full id: the script refuses a manifest whose
  `commit` is anything else, a tag's name or a shorter id among them.
  `tag` is the tag that names it on that day, for the record and for the
  release's version; nothing is held to where the tag points afterwards.
- Look for a `NOTICE` file at the new commit. The pinned commit has none. If
  one appears, it is copied here and listed, and the package's notice quotes
  it.
- Read the licence line of each new or changed file. The check accepts only
  the manifest's licence, so a file under another one fails it; do not widen
  the check to make it pass.
- Rebuild. Every patch must still apply with no fuzz.
- Read what changed in each base. `--upstream` rewrites a `replaces` file
  with the new commit's text and gives a `rebuilt` line its base's new hash.
  A file that is built on a base does not follow it: where the manifest's
  diff shows a base's hash changed, compare that file at the two commits
  and carry what applies.
- Run the behaviour suite on both backends, since NVIDIA's installed
  binaries and these sources then come from different releases until the
  NVIDIA hosts move too.
