load("@rules_cc//cc:defs.bzl", "cc_binary")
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
        portable = False,
        **kwargs):
    # Opt-in only: existing plugins keep their exact dependency wrapper and order.
    if portable:
        plugin_deps = deps + [
            "//src/libs/dsbase:deepstream",
            "@gstreamer",
            "@yaml-cpp",
            "//src/libs/gpu:runtime",
        ]
        plugin_tags = tags
        plugin_constraints = target_compatible_with
    else:
        plugin_deps = cuda_dependencies(name, deps + [
            "@deepstream//:deepstream_lib",
            "@gstreamer",
            "@yaml-cpp",
            "//toolchains/jetson:cuda_runtime",
            "@local_cuda//:cuda",
        ])
        plugin_tags = tags + [NVIDIA_ONLY_TAG]
        plugin_constraints = target_compatible_with + NVIDIA_ONLY
    cc_binary(
        name = "lib" + name + ".so",
        srcs = srcs + hdrs,
        tags = plugin_tags,
        target_compatible_with = plugin_constraints,
        visibility = visibility,
        deps = plugin_deps,
        copts=[
          "-fPIC",
        ] + copts,
        linkopts = linkopts + ["-Wl,-no-undefined"],
        linkshared = True,
        **kwargs
    )
