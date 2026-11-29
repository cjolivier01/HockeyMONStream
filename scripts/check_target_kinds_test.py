#!/usr/bin/env python3
"""What scripts/check_target_kinds.py makes of what Bazel tells it, on made-up workspaces.

The rules are checked on lists, and the whole script on a stand-in for Bazel
that prints what a test gives it. No Bazel is run.
"""

import os
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import check_target_kinds  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("check_target_kinds.py")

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

# In place of Bazel: prints the file a test wrote for the question asked, and notes the question.
BAZEL = """#!/bin/sh
echo "$*" >> "$ANSWERS/asked"
case "$*" in
  *label_kind*) name=kinds ;;
  *nvidia-only*) name=tagged-nvidia ;;
  *amd-only*) name=tagged-amd ;;
  *target_compatible_with*) name=constraints ;;
  *"deps(config("*) name=reached ;;
  *"config(//..., target)"*) name=configured ;;
  *) echo "a question the test did not expect: $*" >&2; exit 64 ;;
esac
cat "$ANSWERS/$name"
[ -f "$ANSWERS/$name.status" ] && exit "$(cat "$ANSWERS/$name.status")"
exit 0
"""


def made_of(compatible, incompatible):
    """What Bazel reports of the rules: these compatible, these incompatible."""
    return [(label, "compatible") for label in compatible] + [(label, "incompatible") for label in incompatible]


ROCM = made_of(PORTABLE + AMD, NVIDIA)
CUDA = made_of(PORTABLE + NVIDIA, AMD)


def main():
    failures = []

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    def problems(configuration, asked, tagged=None, **more):
        return check_target_kinds.problems(configuration, KINDS, tagged or TAGGED, asked, **more)

    def without(asked, *labels):
        return [entry for entry in asked if entry[0] not in labels]

    def moved(asked, label, state):
        return [(name, state if name == label else was) for name, was in asked]

    def tagged(**changes):
        return {name: (TAGGED[name] | set(changes.get(f"more_{name}", ()))) - set(changes.get(f"less_{name}", ())) for name in TAGGED}

    expect("a ROCm build that leaves out what is NVIDIA's", problems("rocm", ROCM), [])
    expect("a CUDA build that leaves out what is AMD's", problems("cuda", CUDA), [])
    # An alias and a suite are not held to it, whatever Bazel says of them or leaves unsaid.
    expect("an alias and a suite Bazel reports", problems("rocm", ROCM + made_of(["//a:tests"], ["//a:kernel"])), [])
    expect("an alias tagged for a backend", problems("cuda", CUDA, tagged(more_amd=["//a:kernel"])), [])

    # What Bazel leaves out without a word: a rule that depends on one of the other backend's.
    expect("a portable test left out of a ROCm build", problems("rocm", moved(ROCM, "//a:portable_test", "incompatible")), ["//a:portable_test is left out of a rocm build and is not tagged nvidia-only"])
    expect("a portable library left out of a CUDA build", problems("cuda", moved(CUDA, "//a:portable", "incompatible")), ["//a:portable is left out of a cuda build and is not tagged amd-only"])
    # A tag that leaves nothing out: the target is built for the backend it says it is not for.
    expect("an NVIDIA rule a ROCm build builds", problems("rocm", moved(ROCM, "//a:nvidia", "compatible")), ["//a:nvidia is tagged nvidia-only and a rocm build would build it"])
    expect("an AMD rule a CUDA build builds", problems("cuda", moved(CUDA, "//a:amd", "compatible")), ["//a:amd is tagged amd-only and a cuda build would build it"])
    # The other backend's tag does not excuse a rule from this one's build.
    expect("an AMD rule left out of a ROCm build", problems("rocm", moved(ROCM, "//a:amd", "incompatible")), ["//a:amd is left out of a rocm build and is not tagged nvidia-only"])
    expect("a rule that cannot be configured", problems("rocm", without(ROCM, "//a:portable")), ["//a:portable cannot be configured for rocm"])
    expect("an NVIDIA rule that cannot be configured, where it should be left out", problems("rocm", without(ROCM, "//a:nvidia")), ["//a:nvidia cannot be configured for rocm"])
    expect("a rule tagged for both", problems("rocm", ROCM, tagged(more_amd=["//a:nvidia"])), ["//a:nvidia is tagged for both backends"])
    expect("a tag on something that is not a rule here", problems("cuda", CUDA, tagged(more_nvidia=["//gone:away"])), ["//gone:away is tagged nvidia-only and is not a rule of this workspace"])
    # One rule reported two ways is not settled by which report came last.
    for name, twice in (("left out, then built", [("//a:portable", "incompatible")] + ROCM), ("built, then left out", ROCM + [("//a:portable", "incompatible")])):
        expect(
            f"a portable rule {name}",
            problems("rocm", twice),
            ["//a:portable is both built and left out in one rocm build", "//a:portable is left out of a rocm build and is not tagged nvidia-only"],
        )
    for name, twice in (("built, then left out", [("//a:nvidia", "compatible")] + ROCM), ("left out, then built", ROCM + [("//a:nvidia", "compatible")])):
        expect(
            f"an NVIDIA rule {name}",
            problems("rocm", twice),
            ["//a:nvidia is both built and left out in one rocm build", "//a:nvidia is tagged nvidia-only and a rocm build would build it"],
        )
    # The mixed build: a ROCm build that also configures something for CUDA, here or in another repository.
    expect(
        "what a ROCm build configures for CUDA",
        problems("rocm", ROCM, reached=["//a:portable", "@elsewhere//:kernel", "//a:portable"]),
        ["//a:portable is configured for CUDA in a rocm build", "@elsewhere//:kernel is configured for CUDA in a rocm build"],
    )
    expect("the same in a CUDA build, where it is the build", problems("cuda", CUDA, reached=["//a:portable"]), [])
    everything = {"nvidia": set(), "amd": {label for label, kind in KINDS.items() if kind not in check_target_kinds.UNHELD}}
    expect("a build with nothing in it", problems("cuda", made_of([], sorted(everything["amd"])), everything), ["a cuda build builds nothing"])

    # A rule for another CPU or operating system is left out of every build here. One that names this
    # host's own is not excused by naming it.
    constraints = {
        "//a:nvidia_test": ["@platforms//cpu:aarch64", "@platforms//:incompatible"],
        "//a:portable": ["@platforms//cpu:x86_64", "@platforms//os:linux"],
        "//a:amd": ["@platforms//os:windows"],
        "//a:nvidia": ["@platforms//:incompatible"],
    }
    expect("the rules another platform's constraints leave out on x86-64 Linux", check_target_kinds.elsewhere(constraints, "x86_64", "linux"), {"//a:nvidia_test", "//a:amd"})
    expect("on an aarch64 Linux host", check_target_kinds.elsewhere(constraints, "aarch64", "linux"), {"//a:portable", "//a:amd"})
    excluded = check_target_kinds.elsewhere(constraints, "x86_64", "linux")
    expect("an NVIDIA test for another CPU, left out of a CUDA build", problems("cuda", moved(CUDA, "//a:nvidia_test", "incompatible"), excluded=excluded), [])
    expect("the same in a ROCm build, where its tag leaves it out", problems("rocm", ROCM, excluded=excluded), [])
    expect(
        "a rule that names this host's CPU, left out through what it depends on",
        problems("cuda", moved(moved(CUDA, "//a:nvidia_test", "incompatible"), "//a:portable", "incompatible"), excluded=excluded),
        ["//a:portable is left out of a cuda build and is not tagged amd-only"],
    )

    # A tag is matched as one whole element of the list Bazel shows, not as part of a longer one.
    for tag in check_target_kinds.TAGS.values():
        pattern = re.compile(check_target_kinds.TAGGED.format(tag=tag))
        for shown, matches in ((f"[{tag}]", True), (f"[manual, {tag}]", True), (f"[{tag}, local]", True), (f"[not-{tag}]", False), (f"[{tag}-disabled, local]", False), (f"[manual, x{tag}]", False), ("[]", False)):
            expect(f"{tag} in {shown}", bool(pattern.search(shown)), matches)
    expect("a constraint on the CPU or the system", [bool(re.search(check_target_kinds.PLATFORM, label)) for label in ("@platforms//cpu:aarch64", "@platforms//os:linux", "@platforms//:incompatible")], [True, True, False])
    expect("labels of this repository and of others", [check_target_kinds.local(label) for label in ("//a:b", "@//a:b", "@other//a:b", "@@other//a:b")], ["//a:b", "//a:b", None, None])

    # The whole script, on a stand-in for Bazel.
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        (scratch / "bazel").write_text(BAZEL)
        (scratch / "bazel").chmod(0o755)
        answers = scratch / "answers"

        def shown(asked, how="as-asked", prefix="@"):
            return "".join(f"{prefix}{label} {state} {how}\n" for label, state in asked)

        def check(configuration, *flags, **files):
            """Run the script on these answers. Returns its status, what it printed, and what it asked Bazel."""
            if answers.exists():
                for file in answers.iterdir():
                    file.unlink()
            answers.mkdir(exist_ok=True)
            given = {
                "kinds": "".join(f"{kind} rule {label}\n" for label, kind in KINDS.items()),
                "tagged-nvidia": "".join(f"{label}\n" for label in NVIDIA),
                "tagged-amd": "".join(f"{label}\n" for label in AMD),
                "constraints": '<?xml version="1.1" encoding="UTF-8" standalone="no"?>\n<query version="2"/>\n',
                "configured": shown(ROCM if configuration == "rocm" else CUDA),
                "reached": shown(ROCM if configuration == "rocm" else CUDA) + "@rules_cc//cc:toolchain compatible as-asked\n",
            }
            given.update(files)
            for name, text in given.items():
                (answers / name).write_text(text)
            done = subprocess.run([sys.executable, str(SCRIPT), configuration, "--bazel", f"{scratch}/bazel --output_user_root=/somewhere", *flags], capture_output=True, text=True, env=dict(os.environ, ANSWERS=str(answers)))
            return done.returncode, done.stdout.splitlines(), (answers / "asked").read_text().splitlines()

        status, printed, asked = check("rocm", "--config=opt", "--config=rocm")
        expect("a ROCm build that is as tagged", (status, printed), (0, []))
        expect(
            "what Bazel is asked",
            [re.sub(r"--starlark:file=\S+", "--starlark:file=FILE", line) for line in asked],
            [
                "--output_user_root=/somewhere query kind(rule, //...) --output=label_kind",
                '--output_user_root=/somewhere query attr(tags, "(\\[| )nvidia-only(,|\\])", //...)',
                '--output_user_root=/somewhere query attr(tags, "(\\[| )amd-only(,|\\])", //...)',
                '--output_user_root=/somewhere query attr(target_compatible_with, "@platforms//(cpu|os):", //...) --output=xml',
                "--output_user_root=/somewhere cquery --config=opt --config=rocm config(//..., target) --keep_going --output=starlark --starlark:file=FILE",
                "--output_user_root=/somewhere cquery --config=opt --config=rocm deps(config(//..., target)) --keep_going --output=starlark --starlark:file=FILE",
            ],
        )
        expect("a CUDA build that is as tagged", check("cuda")[:2], (0, []))
        # Labels are the same rule with or without the sign Bazel puts before this repository's.
        expect("labels printed without the sign", check("rocm", configured=shown(ROCM, prefix=""))[:2], (0, []))
        status, printed, _ = check("rocm", configured=shown(moved(ROCM, "//a:portable_test", "incompatible")))
        expect("a portable test left out", (status, printed), (1, ["//a:portable_test is left out of a rocm build and is not tagged nvidia-only"]))
        # What the build reaches for CUDA is a problem wherever it is: in this repository or another.
        status, printed, _ = check("rocm", reached=shown(ROCM) + "@//a:portable compatible for-cuda\n@hm-cupano//src/cuda:blend compatible for-cuda\n")
        expect("a ROCm build that reaches CUDA", (status, printed), (1, ["//a:portable is configured for CUDA in a rocm build", "@hm-cupano//src/cuda:blend is configured for CUDA in a rocm build"]))
        # The same label in the tools' configuration, among what the build reaches, is not the rule as asked for.
        expect("a rule also configured for the tools", check("rocm", reached=shown(ROCM) + shown([("//a:nvidia", "compatible")]))[:2], (0, []))
        # A rule Bazel could not configure is missing from a partial answer, which the script takes and reports.
        status, printed, _ = check("rocm", configured=shown(without(ROCM, "//a:portable")), **{"configured.status": "1"})
        expect("a rule missing from an answer that failed in part", (status, printed), (1, ["//a:portable cannot be configured for rocm"]))
        expect("a suite that cannot be configured, with every rule accounted for", check("rocm", **{"configured.status": "1", "reached.status": "1"})[:2], (0, []))
        # An answer that failed and holds nothing, or a question that failed, ends the check.
        for name, files in (
            ("no answer about the rules", {"configured": "", "configured.status": "1"}),
            ("no answer about what is reached", {"reached": "", "reached.status": "1"}),
            ("the list of rules failing", {"kinds.status": "7"}),
            ("the tags failing", {"tagged-amd.status": "7"}),
            ("the constraints failing", {"constraints.status": "7"}),
        ):
            status, printed, _ = check("rocm", **files)
            expect(name, (status not in (0, 1), printed), (True, []))
        # A rule for another CPU, by what Bazel lists of its constraints.
        other = "aarch64" if check_target_kinds.MACHINES.get(os.uname().machine, "") != "aarch64" else "x86_64"
        listed = f'<?xml version="1.1"?>\n<query version="2">\n<rule class="cc_test" name="//a:nvidia_test"><list name="target_compatible_with"><label value="@platforms//cpu:{other}"/><label value="@platforms//:incompatible"/></list></rule>\n</query>\n'
        expect("an NVIDIA test for another CPU", check("cuda", configured=shown(moved(CUDA, "//a:nvidia_test", "incompatible")), constraints=listed)[:2], (0, []))
        status, printed, _ = check("cuda", configured=shown(moved(CUDA, "//a:nvidia_test", "incompatible")))
        expect("the same test with no constraint of its own", (status, printed), (1, ["//a:nvidia_test is left out of a cuda build and is not tagged amd-only"]))

    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print("what a build leaves out is held to the two tags as documented")


if __name__ == "__main__":
    main()
