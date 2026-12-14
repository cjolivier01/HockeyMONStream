load("@rules_cc//cc:defs.bzl", "cc_library")

# The headers of an installed library are system headers: -isystem, as before
# Bazel 9 made a target's `includes` plain -I.
package(features = ["system_include_paths"])

cc_library(
    name = "mesa_interop",
    hdrs = glob(["include/EGL/*.h", "include/GLES2/*.h", "include/KHR/*.h", "include/gbm.h"], allow_empty = True),
    includes = ["include"],
    linkopts = ["-lEGL", "-lGLESv2", "-lgbm", "-lva-drm"],
    visibility = ["//visibility:public"],
)

cc_library(
    name = "gstreamer_gl",
    hdrs = glob(["lib/x86_64-linux-gnu/gstreamer-1.0/include/gst/gl/*.h"], allow_empty = True),
    includes = ["lib/x86_64-linux-gnu/gstreamer-1.0/include"],
    linkopts = ["-lgstgl-1.0"],
    visibility = ["//visibility:public"],
    deps = ["@gstreamer"],
)
