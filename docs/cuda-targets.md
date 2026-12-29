# CUDA targets and runtime compilation

Source and desktop package builds embed native `sm_86` (RTX 3060 Ti),
`sm_89` (RTX 4090) and `sm_120` (RTX 5090) code. Other supported GPUs JIT
compile the embedded `compute_75` PTX. Volta/V100 (`sm_70` / `compute_70`)
is excluded. The three native targets require CUDA 12.8 or newer.

This applies to direct Bazel invocations, `./bld`, `./perf` and Make targets,
including CUDA dependencies built by Bazel. `--config=blackwell` remains a
compatible alias for the same architecture list. Builds with a Jetson
configuration (`--config=jetson`, as `make jetson` and the stitching benchmark
on a Jetson give) and Jetson packages instead embed native `sm_87` code for
Orin beside `compute_87` PTX. A build on a Jetson without that configuration,
such as `./perf`, takes the list above; an Orin runs its `sm_86` code.
Desktop packages use the pinned CUDA 13.2 toolkit and the same three native
targets plus Turing PTX. Package validation checks both native and PTX
payloads. Imported SDK binaries retain their vendor-supplied kernels;
AMD/HIP kernels do not use these CUDA flags.

## Driver compilation and caching

The CUDA driver uses compatible native code when present. Otherwise it can
compile embedded PTX for a GPU with the same or a newer compute capability.
The Turing PTX covers GPUs below Ampere 8.6, such as A100 (8.0), as well
as newer architectures. Architecture-specific source branches are compiled
for that PTX baseline, so JIT does not enable newer source-level features.
PTX does not run backwards on V100. This covers our compiled kernels, not
the support matrix of external SDKs such as DeepStream or TensorRT.

The driver caches successfully compiled code on disk, normally under
`~/.nv/ComputeCache` on Linux, and reuses it across processes. The first run
may take longer. Changed code, driver upgrades, cache eviction or a disabled
cache can cause recompilation. `CUDA_CACHE_PATH` selects another writable
cache directory; `CUDA_CACHE_MAXSIZE` controls its size, and
`CUDA_CACHE_DISABLE=1` disables it. This is separate from HStream's TensorRT
engine cache. No application-managed compilation or cache is needed.

An Orin runs the native `sm_87` code of a Jetson build and compiles none of
the build's kernels. Before that code was added, Jetson builds embedded the
PTX alone, and an Orin compiled each kernel module at its first use, and
again once the cache had dropped it. That takes long on a small Jetson: an
8 GB Orin NX in its 20 W power mode spent 65 seconds between the first batch
and the first frame of hm-cupano's N-camera stitcher. A run with a time limit
stops after 60 seconds without video progress, so the stitching benchmark
failed there at its first N-camera case. A compilation that is still running
when its process exits leaves nothing in the cache, and the next run starts
it again. With the native code the first frame follows the first batch
within two seconds and the benchmark leaves the cache empty. The native code
costs build time and size: on that Orin NX the CUDA compilations in a build
of `hstream-cli` take 15% longer, and the six binaries of the Jetson package
that carry CUDA code grow by 10.3 MB in all, 12%; with the package's Qt
applications they are eight and grow by 13.8 MB, 11% (December 2026).
The PTX stays for a Jetson GPU newer than Orin.

DeepStream's own libraries are not part of the build. Its inference and
on-screen display libraries carry Turing code and Turing PTX alone, so an
Orin still compiles their kernel modules at first use.

The driver must understand the PTX ISA emitted by the build toolkit.
Selecting an older compute target does **not** emit an older PTX ISA.
For example, CUDA 13.5 PTX failed on the RTX 3060 Ti with driver 580.196.07:
`the provided PTX was compiled with an unsupported toolchain`.
Adding native `sm_86` avoids JIT for these kernels on that card. A cache
cannot repair unsupported PTX; fallback GPUs need a compatible driver or
a build with a compatible toolkit/native target.

## Desktop GPU previews

The NVIDIA preview shares CUDA textures with OpenGL, so both contexts must
use the NVIDIA GPU. On a desktop driven by an AMD or Intel GPU, the default
Mesa context cannot serve that preview: `cudaGLGetDevices` returns an error.
Desktop NVIDIA startup selects NVIDIA GLVND and PRIME render offload before
Qt or GStreamer initializes graphics. The application keeps frames on the GPU;
PRIME handles presentation through the desktop GPU.

Explicit `__GLX_VENDOR_LIBRARY_NAME` or `__NV_PRIME_RENDER_OFFLOAD` settings
are preserved. `__NV_PRIME_RENDER_OFFLOAD_PROVIDER` can select a particular
NVIDIA provider; it must match the pipeline's CUDA GPU. Jetson retains its
native display path, and AMD builds retain their Mesa/EGL preview path.

For an older NVIDIA binary, launch it with the same selection explicitly:

```bash
__NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia ./hstream-ui
```

This addresses OpenGL device selection independently of the PTX/toolkit
compatibility described above. The X server and NVIDIA driver must support
PRIME render offload.

## Overrides and verification

For a machine with another GPU and an older driver, include its native
architecture explicitly. Quote the argument because semicolons are shell
separators; the toolkit must support every requested architecture:

```bash
bazelisk build --config=opt \
  '--@rules_cuda//cuda:archs=sm_80;sm_86;sm_89;sm_120;compute_75' //...
```

Inspect both executables and loaded plugins with the build toolkit's
`cuobjdump --list-elf FILE` and `cuobjdump --list-ptx FILE`. A linked binary
alone does not establish the contents of a separately loaded plugin.
Run GPU tests with `CUDA_DISABLE_PTX_JIT=1` and `CUDA_CACHE_DISABLE=1` to
verify native coverage. The first alone proves nothing once the cache is
warm: the driver still loads a module it compiled earlier, on Jetson Linux
39.2 and on x86 with driver 595, and tests of a build without native code
pass. With both, a kernel without native code for the GPU fails to load:
`PTX JIT compilation was disabled`. Use them on tests of the build's own
kernels, not on a Program launch: DeepStream's inference library has no
native code for an Orin either.
On a driver that supports the toolkit's PTX, `CUDA_FORCE_PTX_JIT=1` can
exercise the fallback. It compiles every module again, whatever the build
and the cache hold, and it sets aside the native code of every other library
as well. NPP 13.1 on the Jetson carries PTX for `sm_121` alone, which an Orin
cannot compile: its resize then returns without an error and writes nothing,
and `resample_test` and `cropper_prep_test`, which call it, fail with or
without native code in the build. Unset these diagnostic overrides for
normal use.
