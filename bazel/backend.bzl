"""Which backend a target belongs to.

A target is portable unless it says otherwise: it builds for NVIDIA, with
CUDA and DeepStream, and for AMD, with HIP and VA-API. A target only one of
them has says so in two attributes:

    tags = ["nvidia-only"],
    target_compatible_with = NVIDIA_ONLY,

or `"amd-only"` and `AMD_ONLY`. The tag is the declaration: it can be listed
without configuring a build. The other attribute makes Bazel leave the target
out of the configuration that lacks it, so that `--config=rocm //...` builds
nothing that needs an NVIDIA SDK and a CUDA build nothing that needs ROCm.

Bazel also leaves out, without a word, everything that depends on a target it
left out. scripts/check_target_kinds.py is what notices: in each
configuration, the rules Bazel finds incompatible have to be the ones tagged
for the other backend. It allows for one other reason, a constraint of the
rule's own that is not the backend's, such as a CPU, and it does not hold
aliases and test suites to any of this.

What gets a kind. A target that cannot be built without one backend's SDK is
that backend's. An executable or a test is NVIDIA-only as well when its own
sources ask for what only NVIDIA's build has: one of NVIDIA's GStreamer
elements or NVMM memory in a pipeline it builds, or an option or a command
that the AMD application refuses. That is a target with nothing to do on
AMD: one with a branch for each backend, or with a mode for NVIDIA that has
to be asked for, is portable. A library is judged by what it needs to build,
and so is a tool whose output another program consumes.
"""

NVIDIA_ONLY_TAG = "nvidia-only"
AMD_ONLY_TAG = "amd-only"

# `//:use_hip` is what `--config=rocm` selects.
NVIDIA_ONLY = select({
    "@kstream//:use_hip": ["@platforms//:incompatible"],
    "//conditions:default": [],
})

AMD_ONLY = select({
    "@kstream//:use_hip": [],
    "//conditions:default": ["@platforms//:incompatible"],
})
