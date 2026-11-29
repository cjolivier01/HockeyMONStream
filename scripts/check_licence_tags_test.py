#!/usr/bin/env python3
"""What scripts/check_licence_tags.py makes of made-up files.

The tag is put together from two halves here, so that this file does not
carry what it tests for.
"""

import pathlib
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import check_licence_tags  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("check_licence_tags.py")
IDENTIFIER = "SPDX-License-" + "Identifier:"
TAG = "LicenseRef-" + "NvidiaProprietary"

# The notice as the tagged files carry it: one line, wrapped by a formatter, and behind `#`.
BLOCK = f"/*\n * SPDX-FileCopyrightText: Copyright (c) 2018-2024 NVIDIA CORPORATION\n * {IDENTIFIER} {TAG}\n *\n * NVIDIA CORPORATION retains all rights.\n */\nint x;\n"
WRAPPED = f"/*\n * SPDX-FileCopyrightText: Copyright (c) 2017-2024 NVIDIA CORPORATION &\n * AFFILIATES. All rights reserved. {IDENTIFIER}\n * {TAG}\n *\n */\nint x;\n"
HASHES = f"####\n# SPDX-FileCopyrightText: Copyright (c) 2022 NVIDIA CORPORATION\n# {IDENTIFIER} {TAG}\n#\napplication:\n  enable-perf-measurement: 1\n"
SLASHES = f"// {IDENTIFIER}\n// {TAG}\nint x;\n"
# What must not count: another licence, the tag in a sentence, and a notice that begins past the head.
APACHE = f"/*\n * {IDENTIFIER} Apache-2.0\n */\nint x;\n"
MENTIONED = f"# The repository marks some files `{TAG}`.\n# {IDENTIFIER} is followed by the tag there.\nTAG = \"{TAG}\"\n"
LATE = "// " + "x" * (check_licence_tags.HEAD + 10) + "\n" + BLOCK
# The last place a notice may begin, and the first where it is too late.
AT_THE_END = " " * (check_licence_tags.HEAD - 1) + f"{IDENTIFIER} {TAG}\n"
PAST_THE_END = " " * check_licence_tags.HEAD + f"{IDENTIFIER} {TAG}\n"
# A notice that begins on the head's last byte, wrapped with as much between its two halves as is allowed, and with one more.
WRAPPED_AT_THE_END = " " * (check_licence_tags.HEAD - 1) + IDENTIFIER + "\n//" + " " * (check_licence_tags.BETWEEN - 3) + TAG + "\n"
WRAPPED_TOO_FAR = " " * (check_licence_tags.HEAD - 1) + IDENTIFIER + "\n//" + " " * (check_licence_tags.BETWEEN - 2) + TAG + "\n"


def main():
    failures = []

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)

        def written(name, text):
            path = scratch / name
            path.parent.mkdir(parents=True, exist_ok=True)
            if isinstance(text, bytes):
                path.write_bytes(text)
            else:
                path.write_text(text)
            return str(path)

        def run(*arguments):
            done = subprocess.run([sys.executable, str(SCRIPT), *arguments], capture_output=True, text=True, timeout=60)
            return done.returncode, done.stderr

        # What is tagged and what is not.
        for name, text, wanted in (
            ("a block comment", BLOCK, True),
            ("a notice wrapped over two lines", WRAPPED, True),
            ("a notice behind hashes", HASHES, True),
            ("a notice behind slashes", SLASHES, True),
            ("a notice with nothing between its halves", f"// {IDENTIFIER}{TAG}\n", True),
            ("a notice with Windows line ends", BLOCK.replace("\n", "\r\n"), True),
            ("another licence", APACHE, False),
            ("a file that mentions the tag", MENTIONED, False),
            ("a notice past the head", LATE, False),
            ("a notice that begins at the end of the head", AT_THE_END, True),
            ("a notice that begins after the head", PAST_THE_END, False),
            ("a wrapped notice that begins at the end of the head", WRAPPED_AT_THE_END, True),
            ("a notice whose halves are further apart than a wrapped one's", WRAPPED_TOO_FAR, False),
            ("an empty file", "", False),
            ("a file that is not text", bytes(range(256)) * 20, False),
        ):
            expect(name, check_licence_tags.tagged(written("predicate/" + name.replace(" ", "-"), text)), wanted)

        # The files of one target.
        clean, tagged, config = written("t/clean.cpp", APACHE), written("t/tagged.cpp", BLOCK), written("t/config.yaml", HASHES)
        marker = scratch / "t" / "marker"
        expect("a target with clean files", (run(str(marker), clean)[0], marker.read_text() if marker.exists() else None), (0, clean + "\n"))
        marker.unlink()
        status, said = run(str(marker), clean, tagged)
        expect("a target that names a tagged file", (status, tagged in said, clean in said, marker.exists()), (1, True, False, False))
        expect("a target allowed its tagged file", (run("--allow", config, str(marker), clean, config)[0], marker.exists()), (0, True))
        marker.unlink()
        status, said = run("--allow", config, str(marker), clean, config, tagged)
        expect("a target allowed one tagged file that names another", (status, tagged in said, config in said, marker.exists()), (1, True, False, False))
        status, said = run("--allow", clean, str(marker), clean)
        expect("a target allowed a file that is not tagged", (status, "take the exception out" in said, marker.exists()), (1, True, False))
        expect("a target with no files", (run(str(marker))[0], marker.read_text() if marker.exists() else None), (0, ""))
        marker.unlink()
        # The four desktop tests name both allowed files: each is allowed, and another tagged file is still found.
        second = written("t/second.yaml", HASHES)
        expect("a target allowed two tagged files", (run("--allow", config, "--allow", second, str(marker), clean, config, second)[0], marker.exists()), (0, True))
        marker.unlink()
        status, said = run("--allow", config, "--allow", second, str(marker), config, tagged, second)
        expect("a target allowed two tagged files that names a third", (status, tagged in said, config in said or second in said, marker.exists()), (1, True, False, False))
        # Each allowance has to be needed: the second file here has lost its tag.
        untagged = written("t/untagged.yaml", "application:\n  enable-perf-measurement: 1\n")
        status, said = run("--allow", config, "--allow", untagged, str(marker), config, untagged)
        expect("a target allowed two files, the second of which is not tagged", (status, untagged in said and "take the exception out" in said, marker.exists()), (1, True, False))
        expect("no marker to write", run()[0], 2)
        expect("a marker that cannot be written", run(str(scratch / "nowhere" / "marker"), clean)[0], 2)
        expect("a file that cannot be read", run(str(marker), str(scratch / "t"))[0], 2)
        expect("a file that is not there", (run(str(marker), str(scratch / "t" / "missing.cpp"))[0], marker.exists()), (2, False))

    # The limits the documents give, as numbers: the notice begins in the first 4,000 bytes, with at most 200 between its halves.
    expect("the limits of a notice", (check_licence_tags.HEAD, check_licence_tags.BETWEEN), (4000, 200))
    # This file and the script must not carry what they look for.
    expect("the script and its test", [check_licence_tags.tagged(str(path)) for path in (SCRIPT, pathlib.Path(__file__))], [False, False])

    if failures:
        print("\n".join(failures))
        sys.exit(1)
    print("the licence tag is found where a file carries it, and a target that names such a file is refused")


if __name__ == "__main__":
    main()
