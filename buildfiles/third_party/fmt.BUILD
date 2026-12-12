load("@rules_cc//cc:defs.bzl", "cc_library")

# A third-party library's headers are system headers: -isystem, as before
# Bazel 9 made a target's `includes` plain -I.
package(features = ["system_include_paths"])

cc_library(
    name = "fmt",
    hdrs = glob([
        "include/fmt/*.h",
        "include/fmt/**/*.h",
    ]),
    includes = [
        "include",
    ],
    copts = [
        "-DFMT_HEADER_ONLY",
    ],
    visibility = ["//visibility:public"],
)

