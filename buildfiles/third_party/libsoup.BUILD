load(":version.bzl", "SOUP_SONAME")
load("@rules_cc//cc:defs.bzl", "cc_library")

# The headers of an installed library are system headers: -isystem, as before
# Bazel 9 made a target's `includes` plain -I.
package(features = ["system_include_paths"])

cc_library(
    name = "libsoup",
    # Anchor both wildcards below a literal directory. "include" is whatever
    # HSTREAM_LIBSOUP_INCLUDE_DIR or the detected libsoup-N.N resolves to, so a
    # leading "**" would walk whatever that turns out to be.
    hdrs = glob([
        "include/libsoup/**/*.h*",
        "nlohmann/**/*.h*",
    ], allow_empty = True),
    includes = [
        "include",
        "nlohmann",
    ],
    # No explicit -L: the multiarch directory is already a default linker
    # search path (and the Jetson toolchain supplies its sysroot equivalent).
    # Naming it here only hoisted /usr/lib/<triple> above every later -L,
    # including DeepStream's, which let stray copies of libnvbufsurface.so
    # and libnvbufsurftransform.so in /usr win over the installed SDK.
    linkopts = [
        "-l:" + SOUP_SONAME,
        # libsoup 3's TLS setup uses GIO certificate objects directly.
        "-lgio-2.0",
    ],
    visibility = ["//visibility:public"],
    deps = [
        "@glib",
        "@json_glib",
    ],
)
