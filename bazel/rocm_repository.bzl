"""Discover the optional native HIP SDK without changing CUDA toolchains."""

_MIGRAPHX_BUILD = """
cc_library(
    name = "migraphx",
    hdrs = glob(["migraphx/include/migraphx/**"]),
    includes = ["migraphx/include"],
    linkopts = %r,
    deps = [":migraphx_c", ":runtime"],
)
cc_import(name = "migraphx_c", shared_library = "migraphx/lib/libmigraphx_c.so")
"""

# The generated build file's rules: Bazel 9 has none built in.
_RULES_LOAD = 'load("@rules_cc//cc:defs.bzl", "cc_import", "cc_library")\n'

# Reported when the SDK has HIP but not MIGraphX. The rule carries its own
# message rather than failing the fetch: an SDK without MIGraphX still builds
# the shared kernels, and `make amd-kernels` must keep working there.
_MIGRAPHX_MISSING_LOAD = 'load(":migraphx_missing.bzl", "migraphx_missing")\n'

_MIGRAPHX_MISSING_BUILD = """
migraphx_missing(name = "migraphx")
migraphx_missing(name = "migraphx_c")
"""

_MIGRAPHX_MISSING_RULE = """\
def _migraphx_missing_impl(_ctx):
    fail({message})

migraphx_missing = rule(implementation = _migraphx_missing_impl)
"""

def _quote(value):
    # Spell the literal directly. repr() renders a control character in a path
    # as a \x escape, which Bazel's lexer rejects when it loads the file.
    escaped = value.replace("\\", "\\\\").replace("\"", "\\\"")
    return "\"" + escaped.replace("\n", "\\n").replace("\r", "\\r") + "\""

# The trees of the SDK's include directory that hold HIP's headers. :runtime
# declares them, and the compiler wrapper names a directory that holds these
# and nothing else of the SDK's.
_HIP_HEADER_TREES = ["hip", "hiprand"]

# What the wrapper does before it runs the compiler: find that directory beside
# its own file, through whatever links it was run by, and refuse to compile
# without it. A copy of the wrapper has no such directory beside it, and would
# otherwise compile with the compiler's own search order alone.
_WRAPPER_HEADERS = """\
headers=$(dirname "$(readlink -f "$0")")/hip_headers
if [ ! -d "$headers" ]; then
  echo "$0: HIP's headers are not at $headers. Run the wrapper the repository rule wrote, or a link to it." >&2
  exit 1
fi
"""

def _sdk_linkopts(directory):
    lib = directory.replace("'", "'\\''")
    return ["'-Wl,-rpath-link," + lib + "'", "'-Wl,-rpath," + lib + "'"]

def _resolve_migraphx_root(ctx, root):
    configured = ctx.os.environ.get("MIGRAPHX_PATH")
    if configured:
        return configured
    if ctx.path(root + "/lib/libmigraphx_c.so").exists:
        return root

    # AMD packages install core-<major>.<minor> and extras-<major> as siblings.
    # Resolve bin first because /opt/rocm/bin may be managed by alternatives.
    core = ctx.path(root + "/bin").realpath.dirname
    if core.basename.startswith("core-"):
        major = core.basename[len("core-"):].split(".")[0]
        extras = core.dirname.get_child("extras-" + major)
        if extras.get_child("lib").get_child("libmigraphx_c.so").exists:
            return str(extras)
    return root

def _migraphx_build(ctx, root):
    # MIGraphX is packaged separately from the HIP runtime, so the SDK that
    # answered the hipcc probe above can still be missing it entirely. Without
    # this, cc_import's absent shared library surfaces as a SolibSymlink action
    # failure naming neither MIGraphX nor the SDK it was expected in.
    migraphx_root = _resolve_migraphx_root(ctx, root)
    required = [
        migraphx_root + "/lib/libmigraphx_c.so",
        migraphx_root + "/include/migraphx/migraphx.hpp",
    ]
    missing = [path for path in required if not ctx.path(path).exists]
    if missing:
        ctx.file("migraphx_missing.bzl", _MIGRAPHX_MISSING_RULE.format(
            message = _quote(
                "MIGraphX inference targets need the MIGraphX SDK, which is missing from " +
                migraphx_root + ": " + ", ".join(missing) + ". Install the MIGraphX " +
                "runtime and development packages of that ROCm release, or point " +
                "--repo_env=MIGRAPHX_PATH at an installation that has them. HIP-only " +
                "targets such as //src/libs/gpu:portable_gpu_tests do not need MIGraphX.",
            ),
        ))
        return struct(prologue = _MIGRAPHX_MISSING_LOAD, targets = _MIGRAPHX_MISSING_BUILD)

    # Keep MIGraphX in its own tree: an extras root is a separate prefix, and
    # overlaying it on the core include/lib symlinks would hide either SDK.
    for directory in ["include", "lib"]:
        ctx.symlink(ctx.path(migraphx_root + "/" + directory), "migraphx/" + directory)
    linkopts = _sdk_linkopts(migraphx_root + "/lib")

    # AMD extras ship the C++ libraries used by the C API in a nested directory.
    if ctx.path(migraphx_root + "/lib/migraphx/lib").exists:
        linkopts += _sdk_linkopts(migraphx_root + "/lib/migraphx/lib")
    return struct(prologue = "", targets = _MIGRAPHX_BUILD % (linkopts,))

def _impl(ctx):
    root = ctx.os.environ.get("ROCM_PATH", "/opt/rocm")
    if not ctx.path(root + "/bin/hipcc").exists:
        fail("HIP targets require ROCm with bin/hipcc; set --repo_env=ROCM_PATH=/path/to/rocm")
    if root == "/opt/rocm":
        # Pin the packaged core release instead of embedding movable alternatives.
        core = ctx.path(root + "/bin").realpath.dirname
        if core.basename.startswith("core-") and ctx.path(root + "/lib").realpath == core.get_child("lib"):
            root = str(core)
    version = ctx.execute([root + "/bin/hipcc", "--version"], environment = {"HIP_PLATFORM": "amd"})
    if version.return_code:
        fail("Cannot execute ROCm hipcc: " + version.stderr)
    configured = ctx.os.environ.get("HSTREAM_AMDGPU_TARGETS", "")
    if configured:
        targets = configured.split(",")
    else:
        detected = ctx.execute([root + "/bin/rocm_agent_enumerator", "-name"])
        targets = [
            value.strip()
            for value in detected.stdout.splitlines()
            if value.startswith("gfx") and value != "gfx000" and "-generic" not in value
        ]
    if not targets:
        fail("No AMD GPU target found; set --repo_env=HSTREAM_AMDGPU_TARGETS=gfx1200 (or your GPU architecture)")
    for target in targets:
        if (not target.startswith("gfx") or len(target) < 5 or
            any([c not in "0123456789abcdef" for c in target[3:].elems()])):
            fail("Invalid HSTREAM_AMDGPU_TARGETS architecture: " + target)
    targets = sorted({target: True for target in targets}.keys())

    # HIP's headers by themselves, for the wrapper below. Clang searches the
    # SDK's include directory after the system's (-idirafter). Without these, a
    # kernel whose rule names no SDK directory, as the genrules of the pinned
    # hm-cupano and jetson-utils do not, would include the HIP headers of a
    # distribution package in /usr/include (Ubuntu's libamdhip64-dev) where
    # there is one. The rest of the SDK's include directory keeps the place
    # Clang gives it.
    for tree in _HIP_HEADER_TREES:
        ctx.symlink(root + "/include/" + tree, "hip_headers/" + tree)

    # Record target and SDK identity in the action's tool input. Depending on
    # hipcc's implicit device detection would incorrectly reuse cached objects
    # after a GPU change. Cross-machine builds can supply explicit architectures.
    #
    # The wrapper finds the headers from its own place and not by a path written
    # here: its text is then the same in every output base, and a disk cache
    # goes on serving one checkout what another compiled through it. Their
    # directory follows the caller's arguments, and so the -isystem directories
    # among them.
    ctx.file(
        "hipcc-wrapper",
        "#!/bin/sh\n" + "\n".join(["# " + line for line in version.stdout.splitlines()]) +
        "\nexport HIP_PLATFORM=amd\n" + _WRAPPER_HEADERS +
        "exec '" + root.replace("'", "'\\''") + "/bin/hipcc' " +
        " ".join(["--offload-arch=" + target for target in targets]) + ' "$@" -isystem "$headers"\n',
        executable = True,
    )
    for directory in ["include", "lib", "bin", "llvm", "amdgcn"]:
        if ctx.path(root + "/" + directory).exists:
            ctx.symlink(root + "/" + directory, directory)
    migraphx = _migraphx_build(ctx, root)
    common = """
package(default_visibility = ["//visibility:public"], features = ["system_include_paths"])
exports_files(["hipcc-wrapper"])
filegroup(name = "hipcc", srcs = ["hipcc-wrapper"])
alias(name = "rocm_sdk_core", actual = ":runtime")
alias(name = "hip_runtime", actual = ":runtime")
cc_library(
    name = "runtime",
    hdrs = glob(%r),
    includes = ["include"],
    defines = ["__HIP_PLATFORM_AMD__", "HSTREAM_USE_HIP"],
    linkopts = %r,
    deps = [":amdhip64"],
)
cc_import(name = "amdhip64", shared_library = "lib/libamdhip64.so")
""" % (["include/" + tree + "/**" for tree in _HIP_HEADER_TREES], _sdk_linkopts(root + "/lib"))
    ctx.file("BUILD.bazel", _RULES_LOAD + migraphx.prologue + common + migraphx.targets)

rocm_repository = repository_rule(
    implementation = _impl,
    environ = ["ROCM_PATH", "MIGRAPHX_PATH", "HSTREAM_AMDGPU_TARGETS"],
    local = True,
)
