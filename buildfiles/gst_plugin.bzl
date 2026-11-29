load("//bazel:backend.bzl", "NVIDIA_ONLY", "NVIDIA_ONLY_TAG")
load("//bazel:cuda_dependencies.bzl", "cuda_dependencies")

def gst_cc_plugin(
        name,
        interfaces = [],
        srcs = [],
        hdrs = [],
        visibility = None,
        deps = [],
        linkopts = [],
        copts = [],
        tags = [],
        target_compatible_with = [],
        **kwargs):
    # Every plugin built this way links DeepStream and CUDA.
    native.cc_binary(
        name = "lib" + name + ".so",
        srcs = srcs + hdrs,
        tags = tags + [NVIDIA_ONLY_TAG],
        target_compatible_with = target_compatible_with + NVIDIA_ONLY,
        visibility = visibility,
        deps = cuda_dependencies(name, deps + [
            "@deepstream//:deepstream_lib",
            "@gstreamer",
            "@yaml-cpp",
            "//toolchains/jetson:cuda_runtime",
            "@local_cuda//:cuda",
        ]),
        copts=[
          "-fPIC",
        ] + copts,
        linkopts = linkopts + ["-Wl,-no-undefined"],
        linkshared = True,
        **kwargs
    )
