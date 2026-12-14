load("@gst_plugin_dev//bazel:deepstream_mux.bzl", "DEMUX_RENAMES", "MUX_RENAMES", "SDK_COPIES", "sdk_mux_sources")
load("@rules_cc//cc:defs.bzl", "cc_library")

INCLUDE_PREFIX = "deepstream"

# DeepStream 9.1.1 moved public headers out of sources/. Older desktop SDKs
# and Jetson still use sources/includes; preserve the same include spellings.
SDK_INCLUDE_ROOT = "includes" if glob(["includes/nvdsmeta.h"], allow_empty = True) else "sources/includes"

config_setting(
    name = "jetson",
    constraint_values = ["@platforms//cpu:aarch64"],
    values = {"define": "target_platform=jetson"},
)

config_setting(
    name = "arm64-sbsa",
    values = {"define": "target_platform=arm64"},
)

config_setting(
    name = "aarch64-linux-gnu",
    constraint_values = ["@platforms//cpu:aarch64"],
)

config_setting(
    name = "x86_64-linux-gnu",
    constraint_values = ["@platforms//cpu:x86_64"],
)

cc_library(
    name = "deepstream_lib",
    additional_linker_inputs = select({
        # The legacy Jetson SDK uses absolute sysroot-internal symlinks for
        # these libraries; the cross-toolchain supplies their search paths.
        ":jetson": [],
        "//conditions:default": glob(["lib/*.so"], allow_empty = True),
    }),
    hdrs = glob([
    ], allow_empty = True) + [
    ],
    linkopts = [
        # This repository's directory in the execution root, whatever Bazel names it.
        "-Lexternal/" + repo_name() + "/lib",
    ] + select({
        ":jetson": ["-L/opt/jetson-sysroot/opt/nvidia/deepstream/deepstream/lib"],
        "//conditions:default": [],
    }) + [
        "-l:libnvdsgst_meta.so",
        "-l:libnvbufsurface.so",
        # Inference plugins load their own base library. Linking it globally
        # interposes its incompatible gst_nvinfer_logger on DS 9.1 nvinfer.
        "-l:libnvdsgst_helper.so",
        "-l:libnvds_meta.so",
        "-l:libnvbufsurftransform.so",
        "-l:libnvdsgst_customhelper.so",
        "-l:libnvds_nvtxhelper.so",
        "-l:libnvdsgst_smartrecord.so",
        "-l:libnvds_utils.so",
        "-l:libnvds_logger.so",
        "-l:libnvds_msgbroker.so",
    ],
    visibility = ["//visibility:public"],
    deps = [
        ":deepstream_includes",
    ],
)

filegroup(
    name = "nvvideoconvert_plugin",
    srcs = ["lib/gst-plugins/libgstnvvideoconvert.so"],
    visibility = ["//visibility:public"],
)

cc_library(
    name = "deepstream_includes",
    srcs = [],
    hdrs = glob([
        SDK_INCLUDE_ROOT + "/**/*.h*",
    ], allow_empty = True),
    include_prefix = "deepstream/sources/includes",
    includes = [
        SDK_INCLUDE_ROOT,
        SDK_INCLUDE_ROOT + "/nvdsinferserver",
    ],
    strip_include_prefix = SDK_INCLUDE_ROOT,
    visibility = ["//visibility:public"],
    deps = [
    ],
)

cc_library(
    name = "nvdsinfer",
    hdrs = glob([
        "sources/libs/nvdsinfer/*.h",
    ], allow_empty = True) + [
        # "nvdsinfer_context_impl.h",
    ],
    copts = [
    ],
    includes = [
        "sources/libs/nvdsinfer",
    ],
    linkopts = [
        "-lnvinfer_plugin",
        "-lnvinfer",
        "-lnvonnxparser",
    ],
    visibility = ["//visibility:public"],
    deps = [
        # "@deepstream//sources:deepstream_includes",
        ":deepstream_includes",
        "@gst_plugin_dev//toolchains/jetson:cuda_runtime",
    ],
)

# DeepStream's new nvstreammux uses a wall-clock partial-batch timeout. That is
# appropriate for live analytics but can silently split an exact stereo pair
# after a file/chapter transition. Build a private, statically registered mux
# from the SDK source with deadline flushing disabled and event/state waits
# fixed for arbitrary recorded input counts. The generated
# copies keep the SDK installation and Jetson sysroot immutable.
#
# One step makes every patched copy, for the mux here and for the demux
# further down. It is the step the ROCm build runs on the pinned sources
# (@gst_plugin_dev//third_party/deepstream): the pin's MANIFEST lists the
# patches, what each applies to and their order, so the two builds cannot come
# to apply different ones. Each copy a patch changed says so in its first line.
sdk_mux_sources(
    name = "hstream_mux_sources",
    repository = "@gst_plugin_dev",
)

cc_library(
    name = "hstream_lossless_nvstreammux_backend",
    srcs = [copy for copy in SDK_COPIES.values() if copy.startswith("hstream_lossless_nvstreammux_backend/")],
    hdrs = glob([
        "sources/libs/nvstreammux/include/*.h",
    ], allow_empty = True),
    copts = [
        "-fPIC",
        "-std=c++17",
        "-Wno-deprecated-declarations",
    ],
    includes = [
        "sources/libs/nvstreammux",
        "sources/libs/nvstreammux/include",
    ],
    linkopts = ["-luuid"],
    linkstatic = True,
    deps = [
        ":deepstream_includes",
        "@glib",
        "@json_glib",
        "@yaml-cpp",
    ],
)

# The replacement mux is format-preserving, but NVIDIA's public pad template
# omits P010 even though the batching backend carries its NvBufSurface without
# conversion. HStream's recorded-input mux adds that caps declaration so 10-bit
# decode can remain P010 until the post-mux GPU conversion into RGB10A2.
cc_library(
    name = "hstream_lossless_nvstreammux_impl",
    srcs = [
        "@gst_plugin_dev//src/apps/apps-common:HStreamLosslessMux.cpp",
        "sources/gst-plugins/gst-nvmultistream2/GstNvStreamMuxCtx.cpp",
        "sources/gst-plugins/gst-nvmultistream2/gstnvbufaudio.cpp",
        "gstnvstreammux_hstream.cpp",
        "sources/gst-plugins/gst-nvmultistream2/gstnvstreammux_audio.cpp",
        "sources/gst-plugins/gst-nvmultistream2/gstnvstreammux_ntp.cpp",
        "sources/gst-plugins/gst-nvmultistream2/gstnvstreammux_pads.cpp",
        "sources/gst-plugins/gst-nvmultistream2/gstnvstreampad.cpp",
        "sources/gst-plugins/gst-nvmultistream2/gstnvtimesynch.cpp",
    ],
    hdrs = glob([
        "sources/gst-plugins/gst-nvmultistream2/*.h",
    ], allow_empty = True),
    copts = [
        "-fPIC",
        "-std=c++17",
        "-Wno-deprecated-declarations",
        "-Wno-error=deprecated-declarations",
    ] + ["-D" + name for name in MUX_RENAMES],
    includes = [
        "sources/gst-plugins/gst-nvmultistream2",
        "sources/libs/nvstreammux",
        "sources/libs/nvstreammux/include",
    ],
    linkopts = select({
        ":jetson": ["-L/opt/jetson-sysroot/opt/nvidia/deepstream/deepstream/lib"],
        ":arm64-sbsa": ["-L/opt/nvidia/deepstream/deepstream/lib"],
        ":aarch64-linux-gnu": ["-L/opt/nvidia/deepstream/deepstream/lib"],
        ":x86_64-linux-gnu": ["-L/opt/nvidia/deepstream/deepstream/lib"],
        "//conditions:default": [],
    }) + [
        "-ldl",
        "-lpthread",
        "-lm",
        "-lnvdsgst_helper",
        "-lnvdsgst_meta",
        "-lnvds_meta",
        "-lnvbufsurface",
        "-lnvbufsurftransform",
        "-lnvds_nvtxhelper",
        "-lnvdsbufferpool",
    ],
    visibility = ["//visibility:public"],
    linkstatic = True,
    deps = [
        ":deepstream_includes",
        ":deepstream_lib",
        ":hstream_lossless_nvstreammux_backend",
        "@local_cuda//:cuda_headers",
        "@gst_plugin_dev//toolchains/jetson:cuda_runtime",
        "@gstreamer",
        "@yaml-cpp",
    ],
)

# The hardware video encoders consume one frame per GstBuffer, while the
# stitched canvas remains in a batched NvBufSurface so it can preserve every
# synchronized pair. Build a private zero-copy demux from the SDK source and
# extend its otherwise format-agnostic pad templates to accept Main10 P010.
cc_library(
    name = "hstream_batch_demux_impl",
    srcs = [
        "@gst_plugin_dev//src/apps/apps-common:HStreamBatchDemux.cpp",
        "gstnvstreamdemux_hstream.cpp",
    ],
    hdrs = glob([
        "sources/gst-plugins/gst-nvmultistream2/*.h",
        "sources/libs/nvstreammux/include/*.h",
    ], allow_empty = True),
    copts = [
        "-fPIC",
        "-std=c++17",
        "-Wno-deprecated-declarations",
        "-Wno-error=deprecated-declarations",
    ] + ["-D" + name for name in DEMUX_RENAMES],
    includes = [
        "sources/gst-plugins/gst-nvmultistream2",
        "sources/libs/nvstreammux/include",
    ],
    linkopts = select({
        ":jetson": ["-L/opt/jetson-sysroot/opt/nvidia/deepstream/deepstream/lib"],
        ":arm64-sbsa": ["-L/opt/nvidia/deepstream/deepstream/lib"],
        ":aarch64-linux-gnu": ["-L/opt/nvidia/deepstream/deepstream/lib"],
        ":x86_64-linux-gnu": ["-L/opt/nvidia/deepstream/deepstream/lib"],
        "//conditions:default": [],
    }) + [
        "-lnvdsgst_helper",
        "-lnvdsgst_meta",
        "-lnvds_meta",
        "-lnvbufsurface",
    ],
    visibility = ["//visibility:public"],
    linkstatic = True,
    deps = [
        ":deepstream_includes",
        ":deepstream_lib",
        "@gstreamer//:gstreamer",
    ],
)

# Explicit pool dependency for filters that own bounded NVMM output surfaces.
cc_library(
    name = "nvds_buffer_pool",
    linkopts = select({
        ":jetson": ["-L/opt/jetson-sysroot/usr/lib/aarch64-linux-gnu/nvidia", "-lnvdsbufferpool"],
        "//conditions:default": ["-L/opt/nvidia/deepstream/deepstream/lib",
            "-lnvdsbufferpool"],
    }),
    additional_linker_inputs = select({":jetson": [], "//conditions:default": glob(["lib/*bufferpool.so"], allow_empty = True)}),
    visibility = ["//visibility:public"],
    deps = [":deepstream_lib"],
)
