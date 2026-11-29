#!/usr/bin/env python3
"""Check that what a build leaves out is what says it belongs to the other backend.

    scripts/check_target_kinds.py rocm|cuda [--bazel 'bazelisk ...'] [BAZEL FLAG ...]

bazel/backend.bzl describes the two tags, `nvidia-only` and `amd-only`. Bazel
leaves a target out of a configuration it is incompatible with, and with it,
without a word, everything that depends on it. So in the configuration named,
with the flags given, this asks Bazel what it would leave out and holds that
to the tags:

- every rule in the workspace can be configured, so nothing is left out by
  failing instead;
- the rules Bazel finds incompatible are exactly the ones tagged for the other
  backend: `nvidia-only` in a ROCm configuration, `amd-only` in a CUDA one;
- no rule is tagged for both;
- the build is not empty;
- in a ROCm configuration, nothing is configured for CUDA beside it.

A rule that names a CPU or an operating system in `target_compatible_with` may
be left out for that reason, whatever its tag: the Jetson's EGL test is left
out of every x86-64 build. Aliases and test suites are not held to any of
this: an alias is its target, and a suite is its tests.
"""

import argparse
import shlex
import subprocess
import sys
import tempfile

TAGS = {"nvidia": "nvidia-only", "amd": "amd-only"}
# Which backend's own targets each configuration leaves out.
LEFT_OUT = {"rocm": "nvidia", "cuda": "amd"}
UNHELD = ("alias", "test_suite")
FORMAT = """def format(target):
    options = build_options(target)
    state = "incompatible" if "IncompatiblePlatformProvider" in providers(target) else "compatible"
    return "%s %s %s" % (target.label, state, "for-cuda" if options and options.get("//:cuda_only") else "as-asked")
"""


def problems(configuration, kinds, tagged, configured, elsewhere=frozenset()):
    """What is wrong, one line each.

    `kinds` maps every rule's label to its kind. `tagged` maps "nvidia" and
    "amd" to the labels carrying that tag. `configured` is what Bazel made of
    the rules in this configuration: (label, "compatible" or "incompatible",
    whether it was configured for CUDA beside the configuration asked for).
    `elsewhere` are the rules that name a CPU or an operating system of their
    own.
    """
    found = []
    held = {label for label, kind in kinds.items() if kind not in UNHELD}
    for label in sorted(tagged["nvidia"] & tagged["amd"]):
        found.append(f"{label} is tagged for both backends")
    for name, labels in sorted(tagged.items()):
        for label in sorted(labels - set(kinds)):
            found.append(f"{label} is tagged {TAGS[name]} and is not a rule of this workspace")
    asked = {label: state for label, state, beside in configured if not beside}
    for label in sorted(held - set(asked)):
        found.append(f"{label} cannot be configured for {configuration}")
    incompatible = {label for label, state in asked.items() if state == "incompatible"} & held
    other = LEFT_OUT[configuration]
    declared = tagged[other] & held
    for label in sorted(incompatible - declared - elsewhere):
        found.append(f"{label} is left out of a {configuration} build and is not tagged {TAGS[other]}")
    for label in sorted(declared - incompatible):
        found.append(f"{label} is tagged {TAGS[other]} and a {configuration} build would build it")
    if not {label for label, state in asked.items() if state == "compatible"} & held:
        found.append(f"a {configuration} build builds nothing")
    if configuration == "rocm":
        for label in sorted({label for label, _, beside in configured if beside}):
            found.append(f"{label} is configured for CUDA in a rocm build")
    return found


def lines(command):
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if done.returncode:
        sys.stderr.write(done.stderr)
        sys.exit(f"{' '.join(command)} failed (exit {done.returncode})")
    return [line for line in done.stdout.splitlines() if line]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("configuration", choices=sorted(LEFT_OUT))
    parser.add_argument("--bazel", default="bazelisk", help="how Bazel is started, with its startup options")
    arguments, flags = parser.parse_known_args()
    bazel = shlex.split(arguments.bazel)
    kinds = {}
    for line in lines(bazel + ["query", "kind(rule, //...)", "--output=label_kind"]):
        kind, _, label = line.split(" ", 2)
        kinds[label] = kind
    tagged = {name: set(lines(bazel + ["query", f'attr(tags, "\\b{tag}\\b", //...)'])) for name, tag in TAGS.items()}
    with tempfile.NamedTemporaryFile("w", suffix=".cquery") as layout:
        layout.write(FORMAT)
        layout.flush()
        # What this build reaches from //... as the build configures it, and however that is configured
        # on the way. The pattern alone would also match what an earlier command left in the server in
        # another configuration. --keep_going: a rule that cannot be configured is reported below by its
        # absence, with the others.
        done = subprocess.run(
            bazel + ["cquery", *flags, "kind(rule, deps(config(//..., target)))", "--keep_going", "--output=starlark", f"--starlark:file={layout.name}"],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
    configured = []
    for line in done.stdout.splitlines():
        label, state, how = line.split(" ")
        if label.lstrip("@").startswith("//"):
            configured.append((label.lstrip("@"), state, how == "for-cuda"))
    if not configured:
        sys.stderr.write(done.stderr)
        sys.exit(f"bazel cquery printed nothing (exit {done.returncode})")
    elsewhere = set(lines(bazel + ["query", 'attr(target_compatible_with, "@platforms//(cpu|os):", //...)']))
    found = problems(arguments.configuration, kinds, tagged, configured, elsewhere)
    if found:
        # What Bazel said while configuring is only of interest when something is wrong.
        sys.stderr.write(done.stderr)
    for problem in found:
        print(problem)
    held = [label for label, kind in kinds.items() if kind not in UNHELD]
    left_out = len(tagged[LEFT_OUT[arguments.configuration]] & set(held))
    print(f"{len(held)} rules: a {arguments.configuration} build has {len(held) - left_out} of them and leaves out {left_out}; {len(found)} problems", file=sys.stderr)
    sys.exit(1 if found else 0)


if __name__ == "__main__":
    main()
