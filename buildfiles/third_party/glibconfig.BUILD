load("@rules_cc//cc:defs.bzl", "cc_library")

# The headers of an installed library are system headers: -isystem, as before
# Bazel 9 made a target's `includes` plain -I.
package(features = ["system_include_paths"])

cc_library (
  name="glibconfig",
  hdrs=["glibconfig.h"],
  includes=["."],
  visibility = ["//visibility:public"],
)
