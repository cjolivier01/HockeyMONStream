#!/usr/bin/env python3
"""What the two report generators decide without an SDK: which files are tests, and what a file's head says of its licence.

Both decisions are conservative by design. A file is called a test by its
build rules only when nothing outside test rules could be naming it, and a
licence is read from comments only. Each case below is one way of getting
that wrong.
"""

import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import batch_contract_inventory as inventory  # noqa: E402
import sdk_provenance_report as provenance  # noqa: E402

# (what the case shows, BUILD.bazel text by package, files, the files only test rules name)
BUILD_CASES = [
    (
        "a file only a test rule lists",
        {"src/a": 'cc_test(name = "unit", srcs = ["Only.cpp"])\ncc_library(name = "prod", srcs = ["Prod.cpp"])\n'},
        ["src/a/Only.cpp", "src/a/Prod.cpp"],
        {"src/a/Only.cpp"},
    ),
    (
        "a header only a testonly library lists",
        {"src/a": 'cc_library(name = "helpers", testonly = True, hdrs = ["Helper.h"])\n'},
        ["src/a/Helper.h"],
        {"src/a/Helper.h"},
    ),
    (
        "a file a production rule lists too",
        {"src/a": 'cc_test(name = "unit", srcs = ["Both.cpp"])\ncc_library(name = "prod", srcs = ["Both.cpp"])\n'},
        ["src/a/Both.cpp"],
        set(),
    ),
    (
        "a file a production rule takes from a variable",
        {"src/a": 'SOURCES = ["Shared.cpp"]\ncc_test(name = "unit", srcs = ["Shared.cpp"])\ncc_library(name = "prod", srcs = SOURCES)\n'},
        ["src/a/Shared.cpp"],
        set(),
    ),
    (
        "a file a production rule names by a label of the main repository",
        {"src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\n', "src/b": 'cc_library(name = "prod", srcs = ["@//src/a:Guard.cpp"])\n'},
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file a production rule names from parts",
        {"src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\ncc_library(name = "prod", srcs = ["{}.cpp".format("Guard")])\n'},
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file with a dash in its name that a production rule lists too",
        {"src/a": 'cc_test(name = "unit", srcs = ["k-means.cpp"])\n', "src/b": 'cc_library(name = "prod", srcs = ["//src/a:k-means.cpp"])\n'},
        ["src/a/k-means.cpp"],
        set(),
    ),
    (
        "a file a production glob matches and no rule names",
        {"src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\ncc_library(name = "prod", srcs = glob(["*.cpp"]))\n'},
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file a production glob matches by a pattern put together from parts",
        {"src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\ncc_library(name = "prod", srcs = glob(["*.{}".format("cpp")]))\n'},
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file a production glob matches by patterns held in a variable",
        {"src/a": 'PATTERNS = ["*." + "cpp"]\ncc_test(name = "unit", srcs = ["Guard.cpp"])\ncc_library(name = "prod", srcs = glob(PATTERNS))\n'},
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a header only a test rule includes as text",
        {"src/a": 'cc_test(name = "unit", srcs = ["UnitMain.cpp"], textual_hdrs = ["Table.inc"])\n'},
        ["src/a/UnitMain.cpp", "src/a/Table.inc"],
        {"src/a/UnitMain.cpp", "src/a/Table.inc"},
    ),
    (
        "a test by its name that an ordinary binary builds",
        {"src/a": 'cc_binary(name = "guard_test", srcs = ["GuardTest.cpp"])\ncc_library(name = "prod", srcs = ["Guard.cpp"])\n'},
        ["src/a/GuardTest.cpp", "src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file a production glob keeps through a nested exclusion",
        {
            "src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\n'
            'cc_library(name = "prod", srcs = glob(["*.cpp"], exclude = glob(["*.cpp"], exclude = ["Guard.cpp"])))\n'
        },
        ["src/a/Guard.cpp", "src/a/Other.cpp"],
        set(),
    ),
    (
        "a file a production glob excludes only under a condition",
        {
            "src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\n'
            'cc_library(name = "prod", srcs = glob(["*.cpp"], exclude = select({"//:hip": ["Guard.cpp"], "//conditions:default": []})))\n'
        },
        ["src/a/Guard.cpp"],
        set(),
    ),
    (
        "a file a test rule's glob excludes",
        {"src/a": 'cc_test(name = "unit", srcs = glob(["*.cpp"], exclude = ["Prod.cpp"]))\n'},
        ["src/a/Only.cpp", "src/a/Prod.cpp"],
        {"src/a/Only.cpp"},
    ),
    (
        "a file below a package of its own, which a glob above does not reach",
        {"src/a": 'cc_library(name = "prod", srcs = glob(["**/*.cpp"]))\n', "src/a/sub": 'cc_test(name = "unit", srcs = ["Deep.cpp"])\n'},
        ["src/a/Top.cpp", "src/a/sub/Deep.cpp"],
        {"src/a/sub/Deep.cpp"},
    ),
    (
        "a test rule's name and data beside its sources",
        {"src/a": 'cc_binary(name = "Verifier", testonly = True, srcs = ["Verifier.cpp"], data = ["Verifier.cpp"])\n'},
        ["src/a/Verifier.cpp"],
        {"src/a/Verifier.cpp"},
    ),
    (
        "a BUILD.bazel that cannot be read",
        {"src/a": 'cc_test(name = "unit", srcs = ["Guard.cpp"])\n', "src/b": 'cc_library(name = "prod", srcs = ["//src/a:Guard.cpp"]\n'},
        ["src/a/Guard.cpp"],
        set(),
    ),
]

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
    for name, builds, files, expected in BUILD_CASES:
        with tempfile.TemporaryDirectory() as scratch:
            repository = pathlib.Path(scratch)
            for package, text in builds.items():
                (repository / package).mkdir(parents=True, exist_ok=True)
                (repository / package / "BUILD.bazel").write_text(text)
            for file in files:
                (repository / file).parent.mkdir(parents=True, exist_ok=True)
                (repository / file).write_text("int x;\n")
            found = inventory.test_only_files(repository / "src", repository)
            if found != expected:
                failures.append(f"{name}: {sorted(found)} are called tests by their rules, not {sorted(expected)}")
            # A file is also a test by its path, whatever the rules say.
            by_name = {file for file in files if any(marker in file for marker in inventory.TEST_MARKERS)}
            if inventory.test_files(repository / "src", repository, files) != expected | by_name:
                failures.append(f"{name}: the rules' answer and the names' are not joined")
    for name, text, expected in LICENCE_CASES:
        found = provenance.licence_of(text)
        if found != expected:
            failures.append(f"{name}: read as {found!r}, not {expected!r}")
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print(f"{len(BUILD_CASES)} build layouts and {len(LICENCE_CASES)} file heads are read as they should be")


if __name__ == "__main__":
    main()
