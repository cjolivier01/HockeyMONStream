
load("@rules_cc//cc:defs.bzl", "cc_library")

# A third-party library's headers are system headers: -isystem, as before
# Bazel 9 made a target's `includes` plain -I.
package(features = ["system_include_paths"])

cc_library(
    name = "yaml-cpp",
    hdrs = glob(["include/yaml-cpp/**/*.h"]),
    srcs = glob(["src/**/*.h", "src/**/*.cpp"]),
    # Some yaml-cpp versions assume uint16_t is already available; force the include for robustness.
    copts = ["-g", "-include", "cstdint"],
    includes = ["include"],
    visibility = ["//visibility:public"],
)
