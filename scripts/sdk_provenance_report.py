#!/usr/bin/env python3
"""Report which first-party sources share code with NVIDIA's DeepStream sources.

The repository marks some files `LicenseRef-NvidiaProprietary`. That tag was
applied by hand and does not say where a file's code came from: tagged files
contain code written here, and untagged files contain code from the samples.
This script measures overlap, so the owner can decide from data.

It compares token sequences, not lines. Each file is reduced to its code
tokens, with comments removed and string contents emptied, and then to every
run of ten consecutive tokens. A file's overlap with an SDK file is the share
of its runs that also occur in that SDK file. Reformatting does not change a
token run, and a renamed identifier breaks only the runs that contain it, so
a file that was reformatted and renamed still shows its overlap.

What the numbers mean:

- A high share is overlap consistent with copying or common ancestry. It does
  not say who wrote the rest, and it does not prove two files are the same.
- A low share shows that this measure found little. It is not a clearance.
- The licence column is what the compared sources state today. A sample that
  NVIDIA publishes under one licence now may have carried another when the
  code was taken. `--earlier` names the sources of an earlier release, once
  for each, and the report then follows every untagged file it lists through
  them: the file each release has closest to it, and what that file stated
  then. A release is known by the version its `version` file states, beside
  the sources, so each has to state one, as numbers between dots, and every
  earlier one a different version below the release the report is against.

    scripts/sdk_provenance_report.py \
        --sdk-sources /opt/nvidia/deepstream/deepstream/sources \
        --earlier /path/to/deepstream-7.1/sources \
        --output docs/gpu-backend-provenance.md
"""

import argparse
import collections
import hashlib
import pathlib
import re
import sys

# What a source is and what a test is are the inventory's to say, so that the
# two reports count the same files.
from batch_contract_inventory import HEAD, ask_bazel, head_comments, test_files
from batch_contract_inventory import SOURCE_SUFFIXES as SUFFIXES

LICENCE = re.compile(r"SPDX-License-Identifier:\s*([A-Za-z0-9.+-]+)")
TAG = "LicenseRef-NvidiaProprietary"
# Notices written out in place of an identifier, by words each one opens with.
NOTICES = (
    ("MIT notice", "Permission is hereby granted, free of charge, to any person obtaining a copy"),
    ("Apache-2.0 notice", "Licensed under the Apache License, Version 2.0"),
    ("BSD notice", "Redistribution and use in source and binary forms"),
    ("LGPL notice", "GNU Lesser General Public License"),
    ("GPL notice", "GNU General Public License"),
    ("MPL notice", "Mozilla Public License"),
)
STATED = re.compile(r"(?im)^[\s*/]*licen[cs]e\s*:\s*(\S.*?)[\s*/]*$")
# None of those. The file may still say something this script cannot read.
UNRECOGNISED = "none recognised"
RUN = 10
# A version this script can put in order: numbers between dots, each of the digits 0 to 9, however many.
VERSION = re.compile(r"[0-9]+(?:\.[0-9]+)*")
# A file is listed when it shares this many runs with one SDK file, and those
# runs are this share of our file or this share of the SDK file. Shorter or
# thinner coincidences come from the GObject and GStreamer idioms every
# element uses: without the shares, a 25,000-line file reaches 40 runs by
# chance.
MINIMUM_SHARED_RUNS = 40
MINIMUM_SHARE_OF_OURS = 0.05
MINIMUM_SHARE_OF_THEIRS = 0.20
NOISE = re.compile(
    r"""
    /\*.*?\*/                                  # block comment
  | //(?:\\\n|[^\n])*                          # line comment, continued lines included
  | (?<![A-Za-z0-9_])(?:u8|[uUL])?R"([^()\\\s]{0,16})\(.*?\)\1"  # raw string literal, not the tail of a name
  | "(?:\\.|[^"\\\n])*"                        # string literal
  | '(?:\\.|[^'\\\n])'                         # character literal
    """,
    re.S | re.X,
)
TOKEN = re.compile(r"[A-Za-z_]\w*|\d[\w.]*|\S")
# Files that must show overlap if the measure works: each carries NVIDIA's
# notice, or keeps an SDK sample's own header.
KNOWN_DESCENDANTS = (
    "src/gst-plugins/gst-fieldmask/gstdsfieldmask.cpp",
    "src/gst-plugins/gst-videoprep/customlib_impl/customlib_impl.cpp",
    "src/apps/apps-common/deepstream_config.h",
)


def tokens_of(text):
    """A file's code tokens, each with the line it begins on: comments removed and string contents emptied."""

    def blank(match):
        token = match.group(0)
        # The lines a comment or a string spans stay, so that what follows it keeps its line.
        return (" " if token[0] == "/" else "''" if token[0] == "'" else '""') + "\n" * token.count("\n")

    cleaned = NOISE.sub(blank, text)
    tokens = []
    line = 1
    at = 0
    for match in TOKEN.finditer(cleaned):
        line += cleaned.count("\n", at, match.start())
        at = match.start()
        tokens.append((match.group(0), line))
    return tokens


def run_hashes(tokens):
    """The hash of each run of RUN consecutive tokens, in order: the run that begins at each token but the last few."""
    words = [word for word, _ in tokens]
    return [
        hashlib.blake2b("\x1f".join(words[index : index + RUN]).encode("utf-8", "replace"), digest_size=8).digest()
        for index in range(len(words) - RUN + 1)
    ]


def runs_of(text):
    """Hashes of every run of RUN consecutive code tokens."""
    return set(run_hashes(tokens_of(text)))


def shared_lines(text, runs):
    """The lines of a file on which a token of a run found among `runs` begins, in order.

    A line between two tokens of such a run that holds only a comment, or the inside of a string, is not one.
    """
    tokens = tokens_of(text)
    lines = set()
    for index, run in enumerate(run_hashes(tokens)):
        if run in runs:
            lines.update(line for _, line in tokens[index : index + RUN])
    return sorted(lines)


def ranges(numbers):
    """Sorted numbers as ranges: 3-5, 9, 12-13."""
    spans = []
    for number in numbers:
        if spans and number == spans[-1][1] + 1:
            spans[-1][1] = number
        else:
            spans.append([number, number])
    return ", ".join(str(first) if first == last else f"{first}-{last}" for first, last in spans)


def line_count(text):
    """How many lines a file has, as tokens_of numbers them: a last one that does not end in a newline is a line."""
    return text.count("\n") + (1 if text and not text.endswith("\n") else 0)


def carries_tag(text):
    """Whether the comments in a file's head name the tag, whatever else they name beside it."""
    return TAG in head_comments(text)


def licence_of(text):
    """What the comments in a file's head say about its licence: an identifier, the tag, or notices written out."""
    comments = head_comments(text)
    match = LICENCE.search(comments)
    if match:
        return match.group(1)
    if TAG in comments:
        return TAG
    # A notice is wrapped over comment lines, so the comment marks go first.
    flat = " ".join(re.sub(r"[*/]+", " ", comments).split())
    # Every notice found, in the order they stand: a file under two says both.
    found = sorted((flat.index(opening), name) for name, opening in NOTICES if opening in flat)
    if found:
        return ", ".join(name for _, name in found)
    # A comment line of its own that names one: "License: ...".
    match = STATED.search(comments)
    return "stated as " + match.group(1)[:60] if match else UNRECOGNISED


def read_release(sources):
    """One release's sources: each file's runs and licence, the files that hold each run, and the release's version."""
    if not sources.is_dir():
        sys.exit(f"No SDK sources at {sources}")
    runs = {}
    licence = {}
    tagged = set()
    for path in sorted(sources.rglob("*")):
        if path.suffix in SUFFIXES and path.is_file():
            name = path.relative_to(sources).as_posix()
            text = path.read_text(errors="replace")
            runs[name] = runs_of(text)
            licence[name] = licence_of(text)
            if carries_tag(text):
                tagged.add(name)
    if not runs:
        sys.exit(f"No sources under {sources}")
    owners = collections.defaultdict(list)
    for name in sorted(runs):
        for run in runs[name]:
            owners[run].append(name)
    version = "unknown"
    version_file = sources.parent / "version"
    if version_file.is_file():
        for line in version_file.read_text(errors="replace").splitlines():
            if line.startswith("Version:"):
                version = line.split(":", 1)[1].strip()
    return {"sources": sources, "version": version, "runs": runs, "licence": licence, "tagged": tagged, "owners": owners}


def shared_with(ours, release):
    """How many of a file's runs each file of a release holds, and how many some file of it holds."""
    shared = collections.Counter()
    anywhere = 0
    for run in ours:
        names = release["owners"].get(run)
        if names:
            anywhere += 1
            for name in names:
                shared[name] += 1
    return shared, anywhere


def closest(shared, ours, release, allowed=lambda name: True):
    """The file of a release closest to one of ours, among those `allowed`: (name, runs shared, whether that makes a row).

    Each SDK file is held to the thresholds by itself: the one sharing the
    most runs can fail both shares while a smaller one passes its own. The
    closest file is the one that qualifies with the most runs, then by name;
    if none qualifies, the one with the most, and it makes no row. None when
    no allowed file shares a run.
    """
    candidates = {name: count for name, count in shared.items() if allowed(name)}
    if not candidates:
        return None
    qualifying = {
        name: count
        for name, count in candidates.items()
        if count >= MINIMUM_SHARED_RUNS
        and (count / len(ours) >= MINIMUM_SHARE_OF_OURS or count / max(len(release["runs"][name]), 1) >= MINIMUM_SHARE_OF_THEIRS)
    }
    best, count = min((qualifying or candidates).items(), key=lambda item: (-item[1], item[0]))
    return best, count, bool(qualifying)


def through(ours, release):
    """One file in one release, for the second table: the closest file, and the closest that does not carry the tag.

    Each is (name, share of ours, its licence then), or None where no file of
    the release shares enough with ours to make a row.
    """
    shared, _ = shared_with(ours, release)

    def found(allowed):
        best = closest(shared, ours, release, allowed)
        return (best[0], best[1] / len(ours), release["licence"][best[0]]) if best and best[2] else None

    return found(lambda name: True), found(lambda name: name not in release["tagged"])


def ordered(version):
    """What a version is compared by, so that 9.10 follows 9.2, and 9.2.0 and 9.02 are 9.2.

    None for one that is not numbers between dots, each written with the
    digits 0 to 9. A number is compared by how many digits it has without
    its leading zeros and then by those digits, which orders numbers of any
    length as their values do.
    """
    if not VERSION.fullmatch(version):
        return None
    numbers = [part.lstrip("0") for part in version.split(".")]
    while numbers and not numbers[-1]:
        numbers.pop()
    return [(len(number), number) for number in numbers]


def in_order(earlier, release):
    """The releases `--earlier` names, oldest first.

    The second table knows a release by the version it states and nothing
    else. So each one, and the release the report is against, has to state a
    version that can be ordered, and every earlier one a different version
    below the report's.
    """
    if not earlier:
        return []
    for one in earlier + [release]:
        if ordered(one["version"]) is None:
            sys.exit(
                f"{one['sources']} states no version that can be put in order: {one['version']!r}. A release is known by the "
                "`Version:` line of the `version` file beside its sources, which has to be numbers between dots."
            )
    chain = sorted(earlier, key=lambda one: ordered(one["version"])) + [release]
    for before, after in zip(chain, chain[1:]):
        if not ordered(before["version"]) < ordered(after["version"]):
            sys.exit(
                f"{before['sources']} is DeepStream {before['version']} and {after['sources']} is DeepStream {after['version']}. "
                "Each release --earlier names has to be earlier than the one the report is against, and no two the same."
            )
    return chain[:-1]


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sdk-sources", required=True, type=pathlib.Path)
    parser.add_argument(
        "--earlier",
        action="append",
        default=[],
        type=pathlib.Path,
        help="the sources of an earlier release, once for each. With it every release, the report's own too, has to state a version "
        "of numbers between dots in the `version` file beside its sources, and each earlier one a different version below the report's",
    )
    parser.add_argument("--lines", action="append", default=[], metavar="FILE", help="say which lines of this file are shared with its closest file in each release, and write no report")
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("--bazel", default="bazelisk", help="the command that runs `query` for this repository, with its startup options")
    parser.add_argument("--output", type=pathlib.Path)
    arguments = parser.parse_args()
    release = read_release(arguments.sdk_sources)
    sdk_runs, sdk_licence, version = release["runs"], release["licence"], release["version"]
    earlier = in_order([read_release(sources) for sources in arguments.earlier], release)
    if arguments.lines:
        missing = [name for name in arguments.lines if not (arguments.root / name).is_file()]
        if missing:
            sys.exit(f"No file {', '.join(missing)} under {arguments.root}")
        for name in arguments.lines:
            text = (arguments.root / name).read_text(errors="replace")
            ours = runs_of(text)
            total = line_count(text)
            for one in earlier + [release]:
                shared, _ = shared_with(ours, one)
                best = closest(shared, ours, one)
                if not best:
                    print(f"{name}, DeepStream {one['version']}: shares no run with any file")
                    continue
                lines = shared_lines(text, one["runs"][best[0]])
                print(f"{name}, DeepStream {one['version']}: {best[1] / len(ours):.0%} of its runs are in {best[0]} ({one['licence'][best[0]]}), on {len(lines)} of its {total} lines: {ranges(lines)}")
        return

    ours_by_name = {
        path.relative_to(arguments.root).as_posix(): path
        for path in sorted((arguments.root / "src").rglob("*"))
        if path.suffix in SUFFIXES and path.is_file()
    }
    tests = test_files(ours_by_name, ask_bazel(arguments.root, arguments.bazel.split()))
    rows = {}
    tagged = []
    tagged_runs = tagged_runs_in_sdk = 0
    # Each untagged file outside tests, in each release: for the second table.
    followed = {}
    for relative, path in ours_by_name.items():
        text = path.read_text(errors="replace")
        licence = licence_of(text)
        ours = runs_of(text)
        test = relative in tests
        if licence == TAG:
            tagged.append(relative)
            if not test:
                tagged_runs += len(ours)
                tagged_runs_in_sdk += sum(1 for run in ours if run in release["owners"])
        if not ours:
            continue
        if earlier and not carries_tag(text) and not test:
            followed[relative] = [through(ours, one) for one in earlier + [release]]
        shared, anywhere = shared_with(ours, release)
        if not shared:
            continue
        best, count, listed = closest(shared, ours, release)
        rows[relative] = {
            "lines": text.count("\n"),
            "licence": licence,
            "test": test,
            "listed": listed,
            "best": best,
            "shared": count,
            "of_ours": count / len(ours),
            "of_sample": count / max(len(sdk_runs[best]), 1),
            "anywhere": anywhere / len(ours),
            "sample_licence": sdk_licence[best],
        }

    missed = [name for name in KNOWN_DESCENDANTS if rows.get(name, {}).get("shared", 0) < MINIMUM_SHARED_RUNS]
    if missed:
        sys.exit("The measure does not see known descendants, so its silences mean nothing: " + ", ".join(missed))

    listed = sorted(
        (
            name
            for name, row in rows.items()
            if not row["test"] and row["listed"]
        ),
        key=lambda name: (-rows[name]["of_ours"], name),
    )
    licences = collections.Counter(sdk_licence.values())
    lines = [
        "# Code shared with NVIDIA's DeepStream sources",
        "",
        "Generated by `scripts/sdk_provenance_report.py`. Do not edit by hand.",
        f"Compared against: DeepStream {version}, {len(sdk_runs)} source files under `{arguments.sdk_sources}`.",
        "",
        "Licences those sources state today:",
        "",
    ]
    lines += [f"- `{licence}`: {count} files" for licence, count in licences.most_common()]
    lines += [
        "",
        f"A licence is read from the comments that begin in the first {HEAD:,} characters of a file, each to its",
        f"end, and from nothing else. It is an SPDX identifier, this repository's `{TAG}` tag,",
        "notices written out and known by the words they open with (" + ", ".join(name.removesuffix(" notice") for name, _ in NOTICES) + "),",
        "or a comment line `License: ...`. Where more than one notice is found, all are named, in the order",
        f"they stand. `{UNRECOGNISED}` means none of those was found there. Such a file may still state a",
        "licence in other words.",
        "",
        f"Each file is reduced to its code tokens and to every run of {RUN} consecutive tokens;",
        "comments are removed and string contents emptied first. Operators are split into",
        "single characters, so two operator sequences of the same characters read alike. A row is a file under",
        f"`src/`, outside tests, that shares at least {MINIMUM_SHARED_RUNS} such runs with one SDK file, where those",
        f"runs are at least {MINIMUM_SHARE_OF_OURS:.0%} of our file's or {MINIMUM_SHARE_OF_THEIRS:.0%} of the SDK file's.",
        "",
        "- **Of ours** is the share of our file's runs that occur in that SDK file.",
        "- **Of theirs** is the share of the SDK file's runs that occur in ours.",
        "- **Any SDK file** is the share of our file's runs that occur anywhere in the SDK sources.",
        "",
        "A high share is overlap consistent with copying or common ancestry; it does",
        "not say who wrote the rest of the file, and it is not proof that two files",
        "are the same: runs are compared as sets, with string contents emptied. A low",
        "share, or absence from this table, shows only that this measure found",
        "little: it is not a clearance. The last column is what the SDK",
        "file states today, which may not be what it stated when code was taken from",
        "it. The run was refused unless it saw overlap for "
        + ", ".join(f"`{pathlib.PurePosixPath(name).name}`" for name in KNOWN_DESCENDANTS)
        + ", which are known descendants.",
        "",
        "| File | Our notice | Lines | Closest SDK file | Of ours | Of theirs | Any SDK file | That file's licence today |",
        "| --- | --- | ---: | --- | ---: | ---: | ---: | --- |",
    ]
    for name in listed:
        row = rows[name]
        lines.append(
            f"| `{name}` | {row['licence']} | {row['lines']:,} | `{row['best']}` | {row['of_ours']:.0%} | "
            f"{row['of_sample']:.0%} | {row['anywhere']:.0%} | {row['sample_licence']} |"
        )
    with_tag = [name for name in listed if rows[name]["licence"] == TAG]
    tagged_outside_tests = [name for name in tagged if name not in tests]
    # Of every tagged file outside tests, listed or not: one with fewer than forty runs can have most of them in one SDK file.
    whole = [name for name in tagged_outside_tests if name in rows and rows[name]["of_ours"] >= 0.995]
    majority = [name for name in tagged_outside_tests if name in rows and rows[name]["of_ours"] > 0.5]
    lines += [
        "",
        f"{len(listed)} files are listed; {len(with_tag)} of them carry `{TAG}` and {len(listed) - len(with_tag)} do not.",
        "",
        f"Of the {len(tagged_outside_tests)} tagged files outside tests: {len(whole)} have at least 99.5% of their runs in one SDK",
        f"file, {len(majority)} have more than half, and {tagged_runs_in_sdk / max(tagged_runs, 1):.0%} of all their distinct runs occur somewhere",
        "in the SDK sources. These are shares of distinct runs, not of lines or of",
        "tokens, and the measure says nothing about the rest of a file.",
        "",
        "Files under `src/` that carry the tag and are not listed, because what they",
        "share with any one SDK file does not make a row:",
        "",
    ]
    quiet = [name for name in tagged if name not in listed and name not in tests]
    lines += [f"- `{name}`" for name in quiet] or ["- none"]

    if earlier:
        releases = earlier + [release]
        # A file is followed when some release has a file close enough to it to make a row.
        kept = sorted(
            (name for name, found in followed.items() if any(overall for overall, _ in found)),
            key=lambda name: (-max(overall[1] for overall, _ in followed[name] if overall), name),
        )
        stated = sorted({licence for one in releases for licence in one["licence"].values()}, key=lambda licence: (-sum(list(one["licence"].values()).count(licence) for one in releases), licence))
        lines += [
            "",
            "## Through earlier releases",
            "",
            "The same measure against the sources of earlier releases, each by itself. What a release's",
            "sources state is read from that release's own files.",
            "",
            "| Licence stated | " + " | ".join(f"DeepStream {one['version']}" for one in releases) + " |",
            "| --- | " + " | ".join("---:" for _ in releases) + " |",
        ]
        for licence in stated:
            lines.append(f"| `{licence}` | " + " | ".join(f"{list(one['licence'].values()).count(licence):,}" for one in releases) + " |")
        lines.append("| Source files | " + " | ".join(f"{len(one['runs']):,}" for one in releases) + " |")
        lines += [
            "",
            f"A file is followed here when it is under `src/`, outside tests, does not carry `{TAG}`, and",
            "some release has a file that would make it a row of the table above. Here a file carries the tag",
            "when the comments in its head name it, whatever else they state beside it. In each release:",
            "",
            "- **Closest file** is chosen as for the table above, among that release's files alone.",
            f"- **Not under the tag** is the closest of that release's files that do not carry `{TAG}`,",
            "  chosen the same way. `the same` means the closest file is such a file. `none` means no such",
            "  file shares enough with ours to make a row.",
            "- `not listed` means no file of that release shares enough with ours to make a row.",
            "",
            "A path a release does not have is not a file that did not exist: the samples moved between",
            "releases, and each release is searched whole.",
            "",
            "| File | Release | Closest file | Of ours | Its licence then | Not under the tag | Of ours | Its licence then |",
            "| --- | --- | --- | ---: | --- | --- | ---: | --- |",
        ]
        for name in kept:
            for one, (overall, untagged) in zip(releases, followed[name]):
                if not overall:
                    lines.append(f"| `{name}` | {one['version']} | not listed | | | | | |")
                    continue
                if untagged and untagged[0] == overall[0]:
                    other = "the same | |"
                elif untagged:
                    other = f"`{untagged[0]}` | {untagged[1]:.0%} | {untagged[2]}"
                else:
                    other = "none | |"
                lines.append(f"| `{name}` | {one['version']} | `{overall[0]}` | {overall[1]:.0%} | {overall[2]} | {other} |")
        lines += ["", f"{len(kept)} files are followed through {len(releases)} releases."]

    text = "\n".join(lines) + "\n"
    if arguments.output:
        arguments.output.write_text(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
