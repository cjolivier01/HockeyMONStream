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
  code was taken.

    scripts/sdk_provenance_report.py \
        --sdk-sources /opt/nvidia/deepstream/deepstream/sources \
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


def runs_of(text):
    """Hashes of every run of RUN consecutive code tokens."""

    def blank(match):
        token = match.group(0)
        return " " if token[0] == "/" else "''" if token[0] == "'" else '""'

    tokens = TOKEN.findall(NOISE.sub(blank, text))
    hashes = set()
    for index in range(len(tokens) - RUN + 1):
        joined = "\x1f".join(tokens[index : index + RUN])
        hashes.add(hashlib.blake2b(joined.encode("utf-8", "replace"), digest_size=8).digest())
    return hashes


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


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--sdk-sources", required=True, type=pathlib.Path)
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("--bazel", default="bazelisk", help="the command that runs `query` for this repository, with its startup options")
    parser.add_argument("--output", type=pathlib.Path)
    arguments = parser.parse_args()
    if not arguments.sdk_sources.is_dir():
        sys.exit(f"No SDK sources at {arguments.sdk_sources}")

    sdk_runs = {}
    sdk_licence = {}
    for path in sorted(arguments.sdk_sources.rglob("*")):
        if path.suffix in SUFFIXES and path.is_file():
            name = path.relative_to(arguments.sdk_sources).as_posix()
            text = path.read_text(errors="replace")
            sdk_runs[name] = runs_of(text)
            sdk_licence[name] = licence_of(text)
    if not sdk_runs:
        sys.exit(f"No sources under {arguments.sdk_sources}")
    owners = collections.defaultdict(list)
    for name in sorted(sdk_runs):
        for run in sdk_runs[name]:
            owners[run].append(name)

    version = "unknown"
    version_file = arguments.sdk_sources.parent / "version"
    if version_file.is_file():
        for line in version_file.read_text(errors="replace").splitlines():
            if line.startswith("Version:"):
                version = line.split(":", 1)[1].strip()

    ours_by_name = {
        path.relative_to(arguments.root).as_posix(): path
        for path in sorted((arguments.root / "src").rglob("*"))
        if path.suffix in SUFFIXES and path.is_file()
    }
    tests = test_files(ours_by_name, ask_bazel(arguments.root, arguments.bazel.split()))
    rows = {}
    tagged = []
    tagged_runs = tagged_runs_in_sdk = 0
    for relative, path in ours_by_name.items():
        text = path.read_text(errors="replace")
        licence = licence_of(text)
        ours = runs_of(text)
        test = relative in tests
        if licence == TAG:
            tagged.append(relative)
            if not test:
                tagged_runs += len(ours)
                tagged_runs_in_sdk += sum(1 for run in ours if run in owners)
        if not ours:
            continue
        shared = collections.Counter()
        anywhere = 0
        for run in ours:
            names = owners.get(run)
            if names:
                anywhere += 1
                for name in names:
                    shared[name] += 1
        if not shared:
            continue
        # Each SDK file is held to the thresholds by itself: the one sharing
        # the most runs can fail both shares while a smaller one passes its
        # own. The closest file is the one that qualifies with the most runs,
        # then by name; if none qualifies, the one with the most, and the
        # file stays out of the table.
        qualifying = {
            name: count
            for name, count in shared.items()
            if count >= MINIMUM_SHARED_RUNS
            and (count / len(ours) >= MINIMUM_SHARE_OF_OURS or count / max(len(sdk_runs[name]), 1) >= MINIMUM_SHARE_OF_THEIRS)
        }
        best, count = min((qualifying or shared).items(), key=lambda item: (-item[1], item[0]))
        rows[relative] = {
            "lines": text.count("\n"),
            "licence": licence,
            "test": test,
            "listed": bool(qualifying),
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
    whole = [name for name in with_tag if rows[name]["of_ours"] >= 0.995]
    majority = [name for name in with_tag if rows[name]["of_ours"] > 0.5]
    lines += [
        "",
        f"{len(listed)} files are listed; {len(with_tag)} of them carry `{TAG}` and {len(listed) - len(with_tag)} do not.",
        "",
        f"Of the {len(tagged_outside_tests)} tagged files outside tests: {len(whole)} have at least 99.5% of their runs in one SDK",
        f"file, {len(majority)} have more than half, and {tagged_runs_in_sdk / max(tagged_runs, 1):.0%} of all their distinct runs occur somewhere",
        "in the SDK sources. These are shares of distinct runs, not of lines or of",
        "tokens, and the measure says nothing about the rest of a file.",
        "",
        "Files under `src/` that carry the tag and are not listed, because they share",
        "too little with any one SDK file:",
        "",
    ]
    quiet = [name for name in tagged if name not in listed and name not in tests]
    lines += [f"- `{name}`" for name in quiet] or ["- none"]

    text = "\n".join(lines) + "\n"
    if arguments.output:
        arguments.output.write_text(text)
    else:
        sys.stdout.write(text)


if __name__ == "__main__":
    main()
