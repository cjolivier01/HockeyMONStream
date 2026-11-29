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
copies pinned directories and applies those patches with no fuzz. Nothing
uses that yet; the mux and the demux will.

    scripts/sync_deepstream_sources.py --check

compares every file with the manifest, rejects a file the manifest does not
list, and checks each file's licence notice. It also reads `BUILD.bazel`, as
syntax and not as text: the definitions that file sets and the patches it
names as inputs must be the ones the manifest lists. To keep that readable, a
definition is written only in a list whose name ends in `_DEFINITIONS` or
`_RENAMES`, and the check refuses a definition flag anywhere else, a patch
named inside a command, and a loaded macro. `//scripts:deepstream_pin_test`
runs it, and `//scripts:sync_deepstream_sources_test` checks that it and the
apply step fail when they should.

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
