load("@rules_cc//cc:defs.bzl", "cc_library")

# The headers of an installed library are system headers: -isystem, as before
# Bazel 9 made a target's `includes` plain -I.
package(features = ["system_include_paths"])

cc_library(
    name = "vaapi",
    hdrs = glob(["include/va/*.h"], allow_empty = True),
    includes = ["include"],
    linkopts = ["-lva"],
    visibility = ["//visibility:public"],
)
