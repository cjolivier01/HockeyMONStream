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

One reason besides the backend is allowed for: a rule left out by a
constraint of its own that is not the backend's. The Jetson's EGL test names
the aarch64 CPU; a preview test selects on x86-64. For each rule that is left
out without the other backend's tag, Bazel is asked two more things: what its
`target_compatible_with` came to in this configuration, and how it is written.
The rule is excused when what it came to holds `@platforms//:incompatible`, or
a CPU or operating system other than this host's, and no `select` on the
backend put it there. A rule left out only through what it depends on is never
excused. The platform is taken to be the host's, so a constraint that names a
CPU or a system is read rightly in native builds only. Aliases and test suites
are not held to any of it: an alias is its target, and a suite is its tests.
"""

import argparse
import json
import platform
import re
import shlex
import subprocess
import sys
import tempfile

TAGS = {"nvidia": "nvidia-only", "amd": "amd-only"}
# Which backend's own targets each configuration leaves out.
LEFT_OUT = {"rocm": "nvidia", "cuda": "amd"}
UNHELD = ("alias", "test_suite")
# A tag as one whole element of the list Bazel matches against, "[a, b]": not part of a longer tag.
TAGGED = '(\\[| ){tag}(,|\\])'
# A constraint on the CPU or the operating system, by its label.
PLATFORM = "@platforms//(cpu|os):"
INCOMPATIBLE = "@platforms//:incompatible"
DEFAULT = "//conditions:default"
# The conditions that tell the backends apart, by the end of their labels: both are true in a ROCm
# configuration and false in a CUDA one. bazel/backend.bzl selects on the first.
BACKEND = (":use_hip", ":use_jetson_hip")
MACHINES = {"x86_64": "x86_64", "amd64": "x86_64", "aarch64": "aarch64", "arm64": "aarch64"}
# The names @platforms gives one CPU: `aarch64` there is an alias of `arm64`, and a rule may use either.
ALSO_NAMED = {"aarch64": ("aarch64", "arm64")}
# With --keep_going Bazel says 1 when it could not configure everything and has answered for the rest.
ANSWERED_IN_PART = 1
# What Bazel says, on a successful command too, when the text below could not be worked out for a target: it
# leaves that target out of its answer and goes on.
LEFT_OUT_OF_THE_ANSWER = "Starlark evaluation error"
# A package group has no providers and a source file no options: neither may make Bazel leave it out.
FORMAT = """def format(target):
    options = build_options(target)
    state = "incompatible" if "IncompatiblePlatformProvider" in (providers(target) or {}) else "compatible"
    return "%s %s %s" % (target.label, state, "for-cuda" if options and options.get("//:cuda_only") else "as-asked")
"""


def local(label):
    """A label of this repository as queries print it, or None for another repository's.

    A query prints "//a:b"; a configured query, the canonical "@@//a:b", which
    Bazel 6 wrote "@//a:b".
    """
    for canonical in ("@@//", "@//"):
        if label.startswith(canonical):
            return label[len(canonical) - 2:]
    return label if label.startswith("//") else None


def unmet(labels, here):
    """Whether one of these constraints leaves a rule out on this host: `here` are the host's CPU and system."""
    return any(label == INCOMPATIBLE or (re.match(PLATFORM, label) and label not in here) for label in labels)


def by_the_backend(written, configuration, here=frozenset()):
    """Whether a `select` on the backend puts a constraint that leaves the rule out into its constraints here.

    `written` is the attribute as Bazel lists it unresolved: one dictionary of
    condition to labels for each `select`, a plain list among them being one
    with the default condition alone. None when a `select` names the backend
    among other conditions, which this does not try to read.
    """
    for conditions in written:
        named = [condition for condition in conditions if condition.endswith(BACKEND)]
        if not named:
            continue
        if len(named) > 1 or set(conditions) - set(named) - {DEFAULT}:
            return None
        chosen = conditions[named[0]] if configuration == "rocm" else conditions.get(DEFAULT, [])
        if unmet(chosen, here):
            return True
    return False


def left_out_by_itself(selected, written, configuration, cpu, system):
    """Whether a rule's own constraints, and not the backend's, leave it out of this configuration on this host.

    `selected` is what its `target_compatible_with` came to in the configuration.
    """
    here = {f"@platforms//cpu:{name}" for name in ALSO_NAMED.get(cpu, (cpu,))} | {f"@platforms//os:{system}"}
    if by_the_backend(written, configuration, here) is not False:
        # The backend leaves it out, or may: that takes the tag.
        return False
    return unmet(selected, here)


def problems(configuration, kinds, tagged, asked, reached=(), excluded=frozenset()):
    """What is wrong, one line each.

    `kinds` maps every rule's label to its kind. `tagged` maps "nvidia" and
    "amd" to the labels carrying that tag. `asked` is what Bazel made of the
    rules in the configuration asked for: (label, "compatible" or
    "incompatible"). `reached` is every label the build reaches that is
    configured for CUDA beside the configuration asked for. `excluded` are the
    rules their own constraints leave out here.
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


def counted(configuration, kinds, tagged, asked, excluded=frozenset()):
    """How many rules the build has, leaves out for the other backend, and leaves out for a constraint of their own."""
    held = {label for label, kind in kinds.items() if kind not in UNHELD}
    built = {label for label, state in asked if state == "compatible"} & held
    left_out = {label for label, state in asked if state == "incompatible"} & held
    for_the_backend = left_out & tagged[LEFT_OUT[configuration]]
    return len(held), len(built), len(for_the_backend), len((left_out - for_the_backend) & set(excluded))


def answer(command, partial=False):
    """What a Bazel command prints, by line. `partial` takes what a command printed that could answer only in part.

    Only the question about the rules of //... may be answered in part: every rule is then accounted for by name.
    """
    done = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if done.returncode and not (partial and done.returncode == ANSWERED_IN_PART and done.stdout.strip()):
        # Not a problem with the tags: the check could not be made.
        unanswered(f"{' '.join(command)} failed (exit {done.returncode})", done.stderr)
    return [line for line in done.stdout.splitlines() if line], done.stderr


def whole(lines, said, what):
    """`lines` when Bazel left no target out of this answer for want of its text; the check ends otherwise."""
    if LEFT_OUT_OF_THE_ANSWER in said:
        unanswered(f"Bazel left targets out of {what}", said)
    return lines


def quoted(labels):
    """Labels as one argument of a query's set(): each in quotes, since a name may hold what a query reads as an operator.

    A query has no way to write a quote inside quotes of the same kind, so a
    name that holds one kind goes in the other, and one that holds both cannot
    be asked about.
    """
    words = []
    for label in labels:
        if '"' in label and "'" in label:
            unanswered(f"{label} holds both kinds of quote and cannot be written in a query")
        words.append(f"'{label}'" if '"' in label else f'"{label}"')
    return " ".join(words)


def unanswered(why, said=""):
    sys.stderr.write(said)
    print(why, file=sys.stderr)
    sys.exit(2)


def constraints_of(bazel, flags, labels):
    """For each of these rules: what `target_compatible_with` came to in the configuration, and how it is written."""
    listed = quoted(labels)
    configured, _ = answer(bazel + ["cquery", *flags, f"config(set({listed}), target)", "--output=jsonproto"])
    selected = {}
    for result in json.loads("\n".join(configured)).get("results", []):
        rule = result.get("target", {}).get("rule", {})
        selected[local(rule.get("name", ""))] = [label for attribute in rule.get("attribute", []) if attribute.get("name") == "target_compatible_with" for label in attribute.get("stringListValue", [])]
    written = {}
    for line in answer(bazel + ["query", f"set({listed})", "--output=streamed_jsonproto", "--noproto:flatten_selects"])[0]:
        rule = json.loads(line).get("rule", {})
        # Only an attribute with a select in it has a list of them; a plain list has nothing for the backend to choose.
        written[local(rule.get("name", ""))] = [
            {entry.get("label", ""): entry.get("stringListValue", []) for entry in element.get("entries", [])}
            for attribute in rule.get("attribute", [])
            if attribute.get("name") == "target_compatible_with"
            for element in attribute.get("selectorList", {}).get("elements", [])
        ]
    missing = sorted(label for label in labels if label not in selected or label not in written)
    if missing:
        unanswered(f"Bazel did not say what constrains {', '.join(missing)}")
    return selected, written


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
    with tempfile.NamedTemporaryFile("w", suffix=".cquery") as layout, tempfile.NamedTemporaryFile("w", suffix=".query") as question:
        layout.write(FORMAT)
        layout.flush()
        shape = ["--output=starlark", f"--starlark:file={layout.name}"]
        # The rules of //... in the configuration asked for, each once. --keep_going: a rule that cannot be
        # configured is reported below by its absence, with the others.
        rules, said = answer(bazel + ["cquery", *flags, "config(//..., target)", "--keep_going", *shape], partial=True)
        whole(rules, said, "its answer about the rules")
        # A label may hold spaces; the two words after it do not.
        asked = [(local(label), state) for label, state, _ in (line.rsplit(" ", 2) for line in rules) if local(label)]
        # Bazel configured these, so its list of rules has them. One that it lacks was cut short.
        unlisted = {label for label, _ in asked} - set(kinds)
        if unlisted:
            unanswered(f"Bazel's list of rules lacks {len(unlisted)} that it configured, {sorted(unlisted)[0]} among them")
        # Everything the build reaches from those rules, in this repository and outside it, however it is
        # configured on the way. They are asked for by name, in a file since there are many, so that Bazel
        # has nothing it cannot configure and no reason to answer in part: an answer in part cannot be
        # told from a whole one, and this one has to succeed.
        question.write("deps(config(set(%s), target))" % quoted(sorted({label for label, _ in asked})))
        question.flush()
        closure = [line.rsplit(" ", 2) for line in whole(*answer(bazel + ["cquery", *flags, f"--query_file={question.name}", *shape]), "its answer about what the build reaches")]
    cut_short = {label for label, _ in asked} - {local(label) for label, _, _ in closure}
    if cut_short:
        unanswered(f"what the build reaches lacks {len(cut_short)} of the rules it starts from, {sorted(cut_short)[0]} among them")
    reached = [local(label) or label for label, _, how in closure if how == "for-cuda"]
    # The rules left out without the other backend's tag: is each left out by a constraint of its own?
    held = {label for label, kind in kinds.items() if kind not in UNHELD}
    unexplained = sorted(({label for label, state in asked if state == "incompatible"} & held) - tagged[LEFT_OUT[arguments.configuration]])
    excluded = set()
    if unexplained:
        selected, written = constraints_of(bazel, flags, unexplained)
        machine = platform.machine().lower()
        excluded = {label for label in unexplained if left_out_by_itself(selected[label], written[label], arguments.configuration, MACHINES.get(machine, machine), platform.system().lower())}
    found = problems(arguments.configuration, kinds, tagged, asked, reached, excluded)
    if found:
        # What Bazel said while configuring is only of interest when something is wrong.
        sys.stderr.write(said)
    for problem in found:
        print(problem)
    total, built, for_the_backend, for_itself = counted(arguments.configuration, kinds, tagged, asked, excluded)
    print(
        f"{total} rules: a {arguments.configuration} build has {built} of them, leaves out {for_the_backend} as {TAGS[LEFT_OUT[arguments.configuration]]}"
        f" and {for_itself} by a constraint of their own; {len(found)} problems",
        file=sys.stderr,
    )
    sys.exit(1 if found else 0)


if __name__ == "__main__":
    main()
