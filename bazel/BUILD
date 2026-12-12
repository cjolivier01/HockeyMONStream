load(":cuda_dependencies.bzl", "cuda_dependencies")
load("//bazel:backend.bzl", "NVIDIA_ONLY")
load("@rules_cc//cc:defs.bzl", "cc_test")
load("@rules_python//python:defs.bzl", "py_test")

# Loaded by the pin's build file and by the installed SDK's, and read by
# scripts/sync_deepstream_sources.py --check.
exports_files([
    "backend.bzl",
    "deepstream_mux.bzl",
])

cc_test(
    name = "cuda_dependencies_test",
    tags = ["nvidia-only"],
    target_compatible_with = NVIDIA_ONLY,
    size = "small",
    srcs = ["CudaDependenciesTest.cpp"],
    deps = cuda_dependencies(
        "cuda_dependencies_test",
        [
            "//src/libs/gpu:runtime",
            "@hm-cupano//src/cuda:cuda_types",
            "@jetson-utils//cuda:cuda_lib_headers",
        ],
        testonly = True,
    ),
)

py_test(
    name = "tensorrt_sdk_repository_test",
    size = "small",
    srcs = ["player_tensorrt_sdk_repository_test.py"],
    data = [
        "player_tensorrt_sdk_repository.bzl",
        "tensorrt_sdk_common.bzl",
        "tensorrt_sdk_repository.bzl",
    ],
    main = "player_tensorrt_sdk_repository_test.py",
)

py_test(
    name = "rocm_repository_test",
    size = "small",
    srcs = ["rocm_repository_test.py"],
    data = ["rocm_repository.bzl"],
    main = "rocm_repository_test.py",
)
