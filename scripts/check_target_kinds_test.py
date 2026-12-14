#!/usr/bin/env python3
"""What scripts/check_target_kinds.py makes of what Bazel tells it, on made-up workspaces.

The rules are checked on lists, and the whole script on a stand-in for Bazel
that prints what a test gives it. No Bazel is run.
"""

import json
import os
import pathlib
import platform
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
INCOMPATIBLE, DEFAULT = check_target_kinds.INCOMPATIBLE, check_target_kinds.DEFAULT
NVIDIA, AMD = sorted(TAGGED["nvidia"]), sorted(TAGGED["amd"])
PORTABLE = ["//a:portable", "//a:portable_test"]

# In place of Bazel: prints the file a test wrote for the question asked, and notes the question, and the
# expression too when it comes in a file. Each question is known by its command and its output format.
BAZEL = """#!/bin/sh
echo "$*" >> "$ANSWERS/asked"
case "$*" in
  *" query kind(rule, //...) --output=label_kind") name=kinds ;;
  *' query attr(tags, "(\\[| )nvidia-only(,|\\])", //...)') name=tagged-nvidia ;;
  *' query attr(tags, "(\\[| )amd-only(,|\\])", //...)') name=tagged-amd ;;
  *" query set("*" --output=streamed_jsonproto --noproto:flatten_selects") name=written ;;
  *" cquery "*"config(set("*" --output=jsonproto") name=selected ;;
  *" cquery "*"--query_file="*" --output=starlark "*)
    name=reached
    for word in "$@"; do case "$word" in --query_file=*) cat "${word#--query_file=}" >> "$ANSWERS/asked"; echo >> "$ANSWERS/asked" ;; esac; done ;;
  *" cquery "*"config(//..., target) --keep_going --output=starlark "*) name=configured ;;
  *) echo "a question the test did not expect: $*" >&2; exit 64 ;;
esac
cat "$ANSWERS/$name"
[ -f "$ANSWERS/$name.said" ] && cat "$ANSWERS/$name.said" >&2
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
    expect("an NVIDIA rule that cannot be configured in a CUDA build", problems("cuda", without(CUDA, "//a:nvidia")), ["//a:nvidia cannot be configured for cuda"])
    expect("a portable rule that cannot be configured in a CUDA build", problems("cuda", without(CUDA, "//a:portable")), ["//a:portable cannot be configured for cuda"])
    expect("an AMD rule that cannot be configured", problems("rocm", without(ROCM, "//a:amd")), ["//a:amd cannot be configured for rocm"])
    expect("an AMD rule that cannot be configured, where it should be left out", problems("cuda", without(CUDA, "//a:amd")), ["//a:amd cannot be configured for cuda"])
    expect("a rule tagged for both", problems("rocm", ROCM, tagged(more_amd=["//a:nvidia"])), ["//a:nvidia is tagged for both backends"])
    expect("a rule tagged for both, in a CUDA build", problems("cuda", CUDA, tagged(more_nvidia=["//a:amd"])), ["//a:amd is tagged for both backends"])
    expect("a tag on something that is not a rule here", problems("cuda", CUDA, tagged(more_nvidia=["//gone:away"])), ["//gone:away is tagged nvidia-only and is not a rule of this workspace"])
    expect("the other tag on something that is not a rule here", problems("rocm", ROCM, tagged(more_amd=["//gone:away"])), ["//gone:away is tagged amd-only and is not a rule of this workspace"])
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
    all_nvidia = {"nvidia": everything["amd"], "amd": set()}
    expect("a ROCm build with nothing in it", problems("rocm", made_of([], sorted(all_nvidia["nvidia"])), all_nvidia), ["a rocm build builds nothing"])

    # A rule left out by a constraint of its own, which is not the backend's. `written` is one dictionary for
    # each select, and one with the default alone for a plain list.
    nvidia_only = {"//:use_hip": [INCOMPATIBLE], DEFAULT: []}
    amd_only = {"@kstream//:use_hip": [], DEFAULT: [INCOMPATIBLE]}
    x86_only = {"@platforms//cpu:x86_64": [], DEFAULT: [INCOMPATIBLE]}
    by_cpu = {"@platforms//cpu:x86_64": ["@platforms//cpu:x86_64"], DEFAULT: ["@platforms//cpu:aarch64"]}
    for name, written, wanted in (
        ("no select", [{DEFAULT: ["@platforms//cpu:aarch64"]}], (False, False)),
        ("the NVIDIA constant", [nvidia_only], (True, False)),
        ("the AMD constant", [amd_only], (False, True)),
        ("a CPU and the NVIDIA constant", [x86_only, nvidia_only], (True, False)),
        ("a select on the backend with another condition beside it", [{"//:use_hip": [INCOMPATIBLE], "//:jetson": [], DEFAULT: []}], (None, None)),
        ("a select on the backend that leaves nothing out", [{"//:use_hip": ["@platforms//os:linux"], DEFAULT: []}], (False, False)),
        ("a select on the backend with no default", [{"//:use_hip": []}], (False, False)),
        ("two conditions that name the backend", [{"//:use_hip": [INCOMPATIBLE], "@kstream//:use_hip": []}], (None, None)),
        ("the Jetson's condition for the same backend", [{"//:use_jetson_hip": [INCOMPATIBLE], DEFAULT: []}], (True, False)),
        ("the Jetson's condition, the other way round", [{"@kstream//:use_jetson_hip": [], DEFAULT: [INCOMPATIBLE]}], (False, True)),
        ("both conditions for the backend in one select", [{"//:use_hip": [INCOMPATIBLE], "//:use_jetson_hip": [INCOMPATIBLE], DEFAULT: []}], (None, None)),
        ("a select on the backend that chooses between two systems", [{"//:use_hip": ["@platforms//os:windows"], DEFAULT: ["@platforms//os:linux"]}], (True, False)),
        ("a select on the backend that chooses between two CPUs", [{"//:use_hip": ["@platforms//cpu:x86_64"], DEFAULT: ["@platforms//cpu:aarch64"]}], (False, True)),
    ):
        expect(f"whether the backend leaves out a rule with {name}", tuple(check_target_kinds.by_the_backend(written, configuration, {"@platforms//cpu:x86_64", "@platforms//os:linux"}) for configuration in ("rocm", "cuda")), wanted)

    def itself(selected, written, configuration="cuda", cpu="x86_64"):
        return check_target_kinds.left_out_by_itself(selected, written, configuration, cpu, "linux")

    aarch64_only = [{DEFAULT: ["@platforms//cpu:aarch64"]}, nvidia_only]
    expect("an NVIDIA test for aarch64, in a CUDA build on x86-64", itself(["@platforms//cpu:aarch64"], aarch64_only), True)
    expect("the same on aarch64, where its CPU is this one", itself(["@platforms//cpu:aarch64"], aarch64_only, cpu="aarch64"), False)
    expect("the same in a ROCm build, where the backend leaves it out", itself(["@platforms//cpu:aarch64", INCOMPATIBLE], aarch64_only, "rocm"), False)
    expect("an x86-64 test, in a CUDA build on aarch64", itself([INCOMPATIBLE], [x86_only, nvidia_only], cpu="aarch64"), True)
    expect("the same on x86-64, left out through what it depends on", itself([], [x86_only, nvidia_only]), False)
    expect("a rule that selects this CPU here and another elsewhere", itself(["@platforms//cpu:x86_64"], [by_cpu]), False)
    expect("the same on the other CPU", itself(["@platforms//cpu:x86_64"], [by_cpu], cpu="aarch64"), True)
    # @platforms names one CPU two ways: `aarch64` is an alias of `arm64`. On such a host neither leaves a rule out.
    for name in ("aarch64", "arm64"):
        constraint = [f"@platforms//cpu:{name}"]
        for configuration in ("cuda", "rocm"):
            expect(f"a rule for {name} left out of a {configuration} build on that CPU through what it depends on", itself(constraint, [{DEFAULT: constraint}], configuration, cpu="aarch64"), False)
            expect(f"a rule for {name} in a {configuration} build on x86-64", itself(constraint, [{DEFAULT: constraint}], configuration), True)
    expect("a rule for another operating system", itself(["@platforms//os:windows"], [{DEFAULT: ["@platforms//os:windows"]}]), True)
    expect("a rule for this CPU and this system", itself(["@platforms//cpu:x86_64", "@platforms//os:linux"], [{DEFAULT: ["@platforms//cpu:x86_64", "@platforms//os:linux"]}]), False)
    expect("an untagged rule with the NVIDIA select written out, in a ROCm build", itself([INCOMPATIBLE], [nvidia_only], "rocm"), False)
    expect("an untagged rule with the AMD select written out, in a CUDA build", itself([INCOMPATIBLE], [amd_only]), False)
    expect("a rule whose select on the backend cannot be read", itself([INCOMPATIBLE], [{"//:use_hip": [], "//:jetson": [INCOMPATIBLE], DEFAULT: []}]), False)
    by_backend = [{"//:use_hip": ["@platforms//os:windows"], DEFAULT: ["@platforms//os:linux"]}]
    expect("an untagged rule the backend gives another system, in a ROCm build", itself(["@platforms//os:windows"], by_backend, "rocm"), False)
    expect("the same in a CUDA build, where it is given this system and left out through what it depends on", itself(["@platforms//os:linux"], by_backend), False)
    expect("a rule with no constraint, left out through what it depends on", itself([], []), False)
    # Excused rules are not problems, and are counted apart from what the backend leaves out.
    excluded = {"//a:nvidia_test"}
    expect("an NVIDIA test for another CPU, left out of a CUDA build", problems("cuda", moved(CUDA, "//a:nvidia_test", "incompatible"), excluded=excluded), [])
    expect("the same in a ROCm build, where its tag leaves it out", problems("rocm", ROCM, excluded=excluded), [])
    expect(
        "a rule left out through what it depends on, beside one that is excused",
        problems("cuda", moved(moved(CUDA, "//a:nvidia_test", "incompatible"), "//a:portable", "incompatible"), excluded=excluded),
        ["//a:portable is left out of a cuda build and is not tagged amd-only"],
    )
    held = len([kind for kind in KINDS.values() if kind not in check_target_kinds.UNHELD])
    expect("the counts of a ROCm build", check_target_kinds.counted("rocm", KINDS, TAGGED, ROCM), (held, len(PORTABLE + AMD), len(NVIDIA), 0))
    expect("the counts of a CUDA build with one rule excused", check_target_kinds.counted("cuda", KINDS, TAGGED, moved(CUDA, "//a:nvidia_test", "incompatible"), excluded), (held, len(PORTABLE + NVIDIA) - 1, len(AMD), 1))
    expect("the counts in a ROCm build, where the excused rule is NVIDIA's anyway", check_target_kinds.counted("rocm", KINDS, TAGGED, ROCM, excluded), (held, len(PORTABLE + AMD), len(NVIDIA), 0))

    # What Bazel is given to print for each target: Starlark, which reads as Python here.
    scope = {"build_options": lambda target: target.options, "providers": lambda target: target.provided}
    exec(check_target_kinds.FORMAT, scope)  # pylint: disable=exec-used

    class Target:
        def __init__(self, label, provided, options):
            self.label, self.provided, self.options = label, provided, options

    for name, target, wanted in (
        ("a rule that is built", Target("@//a:b", {"CcInfo": 1}, {"//:cuda_only": False}), "@//a:b compatible as-asked"),
        ("a rule that is left out", Target("@//a:b", {"IncompatiblePlatformProvider": 1}, {"//:cuda_only": False}), "@//a:b incompatible as-asked"),
        ("a rule configured for CUDA", Target("@x//a:b", {"CcInfo": 1}, {"//:cuda_only": True}), "@x//a:b compatible for-cuda"),
        ("a source file, which has no options", Target("@//a:b.cpp", {}, None), "@//a:b.cpp compatible as-asked"),
        ("a package group, which has no providers", Target("@x//a:allowed", None, None), "@x//a:allowed compatible as-asked"),
    ):
        expect(f"what is printed for {name}", scope["format"](target), wanted)

    # A tag is matched as one whole element of the list Bazel shows, not as part of a longer one.
    for tag in check_target_kinds.TAGS.values():
        pattern = re.compile(check_target_kinds.TAGGED.format(tag=tag))
        for shown, matches in ((f"[{tag}]", True), (f"[manual, {tag}]", True), (f"[{tag}, local]", True), (f"[not-{tag}]", False), (f"[{tag}-disabled, local]", False), (f"[manual, x{tag}]", False), ("[]", False)):
            expect(f"{tag} in {shown}", bool(pattern.search(shown)), matches)
    expect("a constraint on the CPU or the system", [bool(re.match(check_target_kinds.PLATFORM, label)) for label in ("@platforms//cpu:aarch64", "@platforms//os:linux", "@platforms//:incompatible")], [True, True, False])
    expect("labels of this repository and of others", [check_target_kinds.local(label) for label in ("//a:b", "@//a:b", "@@//a:b", "@other//a:b", "@@other//a:b", "@@other+//a:b")], ["//a:b", "//a:b", "//a:b", None, None, None])

    # The whole script, on a stand-in for Bazel.
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        (scratch / "bazel").write_text(BAZEL)
        (scratch / "bazel").chmod(0o755)
        answers = scratch / "answers"

        def shown(asked, how="as-asked", prefix="@"):
            return "".join(f"{prefix}{label} {state} {how}\n" for label, state in asked)

        def selected(constraints):
            """As `cquery --output=jsonproto` gives what each rule's constraints came to."""
            rules = [{"name": label, "attribute": [{"name": "name"}, {"name": "target_compatible_with", "type": "LABEL_LIST", "stringListValue": labels}]} for label, labels in constraints.items()]
            return json.dumps({"results": [{"target": {"type": "RULE", "rule": rule}} for rule in rules]}, indent=1)

        def written(constraints):
            """As `query --output=streamed_jsonproto --noproto:flatten_selects` gives how each rule's constraints are written."""
            lines = []
            for label, selects in constraints.items():
                elements = [{"entries": [dict({"label": condition}, **({"stringListValue": labels} if labels else {})) for condition, labels in conditions.items()]} for conditions in selects]
                attribute = {"name": "target_compatible_with", "type": "SELECTOR_LIST", "selectorList": {"type": "LABEL_LIST", "elements": elements}}
                lines.append(json.dumps({"type": "RULE", "rule": {"name": label, "attribute": [attribute]}}))
            return "".join(line + "\n" for line in lines)

        def check(configuration, *flags, **files):
            """Run the script on these answers. Returns its status, what it printed, what it asked Bazel, and its last word."""
            if answers.exists():
                for file in answers.iterdir():
                    file.unlink()
            answers.mkdir(exist_ok=True)
            given = {
                "kinds": "".join(f"{kind} rule {label}\n" for label, kind in KINDS.items()),
                "tagged-nvidia": "".join(f"{label}\n" for label in NVIDIA),
                "tagged-amd": "".join(f"{label}\n" for label in AMD),
                "configured": shown(ROCM if configuration == "rocm" else CUDA),
                "reached": shown(ROCM if configuration == "rocm" else CUDA) + "@rules_cc//cc:toolchain compatible as-asked\n",
            }
            given.update(files)
            for name, content in given.items():
                (answers / name).write_text(content)
            done = subprocess.run([sys.executable, str(SCRIPT), configuration, "--bazel", f"{scratch}/bazel --output_user_root=/somewhere", *flags], capture_output=True, text=True, env=dict(os.environ, ANSWERS=str(answers)))
            return done.returncode, done.stdout.splitlines(), (answers / "asked").read_text().splitlines(), (done.stderr.splitlines() or [""])[-1]

        status, printed, asked, last = check("rocm", "--config=opt", "--config=rocm")
        expect("a ROCm build that is as tagged", (status, printed), (0, []))
        expect("what it says of a ROCm build", last, "7 rules: a rocm build has 4 of them, leaves out 3 as nvidia-only and 0 by a constraint of their own; 0 problems")
        everything = " ".join(sorted(PORTABLE + AMD + NVIDIA))
        questions = [
            "--output_user_root=/somewhere query kind(rule, //...) --output=label_kind",
            '--output_user_root=/somewhere query attr(tags, "(\\[| )nvidia-only(,|\\])", //...)',
            '--output_user_root=/somewhere query attr(tags, "(\\[| )amd-only(,|\\])", //...)',
            "--output_user_root=/somewhere cquery --config=opt --config=rocm config(//..., target) --keep_going --output=starlark --starlark:file=FILE",
            "--output_user_root=/somewhere cquery --config=opt --config=rocm --query_file=FILE --output=starlark --starlark:file=FILE",
            f"deps(config(set({everything}), target))",
        ]
        everything = " ".join(f'"{label}"' for label in sorted(PORTABLE + AMD + NVIDIA))
        questions[-1:] = [
            f"deps(config(set({everything}), target))",
        ]
        expect("what Bazel is asked", [re.sub(r"--(starlark:file|query_file)=\S+", r"--\1=FILE", line) for line in asked], questions)
        status, printed, _, last = check("cuda")
        expect("a CUDA build that is as tagged", (status, printed, last), (0, [], "7 rules: a cuda build has 5 of them, leaves out 2 as amd-only and 0 by a constraint of their own; 0 problems"))
        # Labels are the same rule with or without the sign Bazel puts before this repository's.
        expect("labels printed without the sign", check("rocm", configured=shown(ROCM, prefix=""), reached=shown(ROCM, prefix=""))[:2], (0, []))
        # A rule left out without the other backend's tag: Bazel is asked what constrains it, and nothing does.
        unconstrained = {"selected": selected({"//a:portable_test": []}), "written": written({"//a:portable_test": []})}
        status, printed, asked, last = check("rocm", "--config=rocm", configured=shown(moved(ROCM, "//a:portable_test", "incompatible")), **unconstrained)
        expect("a portable test left out", (status, printed), (1, ["//a:portable_test is left out of a rocm build and is not tagged nvidia-only"]))
        expect("what it says of that build", last, "7 rules: a rocm build has 3 of them, leaves out 3 as nvidia-only and 0 by a constraint of their own; 1 problems")
        expect(
            "what Bazel is asked about a rule left out without a tag",
            asked[6:],
            [
                '--output_user_root=/somewhere cquery --config=rocm config(set("//a:portable_test"), target) --output=jsonproto',
                '--output_user_root=/somewhere query set("//a:portable_test") --output=streamed_jsonproto --noproto:flatten_selects',
            ],
        )
        # What the build reaches for CUDA is a problem wherever it is: in this repository or another.
        status, printed, _, _ = check("rocm", reached=shown(ROCM) + "@//a:portable compatible for-cuda\n@hm-cupano//src/cuda:blend compatible for-cuda\n")
        expect("a ROCm build that reaches CUDA", (status, printed), (1, ["//a:portable is configured for CUDA in a rocm build", "@hm-cupano//src/cuda:blend is configured for CUDA in a rocm build"]))
        # The same label in the tools' configuration, among what the build reaches, is not the rule as asked for.
        expect("a rule also configured for the tools", check("rocm", reached=shown(ROCM) + shown([("//a:nvidia", "compatible")]))[:2], (0, []))
        # A rule Bazel could not configure is missing from an answer in part, which the script takes and reports.
        # What the build reaches is then asked of the rules that were configured, and that has to succeed.
        short = shown(without(ROCM, "//a:portable"))
        status, printed, asked, _ = check("rocm", configured=short, reached=short, **{"configured.status": "1"})
        expect("a rule missing from an answer that failed in part", (status, printed), (1, ["//a:portable cannot be configured for rocm"]))
        expect("what is asked for when a rule could not be configured", asked[5], "deps(config(set(%s), target))" % " ".join(f'"{label}"' for label in sorted(set(PORTABLE + AMD + NVIDIA) - {"//a:portable"})))
        expect("a suite that cannot be configured, with every rule accounted for", check("rocm", **{"configured.status": "1"})[:2], (0, []))
        # When Bazel could not answer, the check was not made: no answer, a question that failed, an answer that
        # was interrupted, an answer in part where a whole one is needed, an answer about what is reached that
        # lacks the rules it starts from, and a list of rules that lacks one Bazel configured.
        left_out = shown(moved(ROCM, "//a:portable_test", "incompatible"))
        for name, files in (
            ("no answer about the rules", {"configured": "", "configured.status": "1"}),
            ("no answer about what is reached", {"reached": "", "reached.status": "1"}),
            ("an empty answer about what is reached", {"reached": ""}),
            ("the list of rules failing", {"kinds.status": "7"}),
            ("the list of rules answered in part", {"kinds.status": "1"}),
            ("the tags failing", {"tagged-amd.status": "7"}),
            ("the tags answered in part", {"tagged-nvidia.status": "1"}),
            ("the rules interrupted", {"configured.status": "8"}),
            ("what is reached interrupted", {"reached.status": "8"}),
            ("what is reached answered in part", {"reached.status": "1"}),
            ("a target left out of what is reached, by a Bazel that succeeds", {"reached.said": "WARNING: Starlark evaluation error for @dep//:kernel: no such option\n"}),
            ("a target left out of the rules, by a Bazel that succeeds", {"configured.said": "WARNING: Starlark evaluation error for //a:portable: no such option\n"}),
            ("what is reached cut short, by a Bazel that says nothing of it", {"reached": shown(ROCM[:-1])}),
            ("a rule that was configured and is not in the list of rules", {"kinds": "".join(f"{kind} rule {label}\n" for label, kind in KINDS.items() if label != "//a:portable")}),
            ("what constrains a rule failing", dict(unconstrained, configured=left_out, **{"selected.status": "7"})),
            ("what constrains a rule answered in part", dict(unconstrained, configured=left_out, **{"selected.status": "1"})),
            ("how a rule is constrained failing", dict(unconstrained, configured=left_out, **{"written.status": "7"})),
            ("how a rule is constrained answered in part", dict(unconstrained, configured=left_out, **{"written.status": "1"})),
            ("what constrains a rule left unsaid", {"configured": left_out, "selected": selected({}), "written": written({"//a:portable_test": []})}),
            ("how a rule is constrained left unsaid", {"configured": left_out, "selected": selected({"//a:portable_test": []}), "written": ""}),
        ):
            status, printed, _, _ = check("rocm", **files)
            expect(name, (status, printed), (2, []))
        # A rule left out by a constraint of its own: another CPU by name, and a select on the CPU.
        machine = platform.machine().lower()
        this = check_target_kinds.MACHINES.get(machine, machine)
        other = "aarch64" if this != "aarch64" else "x86_64"
        nvidia_only = {"//:use_hip": [INCOMPATIBLE], DEFAULT: []}
        left_out = shown(moved(CUDA, "//a:nvidia_test", "incompatible"))
        for name, came_to, as_written, wanted in (
            ("an NVIDIA test for another CPU", [f"@platforms//cpu:{other}"], [{DEFAULT: [f"@platforms//cpu:{other}"]}, nvidia_only], (0, [], "7 rules: a cuda build has 4 of them, leaves out 2 as amd-only and 1 by a constraint of their own; 0 problems")),
            ("an NVIDIA test a select on the CPU leaves out", [INCOMPATIBLE], [{f"@platforms//cpu:{other}": [], DEFAULT: [INCOMPATIBLE]}, nvidia_only], (0, [], "7 rules: a cuda build has 4 of them, leaves out 2 as amd-only and 1 by a constraint of their own; 0 problems")),
            (
                "an NVIDIA test for this CPU, left out through what it depends on",
                [f"@platforms//cpu:{this}"],
                [{DEFAULT: [f"@platforms//cpu:{this}"]}, nvidia_only],
                (1, ["//a:nvidia_test is left out of a cuda build and is not tagged amd-only"], "7 rules: a cuda build has 4 of them, leaves out 2 as amd-only and 0 by a constraint of their own; 1 problems"),
            ),
            (
                "a test with the AMD select written out and no tag",
                [INCOMPATIBLE],
                [{"//:use_hip": [], DEFAULT: [INCOMPATIBLE]}],
                (1, ["//a:nvidia_test is left out of a cuda build and is not tagged amd-only"], "7 rules: a cuda build has 4 of them, leaves out 2 as amd-only and 0 by a constraint of their own; 1 problems"),
            ),
        ):
            status, printed, _, last = check("cuda", configured=left_out, selected=selected({"//a:nvidia_test": came_to}), written=written({"//a:nvidia_test": as_written}))
            expect(name, (status, printed, last), wanted)
        # A name may hold what a query reads as an operator: every label is asked for in quotes.
        expect("labels as a query takes them", check_target_kinds.quoted(["//a:b", "//a:c+d", "//a:e=f(g)", '//a:h"i', "//a:j'k", "//a:l m"]), """"//a:b" "//a:c+d" "//a:e=f(g)" '//a:h"i' "//a:j'k" "//a:l m\"""")
        with_space = shown(ROCM) + "@//a:with space compatible as-asked\n"
        status, printed, asked, last = check("rocm", kinds="".join(f"{kind} rule {label}\n" for label, kind in KINDS.items()) + "cc_library rule //a:with space\n", configured=with_space, reached=with_space)
        expect("a rule whose name holds a space", (status, printed, last), (0, [], "8 rules: a rocm build has 5 of them, leaves out 3 as nvidia-only and 0 by a constraint of their own; 0 problems"))
        expect("how it is asked about", '"//a:with space"' in asked[5], True)
        try:
            check_target_kinds.quoted(["//a:b", """//a:c"d'e"""])
            failures.append("a label with both kinds of quote was written into a query")
        except SystemExit as stopped:
            expect("a label with both kinds of quote", stopped.code, 2)
        # A label may hold spaces: what Bazel prints after it is taken from the right.
        spaced = shown(ROCM) + "@elsewhere//:file with space.txt compatible as-asked\n@elsewhere//:kernel for cuda.cu compatible for-cuda\n"
        status, printed, _, _ = check("rocm", reached=spaced)
        expect("labels with spaces among what is reached", (status, printed), (1, ["@elsewhere//:kernel for cuda.cu is configured for CUDA in a rocm build"]))
        # Bazel may print this repository's labels with its sign before them.
        signed = check("cuda", configured=left_out, selected=selected({"@//a:nvidia_test": [f"@platforms//cpu:{other}"]}), written=written({"@//a:nvidia_test": [{DEFAULT: [f"@platforms//cpu:{other}"]}, nvidia_only]}))
        expect("constraints given with the sign before the label", signed[:2], (0, []))
        # Two rules left out at once: each is asked about, and each answer is read.
        both = shown(moved(moved(CUDA, "//a:nvidia_test", "incompatible"), "//a:portable_test", "incompatible"))
        elsewhere = [f"@platforms//cpu:{other}"]
        status, printed, asked, last = check("cuda", configured=both, selected=selected({"//a:nvidia_test": elsewhere, "//a:portable_test": elsewhere}), written=written({"//a:nvidia_test": [{DEFAULT: elsewhere}, nvidia_only], "//a:portable_test": [{DEFAULT: elsewhere}]}))
        expect("two rules for another CPU", (status, printed, last), (0, [], "7 rules: a cuda build has 3 of them, leaves out 2 as amd-only and 2 by a constraint of their own; 0 problems"))
        expect("how the two are asked about", asked[-1], '--output_user_root=/somewhere query set("//a:nvidia_test" "//a:portable_test") --output=streamed_jsonproto --noproto:flatten_selects')
        # Two rules left out at once that are not alike: one is for another CPU, the other names this one and is
        # left out through what it depends on. Each is judged by its own constraints.
        here = [f"@platforms//cpu:{this}"]
        status, printed, _, _ = check("cuda", configured=both, selected=selected({"//a:nvidia_test": elsewhere, "//a:portable_test": here}), written=written({"//a:nvidia_test": [{DEFAULT: elsewhere}, nvidia_only], "//a:portable_test": [{DEFAULT: here}]}))
        expect("two rules left out, one of them through what it depends on", (status, printed), (1, ["//a:portable_test is left out of a cuda build and is not tagged amd-only"]))
        # A plain list is written without a select.
        plain = json.dumps({"type": "RULE", "rule": {"name": "//a:nvidia_test", "attribute": [{"name": "target_compatible_with", "type": "LABEL_LIST", "stringListValue": [f"@platforms//cpu:{other}"]}]}}) + "\n"
        expect("a rule for another CPU, written as a plain list", check("cuda", configured=left_out, selected=selected({"//a:nvidia_test": [f"@platforms//cpu:{other}"]}), written=plain)[:2], (0, []))

    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print("what a build leaves out is held to the two tags as documented")


if __name__ == "__main__":
    main()
