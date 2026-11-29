#!/usr/bin/env python3
"""What scripts/check_target_kinds.py makes of what Bazel tells it, on made-up workspaces: no Bazel is run."""

import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import check_target_kinds  # noqa: E402

# A workspace with one rule of each kind, an alias over the two halves of a kernel, and a suite.
KINDS = {
    "//a:portable": "cc_library",
    "//a:portable_test": "cc_test",
    "//a:nvidia": "cc_library",
    "//a:nvidia_test": "cc_test",
    "//a:amd": "cc_library",
    "//a:kernel": "alias",
    "//a:kernel_nvcc": "cuda_library",
    "//a:kernel_hip": "cc_library",
    "//a:tests": "test_suite",
}
TAGGED = {"nvidia": {"//a:nvidia", "//a:nvidia_test", "//a:kernel_nvcc"}, "amd": {"//a:amd", "//a:kernel_hip"}}
NVIDIA, AMD = sorted(TAGGED["nvidia"]), sorted(TAGGED["amd"])
PORTABLE = ["//a:portable", "//a:portable_test"]


def made_of(compatible, incompatible, beside=()):
    """What Bazel reports: these compatible, these incompatible, these configured for CUDA beside the build."""
    return [(label, "compatible", False) for label in compatible] + [(label, "incompatible", False) for label in incompatible] + [(label, "compatible", True) for label in beside]


ROCM = made_of(PORTABLE + AMD, NVIDIA)
CUDA = made_of(PORTABLE + NVIDIA, AMD)


def main():
    failures = []

    def expect(name, configuration, kinds, tagged, configured, wanted):
        found = check_target_kinds.problems(configuration, kinds, tagged, configured)
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    def without(configured, *labels):
        return [entry for entry in configured if entry[0] not in labels]

    def moved(configured, label, state):
        return [(name, state if name == label else was, beside) for name, was, beside in configured]

    def tagged(**changes):
        return {name: (TAGGED[name] | set(changes.get(f"more_{name}", ()))) - set(changes.get(f"less_{name}", ())) for name in TAGGED}

    expect("a ROCm build that leaves out what is NVIDIA's", "rocm", KINDS, TAGGED, ROCM, [])
    expect("a CUDA build that leaves out what is AMD's", "cuda", KINDS, TAGGED, CUDA, [])
    # An alias and a suite are not held to it, whatever Bazel says of them or leaves unsaid.
    expect("an alias and a suite Bazel reports", "rocm", KINDS, TAGGED, ROCM + made_of(["//a:tests"], ["//a:kernel"]), [])
    expect("an alias tagged for a backend", "cuda", KINDS, tagged(more_amd=["//a:kernel"]), CUDA, [])

    # What Bazel leaves out without a word: a rule that depends on one of the other backend's.
    expect(
        "a portable test left out of a ROCm build",
        "rocm",
        KINDS,
        TAGGED,
        moved(ROCM, "//a:portable_test", "incompatible"),
        ["//a:portable_test is left out of a rocm build and is not tagged nvidia-only"],
    )
    expect(
        "a portable library left out of a CUDA build",
        "cuda",
        KINDS,
        TAGGED,
        moved(CUDA, "//a:portable", "incompatible"),
        ["//a:portable is left out of a cuda build and is not tagged amd-only"],
    )
    # A tag that leaves nothing out: the target is built for the backend it says it is not for.
    expect(
        "an NVIDIA rule a ROCm build builds",
        "rocm",
        KINDS,
        TAGGED,
        moved(ROCM, "//a:nvidia", "compatible"),
        ["//a:nvidia is tagged nvidia-only and a rocm build would build it"],
    )
    expect(
        "an AMD rule a CUDA build builds",
        "cuda",
        KINDS,
        TAGGED,
        moved(CUDA, "//a:amd", "compatible"),
        ["//a:amd is tagged amd-only and a cuda build would build it"],
    )
    # The other backend's tag does not excuse a rule from this one's build.
    expect(
        "an AMD rule left out of a ROCm build",
        "rocm",
        KINDS,
        TAGGED,
        moved(ROCM, "//a:amd", "incompatible"),
        ["//a:amd is left out of a rocm build and is not tagged nvidia-only"],
    )
    expect(
        "a rule that cannot be configured",
        "rocm",
        KINDS,
        TAGGED,
        without(ROCM, "//a:portable"),
        ["//a:portable cannot be configured for rocm"],
    )
    expect(
        "an NVIDIA rule that cannot be configured, where it should be left out",
        "rocm",
        KINDS,
        TAGGED,
        without(ROCM, "//a:nvidia"),
        ["//a:nvidia cannot be configured for rocm", "//a:nvidia is tagged nvidia-only and a rocm build would build it"],
    )
    expect(
        "a rule tagged for both",
        "rocm",
        KINDS,
        tagged(more_amd=["//a:nvidia"]),
        ROCM,
        ["//a:nvidia is tagged for both backends"],
    )
    expect(
        "a tag on something that is not a rule here",
        "cuda",
        KINDS,
        tagged(more_nvidia=["//gone:away"]),
        CUDA,
        ["//gone:away is tagged nvidia-only and is not a rule of this workspace"],
    )
    # The mixed build: a ROCm build that also configures a rule for CUDA.
    expect(
        "a rule configured for CUDA in a ROCm build",
        "rocm",
        KINDS,
        TAGGED,
        ROCM + made_of([], [], beside=["//a:portable"]),
        ["//a:portable is configured for CUDA in a rocm build"],
    )
    expect("the same in a CUDA build, where it is the build", "cuda", KINDS, TAGGED, CUDA + made_of([], [], beside=["//a:portable"]), [])
    # A rule configured only beside the build was not configured for it.
    expect(
        "a rule configured for CUDA and not for the ROCm build",
        "rocm",
        KINDS,
        TAGGED,
        without(ROCM, "//a:portable") + made_of([], [], beside=["//a:portable"]),
        ["//a:portable cannot be configured for rocm", "//a:portable is configured for CUDA in a rocm build"],
    )
    # A rule for another CPU is left out of every build here, and its tag still has to hold where it can.
    def problems_elsewhere(configuration, configured):
        return check_target_kinds.problems(configuration, KINDS, TAGGED, configured, elsewhere={"//a:nvidia_test"})

    for name, found, wanted in (
        ("an NVIDIA test for another CPU, left out of a CUDA build", problems_elsewhere("cuda", moved(CUDA, "//a:nvidia_test", "incompatible")), []),
        ("the same in a ROCm build, where its tag leaves it out", problems_elsewhere("rocm", ROCM), []),
        (
            "a rule for this CPU left out beside it",
            problems_elsewhere("cuda", moved(moved(CUDA, "//a:nvidia_test", "incompatible"), "//a:portable", "incompatible")),
            ["//a:portable is left out of a cuda build and is not tagged amd-only"],
        ),
    ):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    everything = {"nvidia": set(), "amd": {label for label, kind in KINDS.items() if kind not in check_target_kinds.UNHELD}}
    expect("a build with nothing in it", "cuda", KINDS, everything, made_of([], sorted(everything["amd"])), ["a cuda build builds nothing"])

    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print("what a build leaves out is held to the two tags as documented")


if __name__ == "__main__":
    main()
