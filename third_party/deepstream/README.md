# DeepStream sources for the AMD build

These are files of NVIDIA's DeepStream SDK, copied without changes from
`github.com/NVIDIA/DeepStream` at tag `v9.2.0`. NVIDIA publishes them under
Apache-2.0; `LICENSE` is that repository's licence file, and each file keeps
its own notice. `MANIFEST` names the repository, the commit and every file
with its SHA-256. It can also hold files of the application to the same
commit where they stand; "Files of the application" below says how.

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
an installed SDK may be another version than the pin, as a Jetson's is. The
patches are, and one that does not fit the SDK's file stops the build. A copy
a patch changed carries the notice there too.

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
line. The files listed so far are `replaces` files, all of them under
`src/apps/apps-common`: `LICENSING.md` names each with its upstream path. No
file is listed as `rebuilt` yet.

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
  licence line, as it does a pinned file's. Of a `rebuilt` file it holds the
  notice. The file opens, on its first byte, with a comment that states the
  manifest's licence. The comment after it names `UPSTREAM`, standing by
  itself and not inside a longer path. `LicenseRef-NvidiaProprietary` is
  nowhere in the file. A comment is a block comment or a run of `//` lines
  in a C or C++ file, and a run of `#` lines in a YAML file; a rebuilt file
  of another kind is refused until the script is told how it writes one.
- Every mode refuses a manifest in which a line's local path is under
  `third_party/`, two lines name one file, however its path is spelled, or
  a path leaves the repository. `--upstream` writes where a line says, so
  these are refused before anything is read.
- `--compare` reads the pinned commit from a checkout. Each `UPSTREAM` has
  to be a file there. A `replaces` file equals it. A `rebuilt` line's hash is
  that file's, and the rebuilt file's first comment is that file's first
  comment byte for byte: a notice that says the same under another year is
  not the one the base carries.
- `--upstream` rewrites each `replaces` file from the checkout and records
  its hash, records the hash of each `rebuilt` file's base, and then makes
  the same comparison. It leaves a `rebuilt` file alone. It reads everything
  before it writes anything, the pinned files included, and it rewrites
  only a file that is there: a path the commit does not have, or a
  `replaces` line for a file that does not exist, stops it with the tree as
  it was.
- `--installed` compares the `replaces` files with an installed SDK of the
  pinned version, which keeps the repository's `src/apps/` under
  `sources/apps/`. It compares no base. Eight of the 74 sample sources an
  installed 9.2.0 SDK ships under `apps/common` and `deepstream-app` are
  not the tag's, and the manifest records the tag's.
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
`src/apps/apps-common` exports the listed files to this package and to no
other.

A `replaces` file is written by `--upstream` and by nothing else. It keeps
upstream's layout, which is not `.clang-format`'s, and upstream's last byte:
`deepstream_preprocess.h` ends without a newline, as it does at the commit.
An editor that formats a file when it saves it, or adds the newline, makes
another file of it, and the check then names it.

### Measuring a file before it gets a line

`scripts/application_residue.py` says where a file's code is also found.
For each file it prints its base, which is the closest file at the pinned
commit and the `UPSTREAM` a line would name, the share of each one's code
the other has, and how many of the file's code lines are of each of five
kinds:

- in the base;
- elsewhere in the pinned commit, with the file that holds most of each
  line;
- only in an earlier release, with the releases, and how many of those
  lines the file's first version already had;
- the first commit's: text that no release has and that was in the file's
  own first version in this repository's history, or in the first version
  of another of the files named with it;
- a later commit's: the rest.

The fourth kind is the residue. The history cannot show such text being
written, so its lines are what the owner is asked about before a file is
rebuilt. Whoever rebuilds a file also reads each earlier-only line, and
rewrites it where it is NVIDIA's earlier text and not ten tokens shared by
chance. Beside the residue the script prints the lines that only an upper
bound counts: a later commit wrote them, and their text is also in the
first version of some source file the history added, whatever the file is,
and still somewhere in the history's last tree. Text is copied out of a
file into a new one more often than into it, so these are not residue;
they are given because a line can have come from a file that came in
whole. The upper bound is the residue and these lines.

It uses the measure of `scripts/sdk_provenance_report.py`, runs of ten code
tokens, and imports that script's tokenizer. It reads every source file of
the pinned commit from a checkout, `includes/` as well as `src/`, where the
report reads an installed SDK's `sources`; `--sdk-sources` measures against
sources in a directory instead, and its counts differ. The earlier
releases' sources are not in the repository and cannot be: 7.1 and 8.0 are
proprietary.

The history is pull request 2,
[https://github.com/cjolivier01/HockeyMONStream/pull/2](https://github.com/cjolivier01/HockeyMONStream/pull/2):
1,609 commits, which master holds as the one
commit `8c1fdf27d`. `--history` names its last commit, and the script finds
the one commit by its tree. No branch holds that last commit, `0e383deeb`.
The tag `history/pre-squash-pull-2` keeps it and is the default. A fresh
clone has the tag, and a clone made before December 24, 2026 gets it with

    git fetch origin tag history/pre-squash-pull-2

A file's first version is found from its name today, back to the one commit
and on through the history: by the renames git sees, and by a move it does
not see, where a commit deletes one file and adds one of the same name and
kind, as `38b0229d8` did when it made seventeen C sources C++ and
reformatted them. A copy is not followed: a file that a commit makes as a
copy of another begins at that commit, as `gstdsfieldmask.cpp` does at
`2959733a8`. A file that began outside the history, as
`WebRtcSignaling.cpp` did when master's `4cab29871` split it out of the
sink bin, has its first version in the commit where it began. What that
commit carried in from another named file, as that file stood just before
under the name it had then, is that file's text and not the new file's
own, and such a file gives no other file a first version. A first-commit
line can be another file's only if that file is named in the same run, so
the files of a unit are measured together.

`//scripts:application_residue_test` runs the script on a small tree it
makes: a branch that master holds as one commit, with each of those cases
in it.

## Moving the pin

To move the pin, or to add a file or a patch, edit `MANIFEST` (`-` stands for
a hash not yet known) and run

    scripts/sync_deepstream_sources.py --upstream /path/to/DeepStream

with a checkout that has the pinned commit. Then, before the change is
proposed:

- Look for a `NOTICE` file at the new commit. Tag `v9.2.0` has none. If one
  appears, it is copied here and listed, and the package's notice quotes it.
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
