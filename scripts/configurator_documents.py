#!/usr/bin/env python3
"""Compare the configurator's resolved document of the NVIDIA application with the AMD application's.

    configurator_documents.py compare NVIDIA_REPORT AMD_REPORT --differences TABLE [--run base]

A report is what scripts/configurator_guard.py writes for one capture program: for each launch a directory
REPORT/<run>/<case> with the resolved document (configuration/stage-0-0.yaml), the status the configuration
ended with, the exit status, the launch's HSTREAM_ records and the inventories of its game and output trees.
Both reports are of one game, one set of configuration files and the same launches.

The two applications are one application built for two backends, so their documents are the same but for
what a backend's side answers differently. Every such difference is named: TABLE (YAML,
scripts/configurator_backend_differences.yaml for the reference game) holds one rule for each, with the
class of difference it is, its reason, and, where a later unit of the plan takes the difference out, that
unit. The comparison fails on a difference that no rule names, on one that two rules name, and on a rule
that names nothing in a case it is written for: the table is the list of differences, no shorter and no
longer. The table also lists text that is the same in both documents and that only one backend means; each
such entry is held to the documents too.

What is compared, case by case:
- the documents, as trees: every scalar by its path, with its text, its quoting and an explicit tag; the
  order of the keys both have in a map; and which places of a document are one node written twice (an
  anchor and its aliases), which is read as the node's content in each place;
- the status and the exit status;
- the records, in order, each line whole (a timing record without its time, as the reports keep them);
- the inventories of the game and of the output tree, by name and content.
The directory a report's launches ran in is written `<work>` on both sides before anything is compared.

Exit status: 0 where every difference is named once and every rule names one; 1 otherwise; 2 where a report
or the table cannot be read.
"""

import argparse
import copy
import difflib
import fnmatch
import json
from pathlib import Path
import re
import sys

import yaml

WORK = "<work>"
# The parts of a case a rule can name a difference in.
PARTS = ("document", "order", "shared", "status", "exit", "records", "game", "output")
# A value a side does not have.
ABSENT = None


class Unreadable(Exception):
    """A report or a table that cannot be compared: said in one line, exit status 2."""


def scalar_text(event):
    """One scalar as the comparison keeps it: its text, in quotes where it was written so, behind its tag
    where it was given one. A plain scalar is its text alone, so `1`, `"1"` and `!!str 1` are three values,
    and an empty value is not an empty string."""
    text = event.value if event.style is None else json.dumps(event.value)
    if event.style in ("|", ">"):
        text = event.style + text
    return text if event.tag is None else f"{event.tag} {text}"


def document_tree(text):
    """A YAML document as nested dicts (in the document's key order), lists and scalar texts, and the
    places where it writes a node a second time: the dotted path of each alias with the path of the node
    it is. An alias reads as the content of its node. A key a map holds twice is `key` and `key#2`."""
    try:
        events = list(yaml.parse(text, Loader=yaml.BaseLoader))
    except yaml.YAMLError as error:
        raise Unreadable(f"not a YAML document: {' '.join(str(error).split())}") from None
    position = 0
    anchors, shared = {}, {}

    def node(path):
        nonlocal position
        event = events[position]
        position += 1
        if isinstance(event, yaml.AliasEvent):
            if event.anchor not in anchors:
                raise Unreadable(f"the document has an alias of no node: {event.anchor}")
            shared[dotted(path)] = dotted(anchors[event.anchor][0])
            return copy.deepcopy(anchors[event.anchor][1])
        if isinstance(event, yaml.ScalarEvent):
            value = scalar_text(event)
        elif isinstance(event, yaml.SequenceStartEvent):
            value = []
            while not isinstance(events[position], yaml.SequenceEndEvent):
                value.append(node(path + (str(len(value)),)))
            position += 1
        elif isinstance(event, yaml.MappingStartEvent):
            value = {}
            while not isinstance(events[position], yaml.MappingEndEvent):
                key = node(path + ("(a key)",))
                if not isinstance(key, str):
                    raise Unreadable("a key of the document is not a scalar")
                # A map can hold a key twice: the configurator's document does, where a structural file
                # writes one twice. Each stays, the later ones numbered: `key#2`.
                again, first = 1, key
                while key in value:
                    again += 1
                    key = f"{first}#{again}"
                value[key] = node(path + (key,))
            position += 1
        else:
            raise Unreadable(f"the document holds what the comparison does not read: {type(event).__name__}")
        if event.anchor is not None:
            anchors[event.anchor] = (path, value)
        return value

    kinds = [type(event) for event in events[:2]] + [type(event) for event in events[-2:]]
    if kinds != [yaml.StreamStartEvent, yaml.DocumentStartEvent, yaml.DocumentEndEvent, yaml.StreamEndEvent]:
        raise Unreadable("not one YAML document")
    position = 2
    tree = node(())
    if position != len(events) - 2:
        raise Unreadable("not one YAML document")
    return tree, shared


def leaves(tree, path=()):
    """Every scalar of a tree with its path, a tuple of keys and list positions. A map or a list without
    an entry is a leaf of its own."""
    if isinstance(tree, dict):
        if not tree:
            yield path, "{}"
        for key, value in tree.items():
            yield from leaves(value, path + (key,))
    elif isinstance(tree, list):
        if not tree:
            yield path, "[]"
        for index, value in enumerate(tree):
            yield from leaves(value, path + (str(index),))
    else:
        yield path, tree


def maps(tree, path=()):
    """Every map of a tree with its path and its keys in order."""
    if isinstance(tree, dict):
        yield path, list(tree)
        for key, value in tree.items():
            yield from maps(value, path + (key,))
    elif isinstance(tree, list):
        for index, value in enumerate(tree):
            yield from maps(value, path + (str(index),))


def dotted(path):
    return ".".join(path)


class Difference:
    """One thing the two sides of a case do not agree on: the part it is in, where in that part, and each
    side's value, ABSENT where the side has none."""

    def __init__(self, part, where, nvidia, amd):
        self.part, self.where, self.nvidia, self.amd = part, where, nvidia, amd

    def __repr__(self):
        show = lambda value: "(absent)" if value is ABSENT else value
        where = f" {self.where}" if self.where else ""
        return f"{self.part}{where}: nvidia {show(self.nvidia)} | amd {show(self.amd)}"


def document_differences(nvidia, amd):
    """The scalars the two trees do not share, and the maps whose common keys stand in another order."""
    found = []
    ours, theirs = dict(leaves(nvidia)), dict(leaves(amd))
    for path in sorted(ours.keys() | theirs.keys()):
        if ours.get(path, ABSENT) != theirs.get(path, ABSENT):
            found.append(Difference("document", dotted(path), ours.get(path, ABSENT), theirs.get(path, ABSENT)))
    their_maps = dict(maps(amd))
    for path, keys in maps(nvidia):
        if path not in their_maps:
            continue
        common = set(keys) & set(their_maps[path])
        first = [key for key in keys if key in common]
        second = [key for key in their_maps[path] if key in common]
        if first != second:
            found.append(Difference("order", dotted(path), " ".join(first), " ".join(second)))
    return found


def record_differences(nvidia, amd):
    """The records one side printed and the other did not, each as a difference of its own. A record that
    both printed in another place is one of each."""
    found = []
    matcher = difflib.SequenceMatcher(None, nvidia, amd, autojunk=False)
    for tag, first, last, other_first, other_last in matcher.get_opcodes():
        if tag == "equal":
            continue
        found += [Difference("records", "", record, ABSENT) for record in nvidia[first:last]]
        found += [Difference("records", "", ABSENT, record) for record in amd[other_first:other_last]]
    return found


def inventory_differences(part, nvidia, amd):
    found = []
    for name in sorted(nvidia.keys() | amd.keys()):
        ours = " ".join(nvidia[name]) if name in nvidia else ABSENT
        theirs = " ".join(amd[name]) if name in amd else ABSENT
        if ours != theirs:
            found.append(Difference(part, name, ours, theirs))
    return found


class Case:
    """What one launch left in a report, with the report's work directory written `<work>`."""

    def __init__(self, directory, work):
        def read(name):
            path = directory / name
            try:
                return path.read_text().replace(work, WORK)
            except (OSError, UnicodeDecodeError) as error:
                raise Unreadable(f"{path}: {error}") from None

        def inventory(name):
            try:
                loaded = json.loads(read(name))
            except ValueError as error:
                raise Unreadable(f"{directory / name}: {error}") from None
            if not isinstance(loaded, dict) or not all(
                    isinstance(entry, list) and all(isinstance(word, str) for word in entry)
                    for entry in loaded.values()):
                raise Unreadable(f"{directory / name}: not an inventory")
            return loaded

        try:
            self.document, self.shared = document_tree(read("configuration/stage-0-0.yaml"))
        except Unreadable as error:
            raise Unreadable(f"{directory / 'configuration/stage-0-0.yaml'}: {error}") from None
        self.status = read("configuration/stage-0.status").strip()
        self.exit = read("exit").strip()
        self.records = read("protocol").splitlines()
        self.game = inventory("game.json")
        self.output = inventory("output.json")


def case_differences(nvidia, amd):
    """Every difference between the two sides of one case, in the order of PARTS."""
    found = document_differences(nvidia.document, amd.document)
    for path in sorted(nvidia.shared.keys() | amd.shared.keys()):
        if nvidia.shared.get(path, ABSENT) != amd.shared.get(path, ABSENT):
            found.append(Difference("shared", path, nvidia.shared.get(path, ABSENT), amd.shared.get(path, ABSENT)))
    if nvidia.status != amd.status:
        found.append(Difference("status", "", nvidia.status, amd.status))
    if nvidia.exit != amd.exit:
        found.append(Difference("exit", "", nvidia.exit, amd.exit))
    found += record_differences(nvidia.records, amd.records)
    found += inventory_differences("game", nvidia.game, amd.game)
    found += inventory_differences("output", nvidia.output, amd.output)
    return found


class Value:
    """What a rule says of one side's value: `any` (the default), `absent`, `{is: TEXT}` or
    `{matches: PATTERN}`, a pattern for the whole value."""

    def __init__(self, written, context):
        self.kind, self.text = "any", None
        if written is None or written == "any":
            return
        if written == "absent":
            self.kind = "absent"
        elif isinstance(written, dict) and len(written) == 1 and next(iter(written)) in ("is", "matches") and \
                isinstance(next(iter(written.values())), str):
            self.kind, self.text = next(iter(written.items()))
            if self.kind == "matches":
                try:
                    self.pattern = re.compile(self.text)
                except re.error as error:
                    raise Unreadable(f"{context}: not a pattern: {error}") from None
        else:
            raise Unreadable(f"{context}: a value is `any`, `absent`, {{is: TEXT}} or {{matches: PATTERN}}")

    def takes(self, value):
        if self.kind == "any":
            return True
        if self.kind == "absent":
            return value is ABSENT
        if value is ABSENT:
            return False
        return value == self.text if self.kind == "is" else self.pattern.fullmatch(value) is not None


class Rule:
    """One named difference: the part of a case it is in, where in that part (a pattern over the dotted
    path of a document's scalar or map, or over a file's name; nothing for the status, the exit status
    and the records), what each side has there, the cases it is in, the class of difference it is, why,
    and the unit that takes it out where one does."""

    KEYS = {"name", "class", "reason", "until", "cases", "nvidia", "amd"} | set(PARTS)

    def __init__(self, written, number):
        context = f"rule {number}"
        if not isinstance(written, dict) or not all(isinstance(key, str) for key in written):
            raise Unreadable(f"{context}: not a map")
        if isinstance(written.get("name"), str):
            context = f"rule {written['name']}"
        unknown = sorted(set(written) - self.KEYS)
        if unknown:
            raise Unreadable(f"{context}: does not take {', '.join(unknown)}")
        parts = [part for part in PARTS if part in written]
        if len(parts) != 1:
            raise Unreadable(f"{context}: names one of {', '.join(PARTS)}")
        self.part = parts[0]
        for key in ("name", "class", "reason"):
            if not isinstance(written.get(key), str) or not written[key].strip():
                raise Unreadable(f"{context}: has no {key}")
        self.name, self.reason = written["name"], " ".join(written["reason"].split())
        self.kind = " ".join(written["class"].split())
        self.until = written.get("until")
        if self.until is not None and (not isinstance(self.until, str) or not self.until.strip()):
            raise Unreadable(f"{context}: `until` names the unit that takes the difference out")
        cases = written.get("cases")
        if not isinstance(cases, list) or not cases or not all(isinstance(case, str) for case in cases) or \
                len(set(cases)) != len(cases):
            raise Unreadable(f"{context}: `cases` is a list of the cases the difference is in, each once")
        self.cases = cases
        where = written[self.part]
        if self.part in ("status", "exit", "records"):
            if where is not None:
                raise Unreadable(f"{context}: `{self.part}` takes no place: write `{self.part}:` and the two values")
            self.where = None
        elif not isinstance(where, str) or not where:
            raise Unreadable(f"{context}: `{self.part}` is a path or a name, with * for any text")
        else:
            self.where = where
        self.nvidia = Value(written.get("nvidia"), f"{context}, nvidia")
        self.amd = Value(written.get("amd"), f"{context}, amd")

    def names(self, difference):
        return (difference.part == self.part and
                (self.where is None or fnmatch.fnmatchcase(difference.where, self.where)) and
                self.nvidia.takes(difference.nvidia) and self.amd.takes(difference.amd))


class Same:
    """Text that is the same in both documents and that only one backend means: a pattern over the dotted
    path, the value where the entry is of one value, the cases, and what it means to whom."""

    KEYS = {"name", "reason", "cases", "document", "value"}

    def __init__(self, written, number):
        context = f"same text {number}"
        if not isinstance(written, dict) or not all(isinstance(key, str) for key in written):
            raise Unreadable(f"{context}: not a map")
        if isinstance(written.get("name"), str):
            context = f"same text {written['name']}"
        unknown = sorted(set(written) - self.KEYS)
        if unknown:
            raise Unreadable(f"{context}: does not take {', '.join(unknown)}")
        for key in ("name", "reason", "document"):
            if not isinstance(written.get(key), str) or not written[key].strip():
                raise Unreadable(f"{context}: has no {key}")
        self.name, self.reason, self.where = written["name"], " ".join(written["reason"].split()), written["document"]
        cases = written.get("cases")
        if not isinstance(cases, list) or not cases or not all(isinstance(case, str) for case in cases) or \
                len(set(cases)) != len(cases):
            raise Unreadable(f"{context}: `cases` is a list of the cases the text is in, each once")
        self.cases = cases
        self.value = Value(written.get("value"), f"{context}, value")
        if self.value.kind == "absent":
            raise Unreadable(f"{context}: text that is in neither document is not text")

    def found(self, nvidia, amd):
        """The paths of the scalars this entry is about that both documents hold with one text."""
        theirs = dict(leaves(amd))
        return [dotted(path) for path, text in leaves(nvidia)
                if fnmatch.fnmatchcase(dotted(path), self.where) and self.value.takes(text) and
                theirs.get(path, ABSENT) == text]


def read_table(path):
    try:
        written = yaml.safe_load(Path(path).read_text())
    except (OSError, UnicodeDecodeError, yaml.YAMLError) as error:
        raise Unreadable(f"{path}: {' '.join(str(error).split())}") from None
    if not isinstance(written, dict) or set(written) - {"differences", "same_text"} or "differences" not in written:
        raise Unreadable(f"{path}: a table has `differences` and may have `same_text`")
    for key in ("differences", "same_text"):
        if not isinstance(written.get(key, []), list):
            raise Unreadable(f"{path}: `{key}` is a list")
    rules = [Rule(rule, number) for number, rule in enumerate(written["differences"], 1)]
    same = [Same(entry, number) for number, entry in enumerate(written.get("same_text", []), 1)]
    names = [entry.name for entry in rules + same]
    twice = sorted({name for name in names if names.count(name) > 1})
    if twice:
        raise Unreadable(f"{path}: the name {twice[0]} is given twice")
    return rules, same


def read_report(report, run):
    """The cases of one run of a report, by name, and the report's backend."""
    report = Path(report)
    try:
        backend = (report / "backend").read_text().strip()
        work = (report / "work").read_text().strip()
    except OSError as error:
        raise Unreadable(f"{report}: not a report of a capture program that says its backend: {error}") from None
    if not work.startswith("/") or work == "/":
        raise Unreadable(f"{report}: its launches' directory is not a path: {work!r}")
    directory = report / run
    if not directory.is_dir():
        raise Unreadable(f"{report}: has no run {run}")
    return backend, {case.name: Case(case, work) for case in sorted(directory.iterdir()) if case.is_dir()}


def compare(nvidia, amd, rules, same):
    """Holds the cases of two reports to the table. Returns the lines of the account and whether every
    difference is named once and every entry of the table names something."""
    lines, good = [], True
    if set(nvidia) != set(amd):
        only = sorted(set(nvidia) ^ set(amd))
        return [f"FAILED: the two reports do not hold the same cases: {', '.join(only)} in one alone"], False
    written_for = {case for entry in rules + same for case in entry.cases}
    for case in sorted(written_for - set(nvidia)):
        lines.append(f"FAILED: the table names the case {case}, which the reports do not hold")
        good = False
    named = {rule.name: 0 for rule in rules}
    for case in sorted(nvidia):
        differences = case_differences(nvidia[case], amd[case])
        lines.append(f"{case}: {len(differences)} differences")
        used = set()
        for difference in differences:
            naming = [rule for rule in rules if case in rule.cases and rule.names(difference)]
            if len(naming) == 1:
                lines.append(f"  [{naming[0].name}] {difference!r}")
                named[naming[0].name] += 1
                used.add(naming[0].name)
            else:
                good = False
                why = "no rule names it" if not naming else "named by " + ", ".join(rule.name for rule in naming)
                lines.append(f"  FAILED ({why}): {difference!r}")
        for rule in rules:
            if case in rule.cases and rule.name not in used:
                good = False
                lines.append(f"  FAILED: the rule {rule.name} names no difference of {case}")
        for entry in same:
            if case not in entry.cases:
                continue
            found = entry.found(nvidia[case].document, amd[case].document)
            if found:
                lines.append(f"  same text [{entry.name}]: {len(found)} values, such as {found[0]}")
            else:
                good = False
                lines.append(f"  FAILED: the same text {entry.name} is not in both documents of {case}")
    lines.append("by rule: " + ("; ".join(f"{rule.name} {named[rule.name]}" for rule in rules) or "no rule"))
    classes = {}
    for rule in rules:
        classes[rule.kind] = classes.get(rule.kind, 0) + named[rule.name]
    lines.append("by class: " + ("; ".join(f"{kind} {count}" for kind, count in classes.items()) or "no class"))
    for rule in rules:
        until = f"; until {rule.until}" if rule.until else ""
        lines.append(f"  {rule.name} ({rule.part}; {rule.kind}{until}): {rule.reason}")
    for entry in same:
        lines.append(f"  {entry.name} (same text): {entry.reason}")
    lines.append("every difference is named once, and every entry of the table names something" if good else
                 "FAILED: see the lines above")
    return lines, good


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    commands = parser.add_subparsers(dest="command", required=True)
    comparison = commands.add_parser("compare", help="hold two reports to a table of named differences")
    comparison.add_argument("nvidia", type=Path, help="the report of NVIDIA's capture program")
    comparison.add_argument("amd", type=Path, help="the report of AMD's capture program")
    comparison.add_argument("--differences", required=True, type=Path, help="the table of named differences")
    comparison.add_argument("--run", default="base", help="which run of each report: base (the default) or another")
    args = parser.parse_args(arguments)
    try:
        rules, same = read_table(args.differences)
        sides = {}
        for word, report in (("nvidia", args.nvidia), ("amd", args.amd)):
            backend, sides[word] = read_report(report, args.run)
            if backend != word:
                raise Unreadable(f"{report}: is the report of a program built for {backend}, not for {word}")
    except Unreadable as error:
        print(f"configurator_documents: {error}", file=sys.stderr)
        return 2
    lines, good = compare(sides["nvidia"], sides["amd"], rules, same)
    print("\n".join(lines))
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
