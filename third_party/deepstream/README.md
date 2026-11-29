# DeepStream sources for the AMD build

These are files of NVIDIA's DeepStream SDK, copied without changes from
`github.com/NVIDIA/DeepStream` at tag `v9.2.0`. NVIDIA publishes them under
Apache-2.0; `LICENSE` is that repository's licence file, and each file keeps
its own notice. `MANIFEST` names the repository, the commit and every file
with its SHA-256.

The AMD build compiles them so that plugins written against DeepStream's batch
metadata build for both GPU backends from one source. They contain no GPU
code. NVIDIA builds do not use this directory: they use the installed SDK,
whose libraries are built from the same sources.

| Directory | SDK library | What it is |
| --- | --- | --- |
| `includes/` | | The SDK's public headers that first-party code includes |
| `src/utils/nvdsmeta/` | `libnvds_meta` | Batch metadata: pools, add, remove, copy, lock, the user-metadata type registry |
| `src/gst-utils/gst-nvdsmeta/` | `libnvdsgst_meta` | The `GstMeta` that carries batch metadata, and latency timestamps |
| `src/gst-utils/gstnvdshelper/` | `libnvdsgst_helper` | Stream events, batch queries, messages, the memory-type and interpolation enums |

The three libraries are linked into one shared library,
`//src/libs/dsbase:libhstream_dsbase_9_2_0.so`, because they register types
once per process. Nothing else may link them.

What NVIDIA does not publish is not here: the surface library
(`NvBufSurfaceCreate`, `NvBufSurfTransform` and the rest) and the buffer pool
behind `gst_nvds_buffer_pool_new`. The AMD build gets first-party versions of
the functions it uses.

## Keeping it honest

The files are never edited here. A change the AMD build needs is made by the
build and named in `MANIFEST`. There is one so far, a compile definition on
the headers target: `define CUstream_st=ihipStream_t`. `nvbufsurftransform.h`
forward-declares CUDA's stream type, and in a HIP process the stream type is
HIP's.

The manifest can also name patches, as `patch` lines with a hash and the
pinned file or directory each applies to, and the `notice` that the first
line of a patched copy becomes. `scripts/sync_deepstream_sources.py --apply`
copies pinned directories and applies those patches with no fuzz, and
`--verify` compares copies a build produced with what `--apply` would write.
`--apply` writes only under its output directory, through no link below it,
and overwrites nothing. It stages the files in a scratch directory under the
names the pin gives them and patches them there, so a patch sees the files
of what the manifest says it applies to and no others, wherever the copies
are to go. The copies reach the output only when every patch has applied: a
request it refuses, for where it writes, what it reads or what it applies,
leaves the output as it was. Writing the finished copies out is not undone
if it fails part-way, as on a disk that fills. It runs GNU `patch`, which a
build host must have, as NVIDIA's recipe for the mux already requires.
Nothing uses either yet; the mux and the demux will.

What a patch can reach is settled by where it is run, not by reading it. GNU
`patch` follows git's headers for copying and renaming, and writes where they
say. A patch for one file is run in a directory that holds only that file; a
patch for a directory is run inside that directory, where only its files are.
Whatever a patch adds, removes or turns into a link is then refused, so a
patch can change the text of the files it is for and nothing else.

`--verify` compares bytes, so a copy may be reached through a link, as each
is in a test's runfiles. A link to a directory is reported: what lies behind
it is not compared. A directory that cannot be listed is an error.

    scripts/sync_deepstream_sources.py --check

compares every file with the manifest, rejects a file the manifest does not
list, and checks each file's licence notice. It also reads `BUILD.bazel`, as
syntax and not as text, and compares two things with the manifest: the
definition lists, and the patches the file names. To keep that possible, a
definition is written only in a list whose name ends in `_DEFINITIONS` or
`_RENAMES`, assigned once and used either as a target's `defines` or as
`["-D" + name for name in LIST]`. The check refuses a list that is changed or
used any other way, a definition flag or a forced include written out, a
patch named inside a longer string, and a loaded macro.

That catches a definition or a patch added without the manifest. It does not
read what a rule's command does. `--verify` is for that: it looks at the
result.

`//scripts:deepstream_pin_test` runs the check, and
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
- Rebuild. A patch, once there are any, must still apply with no fuzz.
- Run the behaviour suite on both backends, since NVIDIA's installed
  binaries and these sources then come from different releases until the
  NVIDIA hosts move too.
