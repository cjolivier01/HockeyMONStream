# DeepStream sources for the AMD build

These are files of NVIDIA's DeepStream SDK, copied without changes from
`github.com/NVIDIA/DeepStream` at tag `v9.2.0`. NVIDIA publishes them under
Apache-2.0; `LICENSE` is that repository's licence file, and each file keeps
its own notice. `MANIFEST` names the repository, the commit and every file
with its SHA-256.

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
- Run the behaviour suite on both backends, since NVIDIA's installed
  binaries and these sources then come from different releases until the
  NVIDIA hosts move too.
