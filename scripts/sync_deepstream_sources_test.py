#!/usr/bin/env python3
"""sync_deepstream_sources.py fails for each way a pin can go wrong.

Each case builds a small pin in a temporary directory, breaks one thing and
expects the message that names it. The pin has one header, one directory of
two sources, a patch for the directory and a patch for one file in it.
"""

import difflib
import hashlib
import os
import pathlib
import subprocess
import sys
import tempfile

SCRIPT = pathlib.Path(__file__).with_name("sync_deepstream_sources.py")
NOTICE = "/* Changed for a test: the manifest lists the patches."
LICENCE = "/*\n * SPDX-License-Identifier: Apache-2.0\n */\n"
HEADER = LICENCE + "int value;\n"
FIRST = LICENCE + "int first(void) {\n  return 1;\n}\n"
SECOND = LICENCE + "int second(void) {\n  return 2;\n}\n"
BUILD = """
HEADER_DEFINITIONS = ["ONE=two"]

LIBRARY_RENAMES = ["Renamed=Other"]

PATCHES = [
    "//src/shared:shared.patch",
    "patches/local.patch",
]

cc_library(
    name = "headers",
    defines = HEADER_DEFINITIONS,
)

genrule(
    name = "patched",
    srcs = PATCHES,
)

cc_library(
    name = "library",
    copts = ["-w"] + ["-D" + name for name in LIBRARY_RENAMES],
)
"""


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def diff(before, after, old, new):
    return "".join(difflib.unified_diff(before.splitlines(True), after.splitlines(True), old, new))


# For the directory, with a/ and b/ paths; and for one file, named bare.
SHARED = "What it changes and why.\n\n" + diff(FIRST, FIRST.replace("return 1", "return 10"), "a/first.c", "b/first.c")
LOCAL = diff(SECOND, SECOND.replace("return 2", "return 20"), "second.c", "second.c")


# In git's form, which GNU patch follows: first.c goes, and comes back as a link.
AS_A_LINK = (
    "diff --git a/first.c b/first.c\ndeleted file mode 100644\n"
    + diff(FIRST, "", "a/first.c", "/dev/null")
    + "diff --git a/first.c b/first.c\nnew file mode 120000\n--- /dev/null\n+++ b/first.c\n@@ -0,0 +1 @@\n+second.c\n\\ No newline at end of file\n"
)


def make(root):
    """A pin that passes."""
    directory = root / "third_party/deepstream"
    (directory / "includes").mkdir(parents=True)
    (directory / "src/lib").mkdir(parents=True)
    (directory / "patches").mkdir()
    (root / "src/shared").mkdir(parents=True)
    (directory / "LICENSE").write_text("Apache License\n")
    (directory / "includes/a.h").write_text(HEADER)
    (directory / "src/lib/first.c").write_text(FIRST)
    (directory / "src/lib/second.c").write_text(SECOND)
    (directory / "patches/local.patch").write_text(LOCAL)
    (root / "src/shared/shared.patch").write_text(SHARED)
    (directory / "BUILD.bazel").write_text(BUILD)
    (directory / "README.md").write_text("ours\n")
    (directory / "MANIFEST").write_text(
        "\n".join(
            [
                "# A test pin.",
                "repository https://example.invalid/sdk",
                "tag v1",
                "commit 0000000000000000000000000000000000000000",
                "licence Apache-2.0",
                "",
                "define ONE=two",
                "define Renamed=Other",
                f"notice {NOTICE}",
                f"patch {digest(SHARED)}  src/shared/shared.patch  src/lib",
                f"patch {digest(LOCAL)}  third_party/deepstream/patches/local.patch  src/lib/second.c",
                "",
                f"{digest('Apache License' + chr(10))}  LICENSE",
                f"{digest(HEADER)}  includes/a.h",
                f"{digest(FIRST)}  src/lib/first.c",
                f"{digest(SECOND)}  src/lib/second.c",
                "",
            ]
        )
    )
    return directory


def edit(path, old, new):
    text = path.read_text()
    assert old in text, (path, old)
    path.write_text(text.replace(old, new))


# What a run left in the directory it was called from. Nothing may be: each entry fails the test, whatever else the run did.
STRAY = []


def run(directory, *mode):
    """Run the script from an empty directory of its own."""
    with tempfile.TemporaryDirectory() as called_from:
        result = subprocess.run(
            [sys.executable, str(SCRIPT), "--directory", str(directory.resolve()), *mode], capture_output=True, text=True, cwd=called_from
        )
        left = sorted(os.listdir(called_from))
    if left:
        STRAY.append(f"{' '.join(mode)}: wrote {left} where it was called from")
    return result.returncode, result.stdout + result.stderr


def apply(directory):
    return run(directory, "--apply", str(directory.parent.parent / "out"), "--copy", "src/lib=lib")


def reshare(directory, text):
    """Replace the patch for the directory and record its new hash."""
    (directory.parent.parent / "src/shared/shared.patch").write_text(text)
    edit(directory / "MANIFEST", digest(SHARED), digest(text))


def relocal(directory, text):
    """Replace the patch for one file and record its new hash."""
    (directory / "patches/local.patch").write_text(text)
    edit(directory / "MANIFEST", digest(LOCAL), digest(text))


def repin(directory, name, text):
    """Change a pinned file and record its new hash, so that only what follows is at fault."""
    old = (directory / name).read_text()
    (directory / name).write_text(text)
    edit(directory / "MANIFEST", digest(old), digest(text))


# What --check must refuse: (what was broken, how, the message that names it).
CHECK_CASES = [
    ("a pinned file changed", lambda d: (d / "includes/a.h").write_text(HEADER + "int more;\n"), "differs from the manifest: includes/a.h"),
    ("a file the manifest does not list", lambda d: (d / "includes/b.h").write_text(HEADER), "not in the manifest: includes/b.h"),
    ("a pinned file is gone", lambda d: (d / "includes/a.h").unlink(), "missing: includes/a.h"),
    ("a pinned file lost its licence line", lambda d: repin(d, "includes/a.h", "int value;\n"), "not marked Apache-2.0: includes/a.h"),
    (
        "a shared patch changed",
        lambda d: (d.parent.parent / "src/shared/shared.patch").write_text(SHARED + "\n"),
        "differs from the manifest: src/shared/shared.patch",
    ),
    (
        "a local patch changed",
        lambda d: (d / "patches/local.patch").write_text(LOCAL + "\n"),
        "differs from the manifest: third_party/deepstream/patches/local.patch",
    ),
    (
        "a patch nothing lists",
        lambda d: (d / "patches/stray.patch").write_text("stray\n"),
        "a patch the manifest does not list: third_party/deepstream/patches/stray.patch",
    ),
    (
        "a patch for something that is not pinned",
        lambda d: edit(d / "MANIFEST", "local.patch  src/lib/second.c", "local.patch  src/lib/third.c"),
        "applies to src/lib/third.c, which is not pinned",
    ),
    (
        "the build names a patch the manifest does not list",
        lambda d: edit(d / "BUILD.bazel", '"patches/local.patch",', '"patches/local.patch",\n    "//src/shared:extra.patch",'),
        "BUILD.bazel names a patch the manifest does not list: src/shared/extra.patch",
    ),
    (
        "the same, in single quotes",
        lambda d: edit(d / "BUILD.bazel", '"patches/local.patch",', "\"patches/local.patch\",\n    '//src/shared:extra.patch',"),
        "BUILD.bazel names a patch the manifest does not list: src/shared/extra.patch",
    ),
    (
        "the build no longer names a listed patch",
        lambda d: edit(d / "BUILD.bazel", '    "//src/shared:shared.patch",\n', ""),
        "the manifest lists a patch BUILD.bazel does not name: src/shared/shared.patch",
    ),
    (
        "a patch named inside a command",
        lambda d: edit(d / "BUILD.bazel", "srcs = PATCHES,", 'srcs = PATCHES,\n    cmd = "patch -i $(location patches/local.patch)",'),
        "a patch named inside a longer string",
    ),
    (
        "a definition the manifest does not list",
        lambda d: edit(d / "BUILD.bazel", '["Renamed=Other"]', '["Renamed=Other", "New=1"]'),
        "BUILD.bazel sets a definition the manifest does not list: New=1",
    ),
    (
        "a listed definition dropped",
        lambda d: edit(d / "BUILD.bazel", 'HEADER_DEFINITIONS = ["ONE=two"]', "HEADER_DEFINITIONS = []"),
        "the manifest lists a definition BUILD.bazel does not set: ONE=two",
    ),
    (
        "a definition flag written out",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', '["-w", "-DUNLISTED=1"]'),
        "a definition flag outside the definition lists",
    ),
    (
        "the same, in single quotes",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', "['-w', '-DUNLISTED=1']"),
        "a definition flag outside the definition lists",
    ),
    (
        "a definition flag built from a constant",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', '["-w", "-D" + "UNLISTED=1"]'),
        "a definition flag outside the definition lists",
    ),
    (
        "an undefine",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', '["-w", "-UNDEBUG"]'),
        "a definition flag outside the definition lists",
    ),
    (
        "defines written in place",
        lambda d: edit(d / "BUILD.bazel", "defines = HEADER_DEFINITIONS,", 'defines = ["ONE=two"],'),
        "`defines` is not one of the definition lists",
    ),
    (
        "a definition list appended to",
        lambda d: edit(d / "BUILD.bazel", '\nPATCHES = [', '\nLIBRARY_RENAMES.append("New=1")\n\nPATCHES = ['),
        "LIBRARY_RENAMES is used in a way the check does not follow",
    ),
    (
        "a definition list added to",
        lambda d: edit(d / "BUILD.bazel", '\nPATCHES = [', '\nLIBRARY_RENAMES += ["New=1"]\n\nPATCHES = ['),
        "LIBRARY_RENAMES is changed after it is assigned",
    ),
    (
        "a definition list assigned twice",
        lambda d: edit(d / "BUILD.bazel", '\nPATCHES = [', '\nLIBRARY_RENAMES = ["Renamed=Other", "New=1"]\n\nPATCHES = ['),
        "LIBRARY_RENAMES is assigned twice",
    ),
    (
        "a definition list no target applies",
        lambda d: edit(d / "BUILD.bazel", "    defines = HEADER_DEFINITIONS,\n", ""),
        "HEADER_DEFINITIONS is not applied to any target",
    ),
    (
        "a definition list used as something else",
        lambda d: edit(d / "BUILD.bazel", 'copts = ["-w"] +', 'copts = HEADER_DEFINITIONS + ["-w"] +'),
        "HEADER_DEFINITIONS is used in a way the check does not follow",
    ),
    (
        "a definition passed through to the preprocessor",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', '["-w", "-Wp,-DUNLISTED=1"]'),
        "a definition flag outside the definition lists",
    ),
    (
        "a definition flag and its value as two arguments",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', '["-w", "-D", "UNLISTED=1"]'),
        "a definition flag outside the definition lists",
    ),
    (
        "a forced include",
        lambda d: edit(d / "BUILD.bazel", '["-w"]', '["-w", "-include", "more.h"]'),
        "a definition flag outside the definition lists",
    ),
    (
        "a patch under another suffix",
        lambda d: edit(d / "BUILD.bazel", '"patches/local.patch",', '"patches/local.patch",\n    "//src/shared:extra.diff",'),
        "BUILD.bazel names a patch the manifest does not list: src/shared/extra.diff",
    ),
    (
        "a loaded macro",
        lambda d: edit(d / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("//bazel:more.bzl", "more")\n\nHEADER_DEFINITIONS'),
        "a loaded macro can apply what the check cannot see",
    ),
    (
        "a build file that cannot be read",
        lambda d: edit(d / "BUILD.bazel", "genrule(", "genrule(("),
        "BUILD.bazel cannot be read",
    ),
    (
        "patches and no notice",
        lambda d: edit(d / "MANIFEST", f"notice {NOTICE}\n", ""),
        "no `notice` for the copies they change",
    ),
    (
        "a notice that closes the comment",
        lambda d: edit(d / "MANIFEST", f"notice {NOTICE}", "notice /* Changed. */"),
        "the `notice` must open a comment and not close it",
    ),
]

# What --apply must refuse.
APPLY_CASES = [
    (
        "a patch that is not the one recorded",
        lambda d: (d.parent.parent / "src/shared/shared.patch").write_text(SHARED.replace("return 10", "return 11")),
        "differs from the manifest: src/shared/shared.patch",
    ),
    (
        "a pinned file that is not the one recorded",
        lambda d: (d / "src/lib/first.c").write_text(FIRST + "\n"),
        "differs from the manifest: src/lib/first.c",
    ),
    (
        "a patch that needs fuzz",
        lambda d: repin(d, "src/lib/second.c", SECOND.replace("int second(void) {", "int second(void)\n{")),
        "does not apply to src/lib/second.c without fuzz",
    ),
    (
        "a changed file that opens with more than the comment's start",
        lambda d: repin(d, "src/lib/first.c", FIRST.replace("/*\n", "/* Changed by upstream\n", 1)),
        "does not open with a line that only starts a comment",
    ),
    (
        "a patch for something that is not copied",
        lambda d: edit(d / "MANIFEST", "local.patch  src/lib/second.c", "local.patch  includes/a.h"),
        "applies to includes/a.h, which is not being copied",
    ),
    (
        "patches and no notice",
        lambda d: edit(d / "MANIFEST", f"notice {NOTICE}\n", ""),
        "no `notice` for the copies its patches change",
    ),
    (
        "a patch that adds a file",
        lambda d: reshare(d, SHARED + "--- /dev/null\n+++ b/added.c\n@@ -0,0 +1 @@\n+int added;\n"),
        "a patch added src/lib/added.c",
    ),
    (
        "a patch that removes a file",
        lambda d: reshare(d, diff(FIRST, "", "a/first.c", "/dev/null")),
        "a patch removed src/lib/first.c",
    ),
    (
        "a patch that makes a copy a link to another",
        lambda d: reshare(d, AS_A_LINK),
        "has `deleted file mode`: a patch here changes the text of files that are there",
    ),
    (
        "a patch that copies a file to another name",
        lambda d: relocal(d, "diff --git a/second.c b/escaped.c\nsimilarity index 100%\ncopy from second.c\ncopy to escaped.c\n"),
        "has `similarity index`: a patch here changes the text of files that are there",
    ),
    (
        "a patch that copies one file over another, with its headers indented",
        lambda d: relocal(d, " diff --git a/second.c b/first.c\n copy from second.c\n copy to first.c\n"),
        "has `copy from`: a patch here changes the text of files that are there",
    ),
    (
        "a patch for one file with a change that fits another: it is tried on the one file, and does not fit",
        lambda d: relocal(d, LOCAL + diff(FIRST.replace("return 1", "return 10"), FIRST.replace("return 1", "return 11"), "first.c", "first.c")),
        "does not apply to src/lib/second.c without fuzz",
    ),
    (
        "a patch that renames a file",
        lambda d: relocal(d, "diff --git a/second.c b/escaped.c\nrename from second.c\nrename to escaped.c\n"),
        "has `rename from`: a patch here changes the text of files that are there",
    ),
]

# What --verify must refuse, each done to copies a correct --apply wrote.
VERIFY_CASES = [
    (
        "a copy changed after the patches",
        lambda out: (out / "lib/first.c").write_text((out / "lib/first.c").read_text() + "int more;\n"),
        "lib/first.c is not what the manifest's patches make of the pinned file",
    ),
    (
        "a copy left as published",
        lambda out: (out / "lib/second.c").write_text(SECOND),
        "lib/second.c is not what the manifest's patches make of the pinned file",
    ),
    ("a file beside the copies", lambda out: (out / "lib/extra.c").write_text("int extra;\n"), "the build produced lib/extra.c"),
    ("a copy that is missing", lambda out: (out / "lib/first.c").unlink(), "the build did not produce lib/first.c"),
    (
        "a link to a directory beside the copies",
        lambda out: (out / "injected").symlink_to(out.parent / "src"),
        "injected is a link to a directory or to nothing",
    ),
    ("a directory beside the copies that cannot be listed", lambda out: unlistable(out), "injected cannot be listed"),
]


def applies(scratch, failures):
    """A correct pin applies: every patch lands, each changed copy is marked and keeps its line count."""
    directory = make(scratch / "applies")
    # A file no patch touches stays as published. A patch for a directory
    # below the one copied is applied there, not to a file of that name.
    inner = LICENCE + "int inner(void) {\n  return 3;\n}\n"
    nested = diff(inner, inner.replace("return 3", "return 30"), "a/inner.c", "b/inner.c")
    (directory / "src/lib/third.c").write_text(LICENCE)
    (directory / "src/lib/sub").mkdir()
    (directory / "src/lib/sub/inner.c").write_text(inner)
    (directory / "patches/nested.patch").write_text(nested)
    edit(
        directory / "MANIFEST",
        f"{digest(SECOND)}  src/lib/second.c",
        f"{digest(SECOND)}  src/lib/second.c\n{digest(inner)}  src/lib/sub/inner.c\n{digest(LICENCE)}  src/lib/third.c",
    )
    edit(
        directory / "MANIFEST",
        "local.patch  src/lib/second.c",
        f"local.patch  src/lib/second.c\npatch {digest(nested)}  third_party/deepstream/patches/nested.patch  src/lib/sub",
    )
    code, output = apply(directory)
    out = directory.parent.parent / "out/lib"
    if code != 0:
        failures.append(f"a correct pin was not applied:\n{output}")
        return
    expected = {
        "first.c": FIRST.replace("return 1", "return 10").replace("/*", NOTICE, 1),
        "second.c": SECOND.replace("return 2", "return 20").replace("/*", NOTICE, 1),
        "sub/inner.c": inner.replace("return 3", "return 30").replace("/*", NOTICE, 1),
        "third.c": LICENCE,
    }
    for name, text in expected.items():
        if (out / name).read_text() != text:
            failures.append(f"{name} was not written as the manifest says:\n{(out / name).read_text()}")
    if sorted(file.relative_to(out).as_posix() for file in out.rglob("*") if file.is_file()) != sorted(expected):
        failures.append("applying left something else beside the copies")
    if len((out / "first.c").read_text().splitlines()) != len(FIRST.splitlines()):
        failures.append("the notice moved a line")
    # The copies it wrote are the ones --verify expects, until they are touched.
    code, output = run(directory, "--verify", str(out.parent), "--copy", "src/lib=lib")
    if code != 0:
        failures.append(f"the copies --apply wrote were not verified:\n{output}")


def merged(scratch, failures):
    """Two pinned directories copied to one place: every patch lands, and none reaches the other's files."""
    directory = make(scratch / "merged")
    out = directory.parent.parent / "out"
    code, output = run(directory, "--apply", str(out), "--copy", "src/lib=both", "--copy", "includes=both")
    expected = {
        "first.c": FIRST.replace("return 1", "return 10").replace("/*", NOTICE, 1),
        "second.c": SECOND.replace("return 2", "return 20").replace("/*", NOTICE, 1),
        "a.h": HEADER,
    }
    if code != 0 or {name: (out / "both" / name).read_text() for name in expected} != expected:
        failures.append(f"two directories copied to one place were not applied as the manifest says:\n{output}")


def text_that_reads_like_a_header(scratch, failures):
    """A file's own text may say what git's headers say: inside a hunk it is text, and the patch applies."""
    directory = make(scratch / "header-like-text")
    spoken = LICENCE + "/*\ncopy from the input once its stream has been waited for.\nrename to nothing.\n*/\nint second(void) {\n  return 2;\n}\n"
    repin(directory, "src/lib/second.c", spoken)
    relocal(directory, diff(spoken, spoken.replace("return 2", "return 20"), "second.c", "second.c"))
    code, output = apply(directory)
    written = directory.parent.parent / "out/lib/second.c"
    if code != 0 or written.read_text() != spoken.replace("return 2", "return 20").replace("/*", NOTICE, 1):
        failures.append(f"a patch whose context reads like a git header was not applied:\n{output}")


def as_module():
    """The script, to call its parts directly."""
    import importlib.util

    spec = importlib.util.spec_from_file_location("sync_deepstream_sources", SCRIPT)
    script = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(script)
    return script


# Which header a patch is refused for, or None: a header counts between hunks, behind blanks too, and not inside one.
HEADERS = [
    ("a header before any hunk", "diff --git a/s b/f\ncopy from s\ncopy to f\n", "copy from"),
    ("an indented header", " diff --git a/s b/f\n copy from s\n copy to f\n", "copy from"),
    ("a header behind a tab and an X", "\tXrename from s\n", "rename from"),
    ("a header after a hunk", "--- a/x\n+++ b/x\n@@ -1 +1 @@\n-a\n+b\nrename from s\nrename to t\n", "rename from"),
    ("a header after a hunk that ends without a newline", "--- a/x\n+++ b/x\n@@ -1,2 +1,2 @@\n-a\n+b\n copy to c\n\\ No newline at end of file\nGIT binary patch\n", "GIT binary patch"),
    ("a file's own line that reads like one", "--- a/x\n+++ b/x\n@@ -4,4 +4,4 @@\n /*\n copy from the input after waiting for its stream.\n */\n-int value = 1;\n+int value = 2;\n", None),
    ("lines taken out and put in that read like one", "--- a/x\n+++ b/x\n@@ -1,3 +1,3 @@\n a\n-new file mode 100644\n+deleted file mode 100644\n c\n", None),
]


def second_net(scratch, failures):
    """What stops a patch for one file from reaching another when the look for git's headers misses it.

    The script is called as a module with that look switched off, on the patch
    that copies one file over another. The file is patched in a directory
    that holds nothing else, and what the patch leaves there gives it away.
    """
    script = as_module()
    for name, patch, expected in HEADERS:
        if script.beyond_text(patch.encode()) != expected:
            failures.append(f"{name}: read as {script.beyond_text(patch.encode())!r}, not {expected!r}")
    script.beyond_text = lambda patch: None
    directory = make(scratch / "second-net")
    relocal(directory, "diff --git a/second.c b/first.c\ncopy from second.c\ncopy to first.c\n")
    _, entries, changes, _ = script.read_manifest(directory / "MANIFEST")
    out = directory.parent.parent / "out"
    try:
        script.apply_changes(directory, entries, changes, out, {"src/lib": "lib"})
        failures.append("a patch for one file copied it over another, and was applied")
    except SystemExit as stop:
        if "a patch for one file changes that file and nothing else" not in str(stop):
            failures.append(f"a patch for one file that reaches another was stopped for another reason: {stop}")
    if out.exists():
        failures.append("a patch for one file that reaches another left copies behind")


def snapshot(root):
    """Every path under `root` with what it holds, to see whether a run wrote anything."""
    return sorted(
        (path.relative_to(root).as_posix(), None if path.is_symlink() or path.is_dir() else path.read_bytes())
        for path in root.rglob("*")
    )


def link_into_pin(directory):
    out = directory.parent.parent / "out"
    out.mkdir()
    (out / "lib").symlink_to(directory / "src/lib")


def file_in_the_way(directory):
    out = directory.parent.parent / "out"
    (out / "lib").mkdir(parents=True)
    (out / "lib/first.c").symlink_to(directory / "src/lib/first.c")


def file_for_a_directory(directory):
    out = directory.parent.parent / "out"
    out.mkdir()
    (out / "blocked").write_text("not a directory\n")


def unlistable(out):
    """A directory with a file in it that can be opened by name and not found by listing."""
    (out / "injected").mkdir()
    (out / "injected/extra.h").write_text("int extra;\n")
    (out / "injected").chmod(0o111)


def unwritable_directory(directory):
    out = directory.parent.parent / "out"
    (out / "lib").mkdir(parents=True)
    (out / "lib").chmod(0o555)


def patch_that_reaches_a_header(directory):
    """The patch for src/lib gains a hunk for a file of another pinned directory."""
    reshare(directory, SHARED + diff(HEADER, HEADER.replace("int value;", "int other;"), "a/a.h", "b/a.h"))


def link_within_the_output(directory):
    """Second names for directories of the output, so that two paths that differ are one place."""
    out = directory.parent.parent / "out"
    (out / "lib").mkdir(parents=True)
    (out / "alias").symlink_to("lib")
    (out / "all/lib").mkdir(parents=True)
    (out / "same").symlink_to("all/lib")


REFUSED = [
    ("a copy named outside the output", None, ["--apply", "OUT", "--copy", "src/lib=../outside"], "must be relative paths that do not leave"),
    ("a copy named by an absolute path", None, ["--apply", "OUT", "--copy", "src/lib=/tmp/outside"], "must be relative paths that do not leave"),
    ("an output inside the pin", None, ["--apply", "PIN/out", "--copy", "src/lib=lib"], "contain one another"),
    ("the pin as the output", None, ["--apply", "PIN", "--copy", "src/lib=lib"], "contain one another"),
    ("a directory under the output that links into the pin", link_into_pin, ["--apply", "OUT", "--copy", "src/lib=lib"], "is a link; copies are written through directories only"),
    ("a copy below a file of another, through a link within the output", link_within_the_output, ["--apply", "OUT", "--copy", "src/lib=lib", "--copy", "includes=alias/first.c"], "is a link; copies are written through directories only"),
    ("one file copied to one place twice, through a link within the output", link_within_the_output, ["--apply", "OUT", "--copy", "src=all", "--copy", "src/lib=same"], "is a link; copies are written through directories only"),
    ("a file under the output that links into the pin", file_in_the_way, ["--apply", "OUT", "--copy", "src/lib=lib"], "is already there"),
    ("a second copy that is refused", None, ["--apply", "OUT", "--copy", "src/lib=lib", "--copy", "includes=../outside"], "must be relative paths that do not leave"),
    ("a second copy through a file", file_for_a_directory, ["--apply", "OUT", "--copy", "src/lib=lib", "--copy", "includes=blocked/nested"], "it is not a directory"),
    ("a second copy below a file of the first", None, ["--apply", "OUT", "--copy", "src/lib=lib", "--copy", "includes=lib/first.c"], "would be written below another copy"),
    ("one file copied to one place twice", None, ["--apply", "OUT", "--copy", "src=all", "--copy", "src/lib=all/lib"], "would be written twice"),
    ("one file copied to two places", None, ["--apply", "OUT", "--copy", "src=all", "--copy", "src/lib=another"], "would be copied to more than one place"),
    ("a directory under the output that cannot be written to", unwritable_directory, ["--apply", "OUT", "--copy", "src/lib=lib"], "cannot be written to"),
    ("a patch that reaches a file of another directory copied to the same place", patch_that_reaches_a_header, ["--apply", "OUT", "--copy", "src/lib=merged", "--copy", "includes=merged"], "does not apply to src/lib without fuzz"),
]


def refused(scratch, failures):
    """--apply writes nowhere but under its output, its output is not the pin, and it writes nothing before it refuses."""
    for index, (name, prepare, arguments, message) in enumerate(REFUSED):
        directory = make(scratch / f"refused-{index}")
        if prepare:
            prepare(directory)
        before = snapshot(scratch / f"refused-{index}")
        arguments = [item.replace("OUT", str(directory.parent.parent / "out")).replace("PIN", str(directory)) for item in arguments]
        code, output = run(directory, *arguments)
        if code == 0 or message not in output:
            failures.append(f"apply, {name}: not refused with `{message}`:\n{output}")
        if snapshot(scratch / f"refused-{index}") != before:
            failures.append(f"apply, {name}: wrote something before refusing")
        # What a case made unwritable is given back, so that the scratch directory can be removed.
        for path in (scratch / f"refused-{index}").rglob("*"):
            if path.is_dir() and not path.is_symlink():
                path.chmod(0o755)


def main():
    failures = []
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        code, output = run(make(scratch / "clean"), "--check")
        if code != 0:
            failures.append(f"a correct pin was rejected:\n{output}")
        applies(scratch, failures)
        merged(scratch, failures)
        second_net(scratch, failures)
        text_that_reads_like_a_header(scratch, failures)
        refused(scratch, failures)
        for runner, cases, kind in ((lambda d: run(d, "--check"), CHECK_CASES, "check"), (apply, APPLY_CASES, "apply")):
            for index, (name, breakage, message) in enumerate(cases):
                directory = make(scratch / f"{kind}-{index}")
                breakage(directory)
                code, output = runner(directory)
                if code == 0:
                    failures.append(f"{kind}, {name}: accepted")
                elif message not in output:
                    failures.append(f"{kind}, {name}: failed without saying `{message}`:\n{output}")
                # The copies reach the output only when everything applied.
                if (directory.parent.parent / "out").exists():
                    failures.append(f"{kind}, {name}: wrote copies before failing")
        for index, (name, breakage, message) in enumerate(VERIFY_CASES):
            directory = make(scratch / f"verify-{index}")
            code, output = apply(directory)
            out = directory.parent.parent / "out"
            breakage(out)
            code, output = run(directory, "--verify", str(out), "--copy", "src/lib=lib")
            if code == 0:
                failures.append(f"verify, {name}: accepted")
            elif message not in output:
                failures.append(f"verify, {name}: failed without saying `{message}`:\n{output}")
            for path in out.rglob("*"):
                if path.is_dir() and not path.is_symlink():
                    path.chmod(0o755)
    failures += STRAY
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print(
        f"a correct pin passes the check, applies and verifies; {len(CHECK_CASES)} broken ones fail the check, "
        f"{len(APPLY_CASES)} fail to apply and {len(VERIFY_CASES)} sets of copies fail to verify, each with its own message; "
        f"{len(REFUSED)} ways of writing outside the output or over something are refused, and no refusal leaves a copy behind"
    )


if __name__ == "__main__":
    main()
