"""Compile shared HStream kernels with NVCC or native HIP.

HIP is opt-in. Headers and defines come from the same CcInfo dependencies as
host translation units; no generated copies of source or include trees.

A HIP kernel is compiled in the sandbox, where the only files of the checkout
are the ones its target and what that depends on declare. bazel/licence.bzl
reads those files and relies on a kernel reaching no others. Each compilation
checks that for itself before the compiler starts, and fails anywhere else,
however it came to run there: a strategy given on the command line, a mark on
the rule, Bazel's own fallback. It does not look for what a build mounts into
its sandbox itself, with `--sandbox_add_mount_pair`: a kernel would have to
name that mount to read from it. The compiler's dependency file would not show
what a kernel read: a HIP compilation is a pass for the device and a pass for
the host, and the file it leaves is the host pass's. `build:rocm` asks for the
sandbox for these compilations by name, so that a build given another strategy
for the rest still compiles its kernels.
"""

load("@rules_cuda//cuda:defs.bzl", "cuda_library")
load(":backend.bzl", "AMD_ONLY", "AMD_ONLY_TAG", "NVIDIA_ONLY", "NVIDIA_ONLY_TAG")
load("@rules_cc//cc:defs.bzl", "cc_library")
load("@rules_cc//cc/common:cc_common.bzl", "cc_common")
load("@rules_cc//cc/common:cc_info.bzl", "CcInfo")

# What a kernel's compilation runs: its check, then the compiler with the arguments that follow.
# The BUILD file of the kernel's package is a file of the checkout that no kernel declares. Where it
# is to be found from the directory the compilation runs in, at the path it has in Bazel's execution
# root, so is every other undeclared file.
_HELD_TO_DECLARED_FILES = """
if [ -e "$1" ]; then
  echo "error: $2 would be compiled where it can read files that its target does not declare: $1 is there." >&2
  echo "A HIP kernel is compiled in Bazel's sandbox. bazel/gpu_library.bzl says why." >&2
  exit 1
fi
shift 2
exec "$@"
"""

def _hip_objects_impl(ctx):
    # As a BUILD file writes it: Bazel puts "@@" before a label of this repository.
    label = str(ctx.label)
    label = label.lstrip("@") if label.lstrip("@").startswith("//") else label

    # From the execution root: Bazel gives the path from the root of the kernel's own repository.
    build_file = ctx.build_file_path
    if ctx.label.workspace_root:
        build_file = ctx.label.workspace_root + "/" + build_file
    contexts = [dep[CcInfo].compilation_context for dep in ctx.attr.deps]
    merged = cc_common.merge_compilation_contexts(compilation_contexts = contexts)
    objects = []
    for src in ctx.files.srcs:
        obj = ctx.actions.declare_file(ctx.label.name + "/" + src.basename + ".o")
        args = ctx.actions.args()
        args.add_all(["-x", "hip", "-std=c++17", "-fPIC", "-c"])
        if ctx.var["COMPILATION_MODE"] == "dbg":
            # The sandbox is gone when the compilation ends. Debug information names the
            # directory a debugger is started in, as that of Bazel's C++ objects does.
            args.add_all(["-O0", "-g", "-fdebug-compilation-dir=/proc/self/cwd"])
        else:
            args.add("-O2")
        args.add_all(ctx.attr.copts)
        args.add_all(merged.defines, format_each = "-D%s")
        args.add_all(merged.includes, format_each = "-I%s")
        args.add_all(merged.quote_includes, before_each = "-iquote")
        args.add_all(merged.system_includes, before_each = "-isystem")
        args.add_all(["-I.", "-I" + ctx.bin_dir.path])
        args.add(src)
        args.add("-o", obj)
        ctx.actions.run_shell(
            command = _HELD_TO_DECLARED_FILES,
            arguments = [build_file, label, ctx.executable._hipcc.path, args],
            tools = [ctx.executable._hipcc],
            inputs = depset([src], transitive = [merged.headers]),
            outputs = [obj],
            mnemonic = "HipCompile",
            # The compiler is the installed SDK's and is not an input, so what it makes is this
            # host's: it is not made on another, and not kept in a cache that another could read.
            execution_requirements = {"no-cache": "1", "no-remote": "1"},
            use_default_shell_env = True,
        )
        objects.append(obj)
    return [DefaultInfo(files = depset(objects))]

_hip_objects = rule(
    implementation = _hip_objects_impl,
    attrs = {
        "srcs": attr.label_list(allow_files = [".cu"]),
        "deps": attr.label_list(providers = [CcInfo]),
        "copts": attr.string_list(),
        "_hipcc": attr.label(
            default = "@hstream_rocm//:hipcc-wrapper",
            executable = True,
            cfg = "exec",
            allow_single_file = True,
        ),
    },
)

def gpu_library(name, srcs, deps = [], visibility = None, amd_only = False, nvcc_copts = [], hip_copts = []):
    """A GPU library whose source uses hstream/src/libs/gpu/Runtime.h.

    Args:
      name: the library's name, an alias for the half the build's backend has.
      srcs: the kernel sources.
      deps: what they include.
      visibility: who may depend on the alias.
      amd_only: the kernel is one only the AMD build has. It gets no NVCC half.
      nvcc_copts: options for nvcc alone. A kernel that was NVIDIA's before it
        was shared keeps the ones its rule gave, so that nvcc makes of it what
        it made.
      hip_copts: options for the HIP compiler alone.
    """
    if amd_only:
        native.alias(
            name = name,
            actual = ":" + name + "_hip",
            tags = [AMD_ONLY_TAG],
            target_compatible_with = AMD_ONLY,
            visibility = visibility,
        )
    else:
        cuda_library(
            name = name + "_nvcc",
            srcs = srcs,
            copts = nvcc_copts,
            deps = deps,
            tags = ["manual", NVIDIA_ONLY_TAG],
            target_compatible_with = NVIDIA_ONLY,
        )
        native.alias(
            name = name,
            actual = select({"//:use_hip": ":" + name + "_hip", "//conditions:default": ":" + name + "_nvcc"}),
            visibility = visibility,
        )
    _hip_objects(
        name = name + "_hip_objects",
        srcs = srcs,
        copts = hip_copts,
        deps = deps,
        tags = ["manual", AMD_ONLY_TAG],
        target_compatible_with = AMD_ONLY,
    )
    cc_library(
        name = name + "_hip",
        srcs = [":" + name + "_hip_objects"],
        deps = deps,
        tags = ["manual", AMD_ONLY_TAG],
        target_compatible_with = AMD_ONLY,
    )
