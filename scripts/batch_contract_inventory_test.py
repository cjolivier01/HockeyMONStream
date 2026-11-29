#!/usr/bin/env python3
"""What the two report generators decide for themselves: which files are tests, and what a file's head says of its licence.

Which rules list which files is Bazel's answer, read from `bazel query
--output=xml`. What the generators add is reading that answer, and the rule
that a file is a test when test rules list it and no other rule does, or when
its path says so. A licence is read from comments only. Each case below is
one way of getting those wrong.
"""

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
# (what the case shows, the file's text, what its head says)
LICENCE_CASES = [
    ("an identifier in a comment", "// SPDX-License-Identifier: Apache-2.0\nint x;\n", "Apache-2.0"),
    ("the tag in a comment", "/*\n * SPDX-License-Identifier:\n * LicenseRef-NvidiaProprietary\n */\n", provenance.TAG),
    ("an identifier in a string", 'const char* text = "SPDX-License-Identifier: GPL-3.0";\n', provenance.UNRECOGNISED),
    ("the tag in a string", 'const char* text = "LicenseRef-NvidiaProprietary";\n', provenance.UNRECOGNISED),
    ("a notice wrapped over comment lines", "/*\n * " + MIT.replace("free of charge,", "free of charge,\n *") + "\n */\n", "MIT notice"),
    ("a notice in a string", f'const char* text = "{MIT}";\n', provenance.UNRECOGNISED),
    ("a notice in a raw string", f'const char* text = R"x(\n// {MIT}\n)x";\n', provenance.UNRECOGNISED),
    ("two notices, in the order they stand", f"// Licensed under the Apache License, Version 2.0\n// {MIT}\n", "Apache-2.0 notice, MIT notice"),
    ("a line that states one", "/*\n * License: CC 3.0 BY-NC (http://creativecommons.org/)\n */\n", "stated as CC 3.0 BY-NC (http://creativecommons.org/)"),
    ("a line that states one, in code", 'int f();\n  license: MIT\n', provenance.UNRECOGNISED),
    ("a comment that begins in the head and ends after it", "/*" + " x" * 3000 + f"\n * {MIT}\n */\n", "MIT notice"),
    ("a comment that begins after the head", "int a;\n" * 1000 + f"/* {MIT} */\n", provenance.UNRECOGNISED),
    ("no statement at all", "int x;\n", provenance.UNRECOGNISED),
]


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
    for name, text, expected in LICENCE_CASES:
        found = provenance.licence_of(text)
        if found != expected:
            failures.append(f"{name}: read as {found!r}, not {expected!r}")
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print(f"{len(RULE_CASES)} sets of rules, {len(NAMED_TESTS)} paths and {len(LICENCE_CASES)} file heads are read as they should be")


if __name__ == "__main__":
    main()
