#!/usr/bin/env python3
"""Fail when a target of an AMD build names a file that carries NVIDIA's proprietary tag.

    scripts/check_licence_tags.py [--allow PATH]... MARKER FILE...

A file is tagged when its head gives `LicenseRef-NvidiaProprietary` as its
SPDX licence identifier, on one line or wrapped over comment lines: the notice
begins in the first 4,000 bytes, with at most 200 of space and comment marks
between the identifier and the tag.
LICENSING.md says what the tag means. No such file may be compiled into, or
shipped with, an AMD build. The words are looked for, not a comment: a file
that quotes the whole identifier line in its head counts, and has to be
reworded.

bazel/licence.bzl runs this for each target of a ROCm build, on the source
files the target names. It fails when one is tagged, unless `--allow` names
it, and when an allowed one is not tagged, so that an exception that is no
longer needed is taken out. It writes MARKER when nothing is wrong.

It exits 1 when it finds something and 2 when it could not look.
"""

import argparse
import pathlib
import re
import sys

# How far into a file the notice may begin: scripts/batch_contract_inventory.py reads a licence from the same head.
HEAD = 4000
IDENTIFIER, TAG = b"SPDX-License-Identifier:", b"LicenseRef-NvidiaProprietary"
# How much may stand between the identifier and the tag: space and comment marks, as when a formatter wraps
# the notice over two comment lines. A sentence that mentions the tag has words there and is not a notice.
BETWEEN = 200
TAGGED = re.compile(re.escape(IDENTIFIER) + rb"[\s*/#]{0,%d}" % BETWEEN + re.escape(TAG))


def tagged(path):
    """Whether the file at `path` carries the tag: a notice that begins in its head."""
    with open(path, "rb") as file:
        # Enough to hold the longest notice that begins on the head's last byte.
        head = file.read(HEAD + len(IDENTIFIER) + BETWEEN + len(TAG))
    found = TAGGED.search(head)
    return bool(found) and found.start() < HEAD


def check_files(allowed, paths):
    """What is wrong with the files one target names, one line each."""
    found = []
    for path in paths:
        if tagged(path):
            if path not in allowed:
                found.append(f"{path} is tagged LicenseRef-NvidiaProprietary")
        elif path in allowed:
            found.append(f"{path} is allowed as a tagged file and is not tagged: take the exception out")
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    # Options first, then the marker and the files together: argparse before Python 3.13 gives a list of
    # positionals nothing more once an option or a `--` has come between.
    parser.add_argument("--allow", action="append", default=[])
    parser.add_argument("marker", type=pathlib.Path)
    parser.add_argument("paths", nargs="*")
    arguments = parser.parse_args()
    try:
        found = check_files(arguments.allow, arguments.paths)
        if not found:
            arguments.marker.write_text("".join(path + "\n" for path in arguments.paths))
    except OSError as error:
        # A file that cannot be read: nothing is concluded.
        print(f"{type(error).__name__}: {error}", file=sys.stderr)
        sys.exit(2)
    for problem in found:
        print(problem, file=sys.stderr)
    sys.exit(1 if found else 0)


if __name__ == "__main__":
    main()
