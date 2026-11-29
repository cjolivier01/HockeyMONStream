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
configuration, the targets Bazel finds incompatible have to be exactly the
ones tagged for the other backend.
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
