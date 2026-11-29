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
- in a ROCm configuration, nothing the build reaches, in this repository or
  another, is configured for CUDA beside it.

It exits 1 when one of these does not hold and 2 when Bazel could not answer.

One reason besides the backend is allowed for: a rule that names, in
`target_compatible_with`, a CPU or an operating system other than this
host's is left out of every build here, whatever its tag. The Jetson's EGL
test is one. The platform is taken to be the host's, so this is for native
builds. Aliases and test suites are not held to any of it: an alias is its
target, and a suite is its tests.
"""

import argparse
import platform
import shlex
import subprocess
import sys
import tempfile
import xml.etree.ElementTree

TAGS = {"nvidia": "nvidia-only", "amd": "amd-only"}
# Which backend's own targets each configuration leaves out.
LEFT_OUT = {"rocm": "nvidia", "cuda": "amd"}
UNHELD = ("alias", "test_suite")
# A tag as one whole element of the list Bazel matches against, "[a, b]": not part of a longer tag.
TAGGED = '(\\[| ){tag}(,|\\])'
# A constraint on the CPU or the operating system, by its label.
PLATFORM = "@platforms//(cpu|os):"
MACHINES = {"x86_64": "x86_64", "amd64": "x86_64", "aarch64": "aarch64", "arm64": "aarch64"}
FORMAT = """def format(target):
    options = build_options(target)
    state = "incompatible" if "IncompatiblePlatformProvider" in providers(target) else "compatible"
    return "%s %s %s" % (target.label, state, "for-cuda" if options and options.get("//:cuda_only") else "as-asked")
"""


def local(label):
    """A label of this repository as queries print it, or None for another repository's."""
    label = label[1:] if label.startswith("@//") else label
    return label if label.startswith("//") else None


def elsewhere(constraints, cpu, system):
    """The rules whose own constraints leave them out on this CPU and operating system.

    `constraints` maps a rule to the labels in its `target_compatible_with`.
    """
    here = {f"@platforms//cpu:{cpu}", f"@platforms//os:{system}"}
    return {rule for rule, labels in constraints.items() if any(label.startswith(("@platforms//cpu:", "@platforms//os:")) and label not in here for label in labels)}


def problems(configuration, kinds, tagged, asked, reached=(), excluded=frozenset()):
    """What is wrong, one line each.

    `kinds` maps every rule's label to its kind. `tagged` maps "nvidia" and
    "amd" to the labels carrying that tag. `asked` is what Bazel made of the
    rules in the configuration asked for: (label, "compatible" or
    "incompatible"). `reached` is every label the build reaches that is
    configured for CUDA beside the configuration asked for. `excluded` are the
    rules their own CPU or operating system leaves out here.
    """
    found = []
    held = {label for label, kind in kinds.items() if kind not in UNHELD}
    for label in sorted(tagged["nvidia"] & tagged["amd"]):
        found.append(f"{label} is tagged for both backends")
    for name, labels in sorted(tagged.items()):
        for label in sorted(labels - set(kinds)):
            found.append(f"{label} is tagged {TAGS[name]} and is not a rule of this workspace")
    states = {}
    for label, state in asked:
        states.setdefault(label, set()).add(state)
    for label in sorted(label for label, seen in states.items() if len(seen) > 1 and label in held):
        found.append(f"{label} is both built and left out in one {configuration} build")
    for label in sorted(held - set(states)):
        found.append(f"{label} cannot be configured for {configuration}")
    incompatible = {label for label, seen in states.items() if "incompatible" in seen} & held
    compatible = {label for label, seen in states.items() if "compatible" in seen} & held
    other = LEFT_OUT[configuration]
    declared = tagged[other] & held
    for label in sorted(incompatible - declared - excluded):
        found.append(f"{label} is left out of a {configuration} build and is not tagged {TAGS[other]}")
    for label in sorted(declared & compatible):
        found.append(f"{label} is tagged {TAGS[other]} and a {configuration} build would build it")
    if not compatible:
        found.append(f"a {configuration} build builds nothing")
    if configuration == "rocm":
        for label in sorted(set(reached)):
            found.append(f"{label} is configured for CUDA in a rocm build")
    return found


def answer(command, partial=False):
    """What a Bazel command prints, by line. `partial` takes what a command that failed printed all the same."""
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if done.returncode and not (partial and done.stdout.strip()):
        # Not a problem with the tags: the check could not be made.
        sys.stderr.write(done.stderr)
        print(f"{' '.join(command)} failed (exit {done.returncode})", file=sys.stderr)
        sys.exit(2)
    return [line for line in done.stdout.splitlines() if line], done.stderr


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("configuration", choices=sorted(LEFT_OUT))
    parser.add_argument("--bazel", default="bazelisk", help="how Bazel is started, with its startup options")
    arguments, flags = parser.parse_known_args()
    bazel = shlex.split(arguments.bazel)
    kinds = {}
    for line in answer(bazel + ["query", "kind(rule, //...)", "--output=label_kind"])[0]:
        kind, _, label = line.split(" ", 2)
        kinds[label] = kind
    tagged = {name: set(answer(bazel + ["query", f'attr(tags, "{TAGGED.format(tag=tag)}", //...)'])[0]) for name, tag in TAGS.items()}
    listed = "\n".join(answer(bazel + ["query", f'attr(target_compatible_with, "{PLATFORM}", //...)', "--output=xml"])[0])
    constraints = {rule.get("name"): [item.get("value") for item in rule.findall("./list[@name='target_compatible_with']/label")] for rule in xml.etree.ElementTree.fromstring(listed).iter("rule")}
    excluded = elsewhere(constraints, MACHINES.get(platform.machine().lower(), platform.machine().lower()), platform.system().lower())
    with tempfile.NamedTemporaryFile("w", suffix=".cquery") as layout:
        layout.write(FORMAT)
        layout.flush()
        shape = ["--output=starlark", f"--starlark:file={layout.name}"]
        # The rules of //... in the configuration asked for, each once. --keep_going: a rule that cannot be
        # configured is reported below by its absence, with the others.
        rules, said = answer(bazel + ["cquery", *flags, "config(//..., target)", "--keep_going", *shape], partial=True)
        # Everything the build reaches from there, in this repository and outside it, however it is
        # configured on the way.
        closure, _ = answer(bazel + ["cquery", *flags, "deps(config(//..., target))", "--keep_going", *shape], partial=True)
    asked = [(local(label), state) for label, state, _ in (line.split(" ") for line in rules) if local(label)]
    reached = [local(label) or label for label, _, how in (line.split(" ") for line in closure) if how == "for-cuda"]
    found = problems(arguments.configuration, kinds, tagged, asked, reached, excluded)
    if found:
        # What Bazel said while configuring is only of interest when something is wrong.
        sys.stderr.write(said)
    for problem in found:
        print(problem)
    held = [label for label, kind in kinds.items() if kind not in UNHELD]
    left_out = len(tagged[LEFT_OUT[arguments.configuration]] & set(held))
    print(f"{len(held)} rules: a {arguments.configuration} build has {len(held) - left_out} of them and leaves out {left_out}; {len(found)} problems", file=sys.stderr)
    sys.exit(1 if found else 0)


if __name__ == "__main__":
    main()
