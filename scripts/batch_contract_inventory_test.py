#!/usr/bin/env python3
"""What the two report generators decide for themselves: which files are tests, what a file's head says of its licence, and which file of a release is closest to one of ours.

Which rules list which files is Bazel's answer, read from `bazel query
--output=xml`. What the generators add is reading that answer, and the rule
that a file is a test when test rules list it and no other rule does, or when
its path says so. A licence is read from comments only. The closest file of a
release is chosen by shared runs of tokens, among all its files and among
those that do not carry the tag, and a file carries it when the comments in
its head name it. Each case below is one way of getting those wrong. The last
of them run the provenance script as a command line would, on a made-up
repository and made-up releases, and read what it writes.
"""

import contextlib
import io
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import batch_contract_inventory as inventory  # noqa: E402
import sdk_provenance_report as provenance  # noqa: E402


def rule(kind, name, testonly=False, **attributes):
    """One rule as `bazel query --output=xml` writes it."""
    lists = "".join(
        f'<list name="{attribute}">' + "".join(f'<label value="{label}"/>' for label in labels) + "</list>"
        for attribute, labels in attributes.items()
    )
    return f'<rule class="{kind}" name="{name}"><boolean name="testonly" value="{str(testonly).lower()}"/>{lists}</rule>'


# (what the case shows, the rules, the files there are, the files only test rules list)
RULE_CASES = [
    (
        "a file only a test rule lists",
        [rule("cc_test", "//src/a:unit", srcs=["//src/a:Only.cpp"]), rule("cc_library", "//src/a:prod", srcs=["//src/a:Prod.cpp"])],
        ["src/a/Only.cpp", "src/a/Prod.cpp"],
        {"src/a/Only.cpp"},
    ),
    (
        "a header only a testonly library lists",
        [rule("cc_library", "//src/a:helpers", testonly=True, hdrs=["//src/a:Helper.h"])],
        ["src/a/Helper.h"],
        {"src/a/Helper.h"},
    ),
    (
        "a header only a test rule includes as text",
        [rule("cc_test", "//src/a:unit", srcs=["//src/a:UnitMain.cpp"], textual_hdrs=["//src/a:Table.inc"])],
        ["src/a/UnitMain.cpp", "src/a/Table.inc"],
        {"src/a/UnitMain.cpp", "src/a/Table.inc"},
    ),
    (
        "a file another rule lists too",
        [rule("cc_test", "//src/a:unit", srcs=["//src/a:Both.cpp"]), rule("cc_library", "//src/a:prod", srcs=["//src/a:Both.cpp"])],
        ["src/a/Both.cpp"],
        set(),
    ),
    (
        "a file a rule of another package lists too",
        [rule("cc_test", "//src/a:unit", srcs=["//src/a:Guard.cpp"]), rule("cc_library", "//src/b:prod", hdrs=["//src/a:Guard.cpp"])],
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file a group of files lists, which a library then takes",
        [rule("cc_test", "//src/a:unit", srcs=["//src/a:Guard.cpp"]), rule("filegroup", "//src/a:sources", srcs=["//src/a:Guard.cpp"])],
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a test rule's data, which is not a source of it",
        [rule("cc_test", "//src/a:unit", srcs=["//src/a:Only.cpp"], data=["//src/a:Sample.cpp"])],
        ["src/a/Only.cpp", "src/a/Sample.cpp"],
        {"src/a/Only.cpp"},
    ),
    (
        "a label of another repository, and one for a file that is not there",
        [rule("cc_test", "//src/a:unit", srcs=["@other//src/a:Outside.cpp", "//src/a:Gone.cpp", "//src/a:Only.cpp"])],
        ["src/a/Only.cpp", "src/a/Outside.cpp"],
        {"src/a/Only.cpp"},
    ),
    (
        "a test by its name that an ordinary binary builds",
        [rule("cc_binary", "//src/a:guard_test", srcs=["//src/a:GuardTest.cpp"]), rule("cc_library", "//src/a:prod", srcs=["//src/a:Guard.cpp"])],
        ["src/a/GuardTest.cpp", "src/a/Guard.cpp"],
        set(),
    ),
]

# A test by its path, whatever the rules say: each marker, and names that only look like one.
NAMED_TESTS = {
    "src/a/GuardTest.cpp": True,
    "src/a/GuardTestLibrary.cpp": True,
    "src/a/tests/guard.cpp": True,
    "src/a/test/guard.cpp": True,
    "src/a/benchmarks/guard.cpp": True,
    "src/a/GuardFixture.cpp": True,
    "src/testutils/Harness.h": True,
    "src/a/Guard.cpp": False,
    "src/a/Attest.cpp": False,
    "src/a/Latest/guard.cpp": False,
}

MIT = "Permission is hereby granted, free of charge, to any person obtaining a copy"
# (what the case shows, the file's text, what its head says, whether its head names the tag)
LICENCE_CASES = [
    ("an identifier in a comment", "// SPDX-License-Identifier: Apache-2.0\nint x;\n", "Apache-2.0", False),
    ("the tag in a comment", "/*\n * SPDX-License-Identifier:\n * LicenseRef-NvidiaProprietary\n */\n", provenance.TAG, True),
    ("the tag beside another identifier", "// SPDX-License-Identifier: MIT AND LicenseRef-NvidiaProprietary\nint x;\n", "MIT", True),
    ("an identifier, and the tag in another comment", "// SPDX-License-Identifier: Apache-2.0\nint x;\n/* was LicenseRef-NvidiaProprietary */\n", "Apache-2.0", True),
    ("an identifier in a string", 'const char* text = "SPDX-License-Identifier: GPL-3.0";\n', provenance.UNRECOGNISED, False),
    ("the tag in a string", 'const char* text = "LicenseRef-NvidiaProprietary";\n', provenance.UNRECOGNISED, False),
    ("a notice wrapped over comment lines", "/*\n * " + MIT.replace("free of charge,", "free of charge,\n *") + "\n */\n", "MIT notice", False),
    ("a notice in a string", f'const char* text = "{MIT}";\n', provenance.UNRECOGNISED, False),
    ("a notice in a raw string", f'const char* text = R"x(\n// {MIT}\n)x";\n', provenance.UNRECOGNISED, False),
    ("two notices, in the order they stand", f"// Licensed under the Apache License, Version 2.0\n// {MIT}\n", "Apache-2.0 notice, MIT notice", False),
    ("a line that states one", "/*\n * License: CC 3.0 BY-NC (http://creativecommons.org/)\n */\n", "stated as CC 3.0 BY-NC (http://creativecommons.org/)", False),
    ("a line that states one, in code", 'int f();\n  license: MIT\n', provenance.UNRECOGNISED, False),
    ("a comment that begins in the head and ends after it", "/*" + " x" * 3000 + f"\n * {MIT}\n */\n", "MIT notice", False),
    ("a comment that begins after the head", "int a;\n" * 1000 + f"/* {MIT} */\n", provenance.UNRECOGNISED, False),
    ("the tag in a comment that begins after the head", "int a;\n" * 1000 + "/* LicenseRef-NvidiaProprietary */\n", provenance.UNRECOGNISED, False),
    ("no statement at all", "int x;\n", provenance.UNRECOGNISED, False),
]


def tokens(count, name):
    """So many tokens, no two alike and none like a token of another name: nine fewer runs than tokens."""
    return " ".join(f"{name}{index}" for index in range(count))


def code(statements, name):
    """So many statements that share no run of tokens with the statements of another name."""
    return "".join(f"{name}{index} = {name}{index + 1} + {name}{index + 2};\n" for index in range(statements))


TAGGED = "/* SPDX-License-Identifier: LicenseRef-NvidiaProprietary */\n"
PERMISSIVE = "/* SPDX-License-Identifier: MIT */\n"
APACHE = "/* SPDX-License-Identifier: Apache-2.0 */\n"
# A head that reads as MIT and names the tag too.
BOTH = "/* SPDX-License-Identifier: MIT AND LicenseRef-NvidiaProprietary */\n"


def refused(call):
    """What a call says when it stops the report, or None when it does not."""
    try:
        call()
    except SystemExit as stop:
        return str(stop.code)
    return None


def named(version):
    """A release as far as its place among the others goes."""
    return {"version": version, "sources": pathlib.Path("/sdk") / version}


def release_cases(failures):
    """One made-up release on disk, and what is read from it and found in it."""

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    with tempfile.TemporaryDirectory() as scratch:
        sources = pathlib.Path(scratch) / "release" / "sources"
        (sources / "plugin").mkdir(parents=True)
        (sources.parent / "version").write_text("Version: 7.1.0\nDATE: some day\n")
        # All of ours, under the tag; half of ours, under MIT; all of ours again, under MIT, with a later name;
        # a little of ours; none of ours; and a file that is not a source.
        (sources / "plugin/tagged.cpp").write_text(TAGGED + code(60, "shared"))
        (sources / "plugin/half.cpp").write_text(PERMISSIVE + code(30, "shared") + code(40, "other"))
        (sources / "plugin/little.cpp").write_text(PERMISSIVE + code(5, "shared") + code(400, "bulk"))
        (sources / "unrelated.c").write_text(PERMISSIVE + code(60, "unrelated"))
        (sources / "notes.txt").write_text(code(60, "shared"))
        (sources / "plugin/directory.c").mkdir()
        release = provenance.read_release(sources)
        expect("the version a release states", release["version"], "7.1.0")
        expect("the sources of a release", sorted(release["runs"]), ["plugin/half.cpp", "plugin/little.cpp", "plugin/tagged.cpp", "unrelated.c"])
        expect("what each states", [release["licence"][name] for name in sorted(release["licence"])], ["MIT", "MIT", provenance.TAG, "MIT"])
        expect("the files of a release that carry the tag", release["tagged"], {"plugin/tagged.cpp"})

        ours = provenance.runs_of(code(60, "shared"))
        shared, anywhere = provenance.shared_with(ours, release)
        expect("the runs of ours that some file holds", anywhere, len(ours))
        expect("the files that hold runs of ours", sorted(shared), ["plugin/half.cpp", "plugin/little.cpp", "plugin/tagged.cpp"])
        expect("the closest file", provenance.closest(shared, ours, release), ("plugin/tagged.cpp", len(ours), True))
        untagged = lambda name: name not in release["tagged"]  # noqa: E731
        best = provenance.closest(shared, ours, release, untagged)
        expect("the closest file that is not under the tag", (best[0], best[2]), ("plugin/half.cpp", True))
        # A file that shares too few runs is the closest of those allowed, and makes no row.
        only_little = provenance.closest(shared, ours, release, lambda name: name == "plugin/little.cpp")
        expect("a file that shares too little", (only_little[0], only_little[2]), ("plugin/little.cpp", False))
        expect("no file allowed", provenance.closest(shared, ours, release, lambda name: False), None)

        # Ours is 60 statements of six tokens, so 351 runs. The half of it another file has is 30 statements, so 171.
        expect("the runs of 60 statements", len(ours), 351)
        overall, other = provenance.through(ours, release)
        expect("one file in one release", (overall, other), (("plugin/tagged.cpp", 1.0, provenance.TAG), ("plugin/half.cpp", 171 / 351, "MIT")))
        overall, other = provenance.through(provenance.runs_of(code(60, "unrelated")), release)
        expect("a file whose closest is not under the tag", (overall[0], other[0]), ("unrelated.c", "unrelated.c"))
        expect("a file no file of the release is close to", provenance.through(provenance.runs_of(code(60, "nowhere")), release), (None, None))
        expect("a file that shares too little with every file", provenance.through(provenance.runs_of(code(5, "shared")), release), (None, None))
        # Only the file under the tag is close enough: there is none that is not.
        (sources / "plugin/half.cpp").unlink()
        overall, other = provenance.through(ours, provenance.read_release(sources))
        expect("a file close only to one under the tag", (overall[0], other), ("plugin/tagged.cpp", None))

        # Two files that share the same with ours: the first by name.
        (sources / "plugin/a_twin.cpp").write_text(TAGGED + code(60, "shared"))
        twins = provenance.read_release(sources)
        expect("two files equally close", provenance.closest(provenance.shared_with(ours, twins)[0], ours, twins)[0], "plugin/a_twin.cpp")

    # Two files equally close that hold different halves of ours, each way round: whichever half the runs of
    # ours are met in first, the closest is the first by name.
    halves = tokens(60, "left"), tokens(60, "right")
    whole = provenance.runs_of(" ".join(halves))
    for first, second in (halves, reversed(halves)):
        with tempfile.TemporaryDirectory() as scratch:
            sources = pathlib.Path(scratch) / "sources"
            sources.mkdir()
            (sources / "a.cpp").write_text(first)
            (sources / "z.cpp").write_text(second)
            release = provenance.read_release(sources)
            expect("two files equally close with different halves of ours", provenance.closest(provenance.shared_with(whole, release)[0], whole, release), ("a.cpp", 51, True))

    # Two files that share one run each with ours, too few to make a row: the first by name again.
    with tempfile.TemporaryDirectory() as scratch:
        sources = pathlib.Path(scratch) / "sources"
        sources.mkdir()
        for name in ("z.cpp", "a.cpp"):
            (sources / name).write_text(tokens(10, "shared"))
        release = provenance.read_release(sources)
        one = provenance.runs_of(tokens(10, "shared"))
        expect("two files equally close that make no row", provenance.closest(provenance.shared_with(one, release)[0], one, release), ("a.cpp", 1, False))

    # A file whose head reads as MIT and names the tag too is under the tag: the other is the one that is not.
    with tempfile.TemporaryDirectory() as scratch:
        sources = pathlib.Path(scratch) / "sources"
        sources.mkdir()
        (sources / "both.cpp").write_text(BOTH + code(60, "shared"))
        (sources / "half.cpp").write_text(PERMISSIVE + code(30, "shared") + code(40, "other"))
        release = provenance.read_release(sources)
        expect("what a head that names both reads as", release["licence"]["both.cpp"], "MIT")
        expect("a file that names the tag beside a licence", release["tagged"], {"both.cpp"})
        overall, other = provenance.through(ours, release)
        expect("a file close to one that names both", (overall, other), (("both.cpp", 1.0, "MIT"), ("half.cpp", 171 / 351, "MIT")))

    # A large file that shares the most with ours and too little of either to count, and a small one that
    # shares less and is mostly ours: the small one is the closest, since it is the one that makes a row.
    with tempfile.TemporaryDirectory() as scratch:
        sources = pathlib.Path(scratch) / "sources"
        sources.mkdir()
        (sources / "large.cpp").write_text(code(12, "shared") + code(500, "bulk"))
        (sources / "small.cpp").write_text(code(10, "shared"))
        release = provenance.read_release(sources)
        expect("a release without a version", release["version"], "unknown")
        (sources.parent / "version").write_text("Name: made up\nVersion: 7.1\nVersion: 8.0\n")
        expect("the last version a release states", provenance.read_release(sources)["version"], "8.0")
        (sources.parent / "version").write_text("Version: 8.0: second build\n")
        expect("a version with a colon in it", provenance.read_release(sources)["version"], "8.0: second build")
        ours = provenance.runs_of(code(60, "shared") + code(2000, "mine"))
        shared, _ = provenance.shared_with(ours, release)
        expect("the file that shares the most", max(shared, key=shared.get), "large.cpp")
        expect("the closest file, which is the one that makes a row", provenance.closest(shared, ours, release), ("small.cpp", shared["small.cpp"], True))

    # Versions go by the values of their numbers, whatever their length: the last is longer than Python will read as one.
    rising = ["0", "0.1", "1.0.0.1", "1.0.1", "1.1", "7.1.0", "9.0.1", "9.2", "9.2.1", "9.10.0", "10.0", "10.0.0.1", "1" * 12, "2" + "0" * 5000]
    expect("versions in order", sorted(reversed(rising), key=provenance.ordered), rising)
    expect("versions that differ", len({tuple(provenance.ordered(version)) for version in rising}), len(rising))
    for same in (("9.2", "9.2.0", "09.02", "9.0000000002.00"), ("7.1", "7.0000000001"), ("0", "0.0", "00"), ("10", "10.0")):
        expect(f"one version written as {same}", len({tuple(provenance.ordered(version)) for version in same}), 1)
    # None of these is numbers between dots. Two are digits to Python: a superscript and a digit of another script.
    expect("versions that cannot be ordered", [provenance.ordered(version) for version in ("unknown", "", "\u00b2.0", "9.+2", "9._1", "9.", "9..1", ".9", "9.2 ", "9.2\n", "\u0669.1")], [None] * 11)
    releases = lambda found: [one["version"] for one in found]  # noqa: E731
    # A file makes a row at the thresholds themselves: forty shared runs, when they are one in twenty of ours
    # or one in five of the release's file. One run more in each file and it does not.
    for name, our_runs, their_runs, row in (
        ("forty shared runs that are all of both files", 40, 40, True),
        ("forty shared runs that are 5% of ours", 800, 201, True),
        ("forty shared runs that are 20% of the release's file", 801, 200, True),
        ("forty shared runs that are less than either share", 801, 201, False),
    ):
        with tempfile.TemporaryDirectory() as scratch:
            sources = pathlib.Path(scratch) / "sources"
            sources.mkdir()
            (sources / "f.c").write_text(tokens(49, "shared") + " " + tokens(their_runs - 40, "theirs"))
            release = provenance.read_release(sources)
            ours = provenance.runs_of(tokens(49, "shared") + " " + tokens(our_runs - 40, "ours"))
            expect(name + ", in runs", (len(ours), len(release["runs"]["f.c"])), (our_runs, their_runs))
            expect(name, provenance.closest(provenance.shared_with(ours, release)[0], ours, release), ("f.c", 40, row))

    with tempfile.TemporaryDirectory() as scratch:
        nothing = pathlib.Path(scratch) / "sources"
        expect("a release that is not there", refused(lambda: provenance.read_release(nothing)), f"No SDK sources at {nothing}")
        nothing.mkdir()
        (nothing / "notes.txt").write_text("int x;\n")
        expect("a release without a source", refused(lambda: provenance.read_release(nothing)), f"No sources under {nothing}")
    expect("releases in order", releases(provenance.in_order([named("9.1.1"), named("7.1.0"), named("8.0.0")], named("9.2.0"))), ["7.1.0", "8.0.0", "9.1.1"])
    expect("releases in order, as numbers", releases(provenance.in_order([named("9.10.0"), named("9.2.0")], named("10.0"))), ["9.2.0", "9.10.0"])
    expect("no earlier release, and a report against one without a version", provenance.in_order([], named("unknown")), [])
    for name, earlier, against, said in (
        ("a release that is later than the report's", ["7.1.0", "9.2.0"], "8.0.0", "/sdk/9.2.0 is DeepStream 9.2.0 and /sdk/8.0.0 is DeepStream 8.0.0"),
        ("the report's own release", ["9.2.0"], "9.2.0", "/sdk/9.2.0 is DeepStream 9.2.0 and /sdk/9.2.0 is DeepStream 9.2.0"),
        ("the same release twice", ["7.1.0", "7.1.0"], "9.2.0", "/sdk/7.1.0 is DeepStream 7.1.0 and /sdk/7.1.0 is DeepStream 7.1.0"),
        ("the same release under two spellings", ["7.1.0", "7.1"], "9.2.0", "/sdk/7.1.0 is DeepStream 7.1.0 and /sdk/7.1 is DeepStream 7.1"),
        ("an earlier release without a version", ["7.1.0", "unknown"], "9.2.0", "/sdk/unknown states no version that can be put in order: 'unknown'"),
        ("a report against a release without a version", ["7.1.0"], "unknown", "/sdk/unknown states no version that can be put in order: 'unknown'"),
        ("a version of digits that are not numbers", ["\u00b2.0"], "9.2.0", "/sdk/\u00b2.0 states no version that can be put in order: '\u00b2.0'"),
    ):
        stopped = refused(lambda: provenance.in_order([named(version) for version in earlier], named(against)))
        expect(name, stopped is not None and stopped.startswith(said), True)

    # The line a token begins on survives what is removed before it: a comment over lines, a string over lines.
    text = "int first;\n/* a\n   comment\n   over lines */ int fifth_token_line;\nconst char* s = R\"x(two\nlines)x\"; int after;\n"
    lines = {word: line for word, line in provenance.tokens_of(text)}
    expect("the lines tokens begin on", (lines["first"], lines["fifth_token_line"], lines["s"], lines["after"]), (1, 4, 5, 6))
    expect("the lines of a file that begins with two empty ones", provenance.tokens_of("\n\nint a;\nint b;\n"), [("int", 3), ("a", 3), (";", 3), ("int", 4), ("b", 4), (";", 4)])
    expect("the runs of a text, whatever lines its comments and strings span", provenance.runs_of(text), provenance.runs_of('int first; int fifth_token_line; const char* s = ""; int after;'))
    # A run is ten tokens, and each of these is what the function gave before it kept lines: none of nine tokens,
    # one of ten, and of eleven a second that ends in the last. Tokens that join to the same letters differ.
    for words, hashes in (
        ("a b c d e f g h i", []),
        ("a b c d e f g h i j", ["93977e700cd45943"]),
        ("a b c d e f g h i j k", ["93977e700cd45943", "697bcbc8eec4dda6"]),
        ("ab c d e f g h i j k", ["48f5852662800047"]),
        ("a bc d e f g h i j k", ["83bae33c72259976"]),
    ):
        expect(f"the runs of {words!r}, in order", [run.hex() for run in provenance.run_hashes(provenance.tokens_of(words))], hashes)
        expect(f"the runs of {words!r}", provenance.runs_of(words), {bytes.fromhex(run) for run in hashes})
    # A comment is a space, so the two tokens it stands between stay two.
    expect("the runs of a text with a comment inside it", {run.hex() for run in provenance.runs_of("a/* c */b c d e f g h i j")}, {"93977e700cd45943"})
    # The same of a text with strings, a character and comments in it: what each is replaced by is in the runs.
    literals = 'x = "abc" + \'c\' + R"y(raw\ntext)y" ; /* c */ f ( a , b ) ; // tail\ng h'
    expect(
        "the runs of a text with strings and comments, in order",
        [run.hex() for run in provenance.run_hashes(provenance.tokens_of(literals))],
        [
            "2b0d03de15f48e73", "6872d4576ba5e3d2", "12a25ff81482f5a6", "84308d8683966249", "dd3a76fe404d294d", "c15b2346ffd94f65",
            "b7adededb647e221", "de15c16a27de6371", "ebab946daed09f59", "e6847fc401069d95", "207585b5fbfcf0bd",
        ],
    )
    expect("the lines of its tokens", [line for _, line in provenance.tokens_of(literals)], [1] * 10 + [2] * 8 + [3] * 2)
    # A run that occurs twice is there twice, in its places, and each place is a shared line.
    twice = "a b c d e f g h i j\na b c d e f g h i j\n"
    positions = [run.hex() for run in provenance.run_hashes(provenance.tokens_of(twice))]
    expect("the runs of a text that repeats itself", (len(positions), positions[0], positions[10], len(set(positions))), (11, "93977e700cd45943", "93977e700cd45943", 10))
    expect("the lines of a run that occurs twice", provenance.shared_lines(twice, provenance.runs_of("a b c d e f g h i j")), [1, 2])
    # A file's lines are counted as its tokens' lines are numbered: by its newlines, and a last line without one.
    expect("the lines of files", [provenance.line_count(text) for text in ("", "a", "a\n", "a\nb", "a\n\n", "a\x0cb\n")], [0, 1, 1, 2, 2, 1])
    # Lines 1 to 60 of ours are shared, line 61 on is not: the run that ends in a line counts that line.
    mixed = code(60, "shared") + code(20, "mine")
    expect("the lines of a file that are shared", provenance.ranges(provenance.shared_lines(mixed, provenance.runs_of(code(60, "shared")))), "1-60")
    expect("no line shared", provenance.shared_lines(mixed, provenance.runs_of(code(60, "unrelated"))), [])
    # A line is shared when a token of a shared run begins on it: not a comment between two of them, and not
    # the lines the inside of a string spans.
    ten = provenance.runs_of("a b c d e f g h i j")
    expect("a comment between the tokens of a run", provenance.shared_lines("a b c d e\n/* comment only */\nf g h i j\n", ten), [1, 3])
    expect("a line comment between the tokens of a run", provenance.shared_lines("a b c d e\n// comment only\n\nf g h i j\n", ten), [1, 4])
    quoted = provenance.runs_of('a b c d = "" ; e f')
    expect("a string over lines among the tokens of a run", provenance.shared_lines('a b c d = R"x(first\nsecond\nthird)x" ; e f\n', quoted), [1, 3])
    expect("numbers as ranges", provenance.ranges([3, 4, 5, 9, 12, 13]), "3-5, 9, 12-13")


def report_cases(failures):
    """A made-up repository and two made-up releases, and what the script writes of them when it is run."""

    def expect(name, found, wanted):
        if found != wanted:
            failures.append(f"{name}: {found!r}, not {wanted!r}")

    def write(directory, files):
        for name, text in files.items():
            (directory / name).parent.mkdir(parents=True, exist_ok=True)
            (directory / name).write_text(text)

    def run(*arguments):
        """What the script prints and what it says when it stops, run as from a command line."""
        printed = io.StringIO()
        own = sys.argv
        sys.argv = ["sdk_provenance_report.py", *map(str, arguments)]
        try:
            with contextlib.redirect_stdout(printed):
                stopped = refused(provenance.main)
        finally:
            sys.argv = own
        return printed.getvalue(), stopped

    own = provenance.ask_bazel, provenance.KNOWN_DESCENDANTS
    # No rule lists a file here, so a test is one by its path, and no made-up file is a known descendant.
    provenance.ask_bazel = lambda repository, bazel: {"named": set(), "of_tests": set(), "of_others": set()}
    provenance.KNOWN_DESCENDANTS = ()
    try:
        with tempfile.TemporaryDirectory() as scratch:
            scratch = pathlib.Path(scratch)
            root, old, new, report = scratch / "repository", scratch / "old/sources", scratch / "new/sources", scratch / "report.md"
            # Ours: a file the earlier release has under the tag and half of under MIT, which does not end in a
            # newline; one it has under the tag alone, and the later release half of; one only the later release
            # has; half of that one, under a name that sorts first; one only the earlier release has; one no
            # release has; one that shares eight statements with a file of the earlier release, too few to make
            # a row; and those that are not followed: seven under the tag, of which four are too small to be
            # listed and one shares nothing with either release, one with a head that names the tag beside a
            # licence, and a test.
            write(root / "src/a", {
                "Mine.cpp": code(60, "shared").rstrip("\n"),
                "Closed.cpp": code(60, "closed"),
                "Late.cpp": code(60, "late"),
                "Bit.cpp": code(30, "late") + code(30, "bit"),
                "Old.cpp": code(60, "old"),
                "Few.cpp": code(8, "more") + code(60, "few"),
                "Alone.cpp": code(60, "alone"),
                "Tagged.cpp": TAGGED + code(60, "shared"),
                "Small.cpp": TAGGED + code(5, "shared") + code(3, "rest"),
                "Tiny.cpp": TAGGED + code(5, "shared"),
                "Thin.cpp": TAGGED + code(5, "shared") + code(10, "thin"),
                "Nearly.cpp": TAGGED + tokens(208, "nearly") + " end",
                "Half.cpp": TAGGED + tokens(29, "half") + " " + tokens(20, "rest"),
                "Apart.cpp": TAGGED + code(60, "apart"),
                "Both.cpp": BOTH + code(60, "shared"),
                "MineTest.cpp": code(60, "shared"),
            })
            write(old, {
                "plugin/tagged.cpp": TAGGED + code(60, "shared"),
                "plugin/half.cpp": PERMISSIVE + code(30, "shared") + code(40, "other"),
                "plugin/closed.cpp": TAGGED + code(60, "closed"),
                "plugin/more.cpp": PERMISSIVE + code(60, "more"),
                "plugin/old.cpp": PERMISSIVE + code(60, "old"),
                "plugin/extra.cpp": TAGGED + code(60, "extra"),
            })
            # The third is larger than ours, so that a share of ours is not the same share of it. The last has
            # eight statements of the other half of `Bit.cpp`: too few to make a row. It is under MIT, so that
            # over both releases MIT is stated most, and Apache-2.0 and the tag equally often.
            write(new, {
                "plugin/open.cpp": APACHE + code(60, "shared"),
                "plugin/closed.cpp": APACHE + code(30, "closed") + code(40, "elsewhere"),
                "plugin/late.cpp": APACHE + code(60, "late") + code(20, "tail"),
                "plugin/small.cpp": PERMISSIVE + code(8, "bit"),
                "plugin/nearly.cpp": PERMISSIVE + tokens(208, "nearly"),
                "plugin/half.cpp": PERMISSIVE + tokens(29, "half"),
            })
            (old.parent / "version").write_text("Version: 7.1.0\n")
            (new.parent / "version").write_text("Version: 9.2.0\n")

            expect("a report without earlier releases", run("--sdk-sources", new, "--root", root, "--output", report), ("", None))
            plain = report.read_text()
            expect("a report without earlier releases has one table", "Through earlier releases" in plain, False)
            # The first table reads a head as it did: one that names the tag beside a licence states the licence.
            expect("the files of the first table", "7 files are listed; 2 of them carry `LicenseRef-NvidiaProprietary` and 5 do not." in plain, True)
            # All seven tagged files are counted under the table, the four too small to be listed too. Three of
            # those share 21 runs with one file: all of the runs of one, 21 of 39 of another, 21 of 81 of the
            # third. Two are at the numbers themselves: 199 of 200 runs is 99.5% and counts as the whole, and 20
            # of 40 is not more than half. One shares nothing, and is in the total and in neither count. Of the
            # 1,083 runs of the seven, 633 are in the release.
            expect(
                "the tagged files under the first table",
                [line for line in plain.splitlines() if line.startswith(("Of the ", "file, "))],
                [
                    "Of the 7 tagged files outside tests: 3 have at least 99.5% of their runs in one SDK",
                    "file, 4 have more than half, and 58% of all their distinct runs occur somewhere",
                ],
            )
            expect("a report with an earlier release", run("--sdk-sources", new, "--earlier", old, "--root", root, "--output", report), ("", None))
            whole = report.read_text()
            opening = plain + "\n## Through earlier releases\n"
            expect("what an earlier release adds comes after the report without it", whole[: len(opening)], opening)
            added = whole[len(plain) :].splitlines()
            tables = [line for line in added if line.startswith("|")]
            expect(
                "what each release's sources state",
                tables[:6],
                [
                    "| Licence stated | DeepStream 7.1.0 | DeepStream 9.2.0 |",
                    "| --- | ---: | ---: |",
                    "| `MIT` | 3 | 3 |",
                    "| `Apache-2.0` | 0 | 3 |",
                    "| `LicenseRef-NvidiaProprietary` | 3 | 0 |",
                    "| Source files | 6 | 6 |",
                ],
            )
            expect(
                "the files followed, each in each release",
                tables[6:],
                [
                    "| File | Release | Closest file | Of ours | Its licence then | Not under the tag | Of ours | Its licence then |",
                    "| --- | --- | --- | ---: | --- | --- | ---: | --- |",
                    "| `src/a/Closed.cpp` | 7.1.0 | `plugin/closed.cpp` | 100% | LicenseRef-NvidiaProprietary | none | | |",
                    "| `src/a/Closed.cpp` | 9.2.0 | `plugin/closed.cpp` | 49% | Apache-2.0 | the same | | |",
                    "| `src/a/Late.cpp` | 7.1.0 | not listed | | | | | |",
                    "| `src/a/Late.cpp` | 9.2.0 | `plugin/late.cpp` | 100% | Apache-2.0 | the same | | |",
                    "| `src/a/Mine.cpp` | 7.1.0 | `plugin/tagged.cpp` | 100% | LicenseRef-NvidiaProprietary | `plugin/half.cpp` | 49% | MIT |",
                    "| `src/a/Mine.cpp` | 9.2.0 | `plugin/open.cpp` | 100% | Apache-2.0 | the same | | |",
                    "| `src/a/Old.cpp` | 7.1.0 | `plugin/old.cpp` | 100% | MIT | the same | | |",
                    "| `src/a/Old.cpp` | 9.2.0 | not listed | | | | | |",
                    "| `src/a/Bit.cpp` | 7.1.0 | not listed | | | | | |",
                    "| `src/a/Bit.cpp` | 9.2.0 | `plugin/late.cpp` | 49% | Apache-2.0 | the same | | |",
                ],
            )
            expect("how many are followed", added[-1], "5 files are followed through 2 releases.")

            # The lines of four files. The sixty of the first are all shared, and the last of them does not end
            # in a newline. The second shares thirty with its closest file and eight more with another, which
            # are not counted. The third's closest file shares too little to make a row and is named all the
            # same: 39 of its 399 runs.
            printed, stopped = run(
                "--sdk-sources", new, "--earlier", old, "--root", root,
                "--lines", "src/a/Mine.cpp", "--lines", "src/a/Bit.cpp", "--lines", "src/a/Few.cpp", "--lines", "src/a/Alone.cpp",
            )
            expect(
                "the lines of four files",
                (printed.splitlines(), stopped),
                (
                    [
                        "src/a/Mine.cpp, DeepStream 7.1.0: 100% of its runs are in plugin/tagged.cpp (LicenseRef-NvidiaProprietary), on 60 of its 60 lines: 1-60",
                        "src/a/Mine.cpp, DeepStream 9.2.0: 100% of its runs are in plugin/open.cpp (Apache-2.0), on 60 of its 60 lines: 1-60",
                        "src/a/Bit.cpp, DeepStream 7.1.0: shares no run with any file",
                        "src/a/Bit.cpp, DeepStream 9.2.0: 49% of its runs are in plugin/late.cpp (Apache-2.0), on 30 of its 60 lines: 1-30",
                        "src/a/Few.cpp, DeepStream 7.1.0: 10% of its runs are in plugin/more.cpp (MIT), on 8 of its 68 lines: 1-8",
                        "src/a/Few.cpp, DeepStream 9.2.0: shares no run with any file",
                        "src/a/Alone.cpp, DeepStream 7.1.0: shares no run with any file",
                        "src/a/Alone.cpp, DeepStream 9.2.0: shares no run with any file",
                    ],
                    None,
                ),
            )

            # Without an earlier release the lines are those shared with the report's release.
            printed, stopped = run("--sdk-sources", new, "--root", root, "--lines", "src/a/Mine.cpp")
            expect(
                "the lines of a file without an earlier release",
                (printed.splitlines(), stopped),
                (["src/a/Mine.cpp, DeepStream 9.2.0: 100% of its runs are in plugin/open.cpp (Apache-2.0), on 60 of its 60 lines: 1-60"], None),
            )

            # Asked for lines, the script writes no report, an output named or not; and it says so when a file
            # it is asked about is not there, before it prints anything.
            report.write_text("as it was\n")
            printed, stopped = run("--sdk-sources", new, "--earlier", old, "--root", root, "--lines", "src/a/Alone.cpp", "--output", report)
            expect(
                "lines asked for with an output named",
                (printed.splitlines(), stopped, report.read_text()),
                (["src/a/Alone.cpp, DeepStream 7.1.0: shares no run with any file", "src/a/Alone.cpp, DeepStream 9.2.0: shares no run with any file"], None, "as it was\n"),
            )
            printed, stopped = run("--sdk-sources", new, "--earlier", old, "--root", root, "--lines", "src/a/Mine.cpp", "--lines", "src/a/Gone.cpp")
            expect("the lines of a file that is not there", (printed, stopped), ("", f"No file src/a/Gone.cpp under {root}"))

            # Two earlier releases, named with the later first: the tables and the lines have them oldest first.
            middle = scratch / "middle/sources"
            write(middle, {"plugin/open.cpp": APACHE + code(60, "shared")})
            (middle.parent / "version").write_text("Version: 8.0.0\n")
            expect("a report with two earlier releases", run("--sdk-sources", new, "--earlier", middle, "--earlier", old, "--root", root, "--output", report), ("", None))
            tables = [line for line in report.read_text().splitlines() if line.startswith("|")]
            expect("the releases of the census", [line for line in tables if line.startswith("| Licence stated")], ["| Licence stated | DeepStream 7.1.0 | DeepStream 8.0.0 | DeepStream 9.2.0 |"])
            expect(
                "one file through three releases",
                [line for line in tables if line.startswith("| `src/a/Mine.cpp` |") and "Our notice" not in line][-3:],
                [
                    "| `src/a/Mine.cpp` | 7.1.0 | `plugin/tagged.cpp` | 100% | LicenseRef-NvidiaProprietary | `plugin/half.cpp` | 49% | MIT |",
                    "| `src/a/Mine.cpp` | 8.0.0 | `plugin/open.cpp` | 100% | Apache-2.0 | the same | | |",
                    "| `src/a/Mine.cpp` | 9.2.0 | `plugin/open.cpp` | 100% | Apache-2.0 | the same | | |",
                ],
            )
            printed, stopped = run("--sdk-sources", new, "--earlier", middle, "--earlier", old, "--root", root, "--lines", "src/a/Mine.cpp")
            expect("the lines of one file in three releases", ([line.split(":")[0] for line in printed.splitlines()], stopped), (["src/a/Mine.cpp, DeepStream 7.1.0", "src/a/Mine.cpp, DeepStream 8.0.0", "src/a/Mine.cpp, DeepStream 9.2.0"], None))

            # Releases the table could not tell apart or put in order stop the report before it is written.
            report.unlink()
            for name, arguments, said in (
                ("an earlier release that is the later one", ("--sdk-sources", old, "--earlier", new), f"{new} is DeepStream 9.2.0 and {old} is DeepStream 7.1.0"),
                ("an earlier release named twice", ("--sdk-sources", new, "--earlier", old, "--earlier", old), f"{old} is DeepStream 7.1.0 and {old} is DeepStream 7.1.0"),
            ):
                printed, stopped = run(*arguments, "--root", root, "--output", report)
                expect(name, (printed, stopped is not None and stopped.startswith(said), report.exists()), ("", True, False))
    finally:
        provenance.ask_bazel, provenance.KNOWN_DESCENDANTS = own


def main():
    failures = []
    for name, rules, files, expected in RULE_CASES:
        with tempfile.TemporaryDirectory() as scratch:
            repository = pathlib.Path(scratch)
            for file in files:
                (repository / file).parent.mkdir(parents=True, exist_ok=True)
                (repository / file).write_text("int x;\n")
            of_tests, of_others = inventory.rule_sources("<query>" + "".join(rules) + "</query>", repository)
            if of_tests - of_others != expected:
                failures.append(f"{name}: {sorted(of_tests - of_others)} are called tests by their rules, not {sorted(expected)}")
            answers = {"named": set(files), "of_tests": of_tests, "of_others": of_others}
            by_name = {file for file in files if NAMED_TESTS.get(file, "Test." in file)}
            if inventory.test_files(files, answers) != expected | by_name:
                failures.append(f"{name}: the rules' answer and the names' are not joined")
    empty = {"named": set(), "of_tests": set(), "of_others": set()}
    for file, expected in NAMED_TESTS.items():
        if (file in inventory.test_files([file], empty)) != expected:
            failures.append(f"{file}: {'not ' if expected else ''}called a test by its path")
    for name, text, expected, tagged in LICENCE_CASES:
        found = provenance.licence_of(text)
        if found != expected:
            failures.append(f"{name}: read as {found!r}, not {expected!r}")
        if provenance.carries_tag(text) != tagged:
            failures.append(f"{name}: {'not ' if tagged else ''}said to carry the tag")
    release_cases(failures)
    report_cases(failures)
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print(f"{len(RULE_CASES)} sets of rules, {len(NAMED_TESTS)} paths, {len(LICENCE_CASES)} file heads, the made-up releases and the report of them are as they should be")


if __name__ == "__main__":
    main()
