"""Assemble native ONNX Runtime GPU SDKs from pinned upstream packages.

Only the C API and CUDA provider libraries are exposed; no managed/Python
bindings or TensorRT provider enter the runtime.
"""

def _session_headers(ctx, source, extra):
    for header in extra + [
        "onnxruntime_c_api.h",
        "onnxruntime_cxx_api.h",
        "onnxruntime_cxx_inline.h",
        "onnxruntime_env_config_keys.h",
        "onnxruntime_ep_c_api.h",
        "onnxruntime_ep_device_ep_metadata_keys.h",
        "onnxruntime_error_code.h",
        "onnxruntime_experimental_c_api.h",
        "onnxruntime_experimental_c_api.inc",
        "onnxruntime_experimental_cxx_api.h",
        "onnxruntime_float16.h",
        "onnxruntime_lite_custom_op.h",
        "onnxruntime_run_options_config_keys.h",
        "onnxruntime_session_options_config_keys.h",
    ]:
        ctx.symlink(source + "/" + header, "include/" + header)

def _jetson_headers(ctx):
    # Prefer the original release, including verified copies in Bazel's repository cache.
    archive = "release-headers.tgz"
    release = ctx.download(url = ctx.attr.headers_url, output = archive, sha256 = ctx.attr.headers_sha256, allow_fail = True)
    if release.success:
        ctx.extract(archive, stripPrefix = ctx.attr.headers_strip_prefix)
        ctx.delete(archive)
        return

    # The fallback is the release's GIT_COMMIT_ID. Extract only its core header
    # tree, and expose the 19 files in the Linux SDK at their original paths.
    ctx.download_and_extract(
        url = ctx.attr.headers_source_url,
        sha256 = ctx.attr.headers_source_sha256,
        stripPrefix = ctx.attr.headers_source_strip_prefix,
        output = "sdk_source",
    )
    _session_headers(ctx, "sdk_source/session", ["onnxruntime_type_conversion.h"])
    ctx.symlink("sdk_source/providers/cpu/cpu_provider_factory.h", "include/cpu_provider_factory.h")
    ctx.symlink("sdk_source/framework/provider_options.h", "include/provider_options.h")
    for header in ["custom_op_context.h", "resource.h"]:
        ctx.symlink("sdk_source/providers/" + header, "include/core/providers/" + header)

def _arm64_impl(ctx):
    if ctx.attr.headers_source_url:
        _jetson_headers(ctx)
    else:
        ctx.download_and_extract(
            url = ctx.attr.headers_url,
            sha256 = ctx.attr.headers_sha256,
            stripPrefix = ctx.attr.headers_strip_prefix,
        )
    # Release SDK archives place the public headers directly in include/.
    # Source archives retain the upstream session subdirectory, so expose the
    # same SDK layout without changing downstream include directives.
    if ctx.attr.headers_subdir:
        _session_headers(ctx, ctx.attr.headers_subdir, [
            "experimental_onnxruntime_cxx_api.h",
            "experimental_onnxruntime_cxx_inline.h",
        ])
    ctx.download_and_extract(
        url = ctx.attr.wheel_url,
        sha256 = ctx.attr.wheel_sha256,
        type = "zip",
        output = "wheel",
    )
    ctx.delete("lib")
    native = "wheel/onnxruntime/capi/"
    runtime = "libonnxruntime.so." + ctx.attr.version
    for library in [runtime, "libonnxruntime_providers_cuda.so", "libonnxruntime_providers_shared.so"]:
        ctx.symlink(native + library, "lib/" + library)
    ctx.symlink("lib/" + runtime, "lib/libonnxruntime.so.1")
    ctx.symlink("lib/" + runtime, "lib/libonnxruntime.so")
    # Use the notices accompanying the binary, and expose its actual version
    # to packaging.
    for notice in ["LICENSE", "ThirdPartyNotices.txt"]:
        ctx.delete(notice)
        ctx.symlink("wheel/onnxruntime/" + notice, notice)
    ctx.file("VERSION_NUMBER", ctx.attr.version + "\n")
    ctx.symlink(ctx.attr.build_file, "BUILD.bazel")

onnxruntime_gpu_arm64_repository = repository_rule(
    implementation = _arm64_impl,
    attrs = {
        "version": attr.string(mandatory = True),
        "headers_version": attr.string(mandatory = True),
        "headers_strip_prefix": attr.string(mandatory = True),
        "headers_subdir": attr.string(default = ""),
        "headers_source_url": attr.string(),
        "headers_source_sha256": attr.string(),
        "headers_source_strip_prefix": attr.string(),
        "headers_url": attr.string(mandatory = True),
        "headers_sha256": attr.string(mandatory = True),
        "wheel_url": attr.string(mandatory = True),
        "wheel_sha256": attr.string(mandatory = True),
        "build_file": attr.label(mandatory = True, allow_single_file = True),
    },
)

def _x86_64_impl(ctx):
    ctx.download_and_extract(
        url = ctx.attr.package_url,
        integrity = ctx.attr.package_integrity,
        type = "zip",
        output = "package",
    )
    ctx.symlink("package/buildTransitive/native/include", "include")
    native = "package/runtimes/linux-x64/native/"
    runtime = "libonnxruntime.so." + ctx.attr.version
    for library in ["libonnxruntime_providers_cuda.so", "libonnxruntime_providers_shared.so"]:
        ctx.symlink(native + library, "lib/" + library)
    copy = ctx.execute(["cp", native + "libonnxruntime.so", "lib/" + runtime])
    if copy.return_code:
        fail("Failed to materialize the versioned ONNX Runtime library: " + copy.stderr)
    ctx.symlink("lib/" + runtime, "lib/libonnxruntime.so.1")
    ctx.symlink("lib/" + runtime, "lib/libonnxruntime.so")
    for notice in ["LICENSE", "ThirdPartyNotices.txt"]:
        ctx.symlink("package/" + notice, notice)
    ctx.file("VERSION_NUMBER", ctx.attr.version + "\n")
    ctx.symlink(ctx.attr.build_file, "BUILD.bazel")

onnxruntime_gpu_x86_64_repository = repository_rule(
    implementation = _x86_64_impl,
    attrs = {
        "version": attr.string(mandatory = True),
        "package_url": attr.string(mandatory = True),
        "package_integrity": attr.string(mandatory = True),
        "build_file": attr.label(mandatory = True, allow_single_file = True),
    },
)
