#!/usr/bin/env python3
"""sync_deepstream_sources.py fails for each way a pin can go wrong.

Each case builds a small pin in a temporary directory, breaks one thing and
expects the message that names it. The pin has one header, one directory of
two sources, a patch for the directory and a patch for one file in it.

A pin can also hold files of the application to its commit where they stand:
one that replaces an upstream file and three built on one. Those cases, and
the ones that read a checkout or an installed SDK, are in `application`. The
checkout is a repository the test makes, so the test needs git. Some cases
take a directory's write bit away, or a file's read bit, to make a write or
a read fail: they need a user those bits hold for, which root is not.
"""

import contextlib
import difflib
import errno
import hashlib
import importlib.util
import io
import os
import pathlib
import shlex
import shutil
import subprocess
import sys
import tempfile

SCRIPT = pathlib.Path(__file__).with_name("sync_deepstream_sources.py")
# Git as the test and the script run it: with no configuration of the host's or the user's, an author of
# its own and one date, so that the repository the test makes has the same commits every time.
os.environ.update(
    GIT_CONFIG_GLOBAL=os.devnull,
    GIT_CONFIG_SYSTEM=os.devnull,
    GIT_AUTHOR_NAME="A test",
    GIT_AUTHOR_EMAIL="test@example.invalid",
    GIT_AUTHOR_DATE="2026-01-01T00:00:00Z",
    GIT_COMMITTER_NAME="A test",
    GIT_COMMITTER_EMAIL="test@example.invalid",
    GIT_COMMITTER_DATE="2026-01-01T00:00:00Z",
)
for name in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE"):
    os.environ.pop(name, None)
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


def run(directory, *mode, as_given=False, environment=None):
    """Run the script from an empty directory of its own.

    The pin's directory is named by where its path leads, or `as_given`:
    by the path itself, links and all. `environment` is added to the
    script's own.
    """
    named = os.path.abspath(directory) if as_given else directory.resolve()
    with tempfile.TemporaryDirectory() as called_from:
        result = subprocess.run(
            [sys.executable, str(SCRIPT), "--directory", str(named), *mode], capture_output=True, text=True, cwd=called_from, env={**os.environ, **(environment or {})}
        )
        left = sorted(os.listdir(called_from))
    if left:
        STRAY.append(f"{' '.join(mode)}: wrote {left} where it was called from")
    return result.returncode, result.stdout + result.stderr


def apply(directory):
    return run(directory, "--apply", str(directory.parent.parent / "out"), "--copy", "src/lib=lib")


def fake_git(directory):
    """A git that fails where it is told to and is git otherwise, in a directory to put first on a PATH: what to add to a script's environment for it.

    FAKE_GIT_FAIL is a text: a command line that has it, as its words with a
    space between them, ends with status 3 and says `made to fail`.
    FAKE_GIT_ASKED names a file that gets each command line, and
    FAKE_GIT_GIVEN one that gets, for each, the variables it was given
    whose names begin with GIT_.
    """
    directory.mkdir()
    (directory / "git").write_text(
        "#!/bin/sh\n"
        'if [ -n "${FAKE_GIT_ASKED:-}" ]; then echo "$*" >> "$FAKE_GIT_ASKED"; fi\n'
        'if [ -n "${FAKE_GIT_GIVEN:-}" ]; then echo $(env | grep "^GIT_") >> "$FAKE_GIT_GIVEN"; fi\n'
        'case "$*" in *"${FAKE_GIT_FAIL:-no such words in a command line}"*) echo "made to fail" >&2; exit 3 ;; esac\n'
        f'exec {shlex.quote(shutil.which("git"))} "$@"\n'
    )
    (directory / "git").chmod(0o755)
    return {"PATH": f"{directory}{os.pathsep}{os.environ['PATH']}"}


SHARED_FILE = '''
SHARED_RENAMES = ["Shared=Name"]

SHARED_PATCHES = ["//src/shared:shared.patch"]

def patched(name):
    native.genrule(name = name, srcs = SHARED_PATCHES)
'''
SDK_FILE = '''
load("@gst_plugin_dev//bazel:shared.bzl", "SHARED_RENAMES", "patched")

patched(name = "copies")

cc_library(
    name = "element",
    copts = ["-w"] + ["-D" + name for name in SHARED_RENAMES],
)
'''


def share(directory):
    """Move the shared patch and one more list into a file both build files load."""
    root = directory.parent.parent
    (root / "bazel").mkdir()
    (root / "bazel/shared.bzl").write_text(SHARED_FILE)
    (root / "buildfiles/third_party").mkdir(parents=True)
    (root / "buildfiles/third_party/deepstream.BUILD").write_text(SDK_FILE)
    edit(directory / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("//bazel:shared.bzl", "SHARED_RENAMES", "patched")\n\nHEADER_DEFINITIONS')
    edit(directory / "BUILD.bazel", '    "//src/shared:shared.patch",\n', "")
    edit(directory / "MANIFEST", "define Renamed=Other", "define Renamed=Other\ndefine Shared=Name")
    return root


def shared(breakage):
    """A case that breaks a pin with a shared file."""
    return lambda directory: breakage(share(directory))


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
        "the build names a patch the manifest does not list: src/shared/extra.patch",
    ),
    (
        "the same, in single quotes",
        lambda d: edit(d / "BUILD.bazel", '"patches/local.patch",', "\"patches/local.patch\",\n    '//src/shared:extra.patch',"),
        "the build names a patch the manifest does not list: src/shared/extra.patch",
    ),
    (
        "the build no longer names a listed patch",
        lambda d: edit(d / "BUILD.bazel", '    "//src/shared:shared.patch",\n', ""),
        "the manifest lists a patch the build does not name: src/shared/shared.patch",
    ),
    (
        "a patch named inside a command",
        lambda d: edit(d / "BUILD.bazel", "srcs = PATCHES,", 'srcs = PATCHES,\n    cmd = "patch -i $(location patches/local.patch)",'),
        "a patch named inside a longer string",
    ),
    (
        "a definition the manifest does not list",
        lambda d: edit(d / "BUILD.bazel", '["Renamed=Other"]', '["Renamed=Other", "New=1"]'),
        "the build sets a definition the manifest does not list: New=1",
    ),
    (
        "a listed definition dropped",
        lambda d: edit(d / "BUILD.bazel", 'HEADER_DEFINITIONS = ["ONE=two"]', "HEADER_DEFINITIONS = []"),
        "the manifest lists a definition the build does not set: ONE=two",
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
        "the build names a patch the manifest does not list: src/shared/extra.diff",
    ),
    (
        "a loaded macro",
        lambda d: edit(d / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("//bazel:more.bzl", "more")\n\nHEADER_DEFINITIONS'),
        "a loaded macro can apply what the check cannot see",
    ),
    (
        "the rules loaded from another repository",
        lambda d: edit(d / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("@other//cc:defs.bzl", "cc_library")\n\nHEADER_DEFINITIONS'),
        "a loaded macro can apply what the check cannot see",
    ),
    (
        "something that is not a rule loaded with the rules",
        lambda d: edit(d / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("@rules_cc//cc:defs.bzl", "cc_library", "more")\n\nHEADER_DEFINITIONS'),
        "a loaded macro can apply what the check cannot see",
    ),
    (
        "a rule loaded under another rule's name",
        lambda d: edit(d / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("@rules_cc//cc:defs.bzl", cc_library = "cc_test")\n\nHEADER_DEFINITIONS'),
        "a load that renames what it loads",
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

# What --check must refuse where the build file loads a shared file and the SDK
# has a build file of its own: each is held to the manifest as the pin's is.
SHARED_CASES = [
    (
        "a definition added to the shared file's list",
        shared(lambda root: edit(root / "bazel/shared.bzl", '["Shared=Name"]', '["Shared=Name", "More=Other"]')),
        "the build sets a definition the manifest does not list: More=Other",
    ),
    (
        "a patch named in the shared file and not in the manifest",
        shared(lambda root: edit(root / "bazel/shared.bzl", '["//src/shared:shared.patch"]', '["//src/shared:shared.patch", "//src/shared:more.patch"]')),
        "src/shared/more.patch",
    ),
    (
        "a shared file that loads another",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_RENAMES", '\nload("//bazel:more.bzl", "more")\n\nSHARED_RENAMES')),
        "//bazel:shared.bzl line 2: a loaded macro can apply what the check cannot see",
    ),
    (
        "a shared file that cannot be read",
        shared(lambda root: edit(root / "bazel/shared.bzl", "SHARED_RENAMES = [", "SHARED_RENAMES = [[")),
        "//bazel:shared.bzl cannot be read",
    ),
    (
        "a shared list that nothing applies",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", ' + ["-D" + name for name in SHARED_RENAMES]', "")),
        "SHARED_RENAMES is not applied to any target",
    ),
    (
        "a patch the SDK's build file names by itself",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", 'patched(name = "copies")', 'patched(name = "copies")\n\nEXTRA = ["@gst_plugin_dev//src/shared:more.patch"]')),
        "src/shared/more.patch",
    ),
    (
        "a definition the SDK's build file writes out",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "-DMore=Other"]')),
        "buildfiles/third_party/deepstream.BUILD line 8: a definition flag outside the definition lists",
    ),
    (
        "an SDK build file that loads something else",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", "\npatched(name", '\nload("@gst_plugin_dev//bazel:more.bzl", "more")\n\npatched(name')),
        "buildfiles/third_party/deepstream.BUILD line 4: a loaded macro can apply what the check cannot see",
    ),
    (
        "a list of the same name inside a macro of the shared file",
        shared(
            lambda root: edit(
                root / "bazel/shared.bzl",
                "    native.genrule(name = name, srcs = SHARED_PATCHES)",
                '    SHARED_RENAMES = ["Unlisted=1"]\n    native.cc_library(name = name, defines = SHARED_RENAMES)',
            )
        ),
        "//bazel:shared.bzl line 7: SHARED_RENAMES is bound somewhere other than the top of the file",
    ),
    (
        "a macro parameter with a list's name",
        shared(lambda root: edit(root / "bazel/shared.bzl", "def patched(name):", "def patched(name, SHARED_RENAMES = []):")),
        "SHARED_RENAMES is bound somewhere other than the top of the file",
    ),
    (
        "a load that gives a list's name to something else",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '"SHARED_RENAMES", "patched")', 'SHARED_RENAMES = "SHARED_PATCHES", patched = "patched")')),
        "buildfiles/third_party/deepstream.BUILD line 2: a load that renames what it loads",
    ),
    (
        "definitions unpacked from a dictionary",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", "SHARED_RENAMES],\n)", 'SHARED_RENAMES],\n    **{"defines": ["Unlisted=1"]}\n)')),
        "`defines` named as a string",
    ),
    (
        "a definition written with a space after the flag",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "-D Unlisted=1"]')),
        "a definition flag outside the definition lists",
    ),
    (
        "a forced include joined to its file",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "-includeextra.h"]')),
        "a definition flag outside the definition lists",
    ),
    (
        "a definition handed to the preprocessor",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "-Wp,-D,Unlisted=1"]')),
        "a compiler option the check does not know",
    ),
    (
        "a definition by the option's long name",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "--define-macro=Unlisted=1"]')),
        "a compiler option the check does not know",
    ),
    (
        "a forced include by the option's long name",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "--include=extra.h"]')),
        "a compiler option the check does not know",
    ),
    (
        "an option the check has not been told of",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"]', '["-w", "-fno-exceptions"]')),
        "buildfiles/third_party/deepstream.BUILD line 8: a compiler option the check does not know",
    ),
    (
        "options a function returns",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '["-w"] + ', 'select({"//conditions:default": ["-w"]}) + ')),
        "compiler options put together in a way the check does not follow",
    ),
    (
        "options unpacked from a dictionary",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", "SHARED_RENAMES],\n)", 'SHARED_RENAMES],\n    **{"copts": ["-w"]}\n)')),
        "`copts` named as a string",
    ),
    (
        "a list of options bound inside a macro",
        shared(lambda root: edit(root / "bazel/shared.bzl", "    native.genrule(name = name, srcs = SHARED_PATCHES)", '    MORE_COPTS = ["-w"]\n    native.cc_library(name = name, copts = MORE_COPTS)')),
        "MORE_COPTS is bound somewhere other than the top of the file",
    ),
    (
        "a list of options added to after it is read",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\nSHARED_COPTS = ["-w"]\n\nSHARED_COPTS.append("-pthread")\n\nSHARED_PATCHES')),
        "SHARED_COPTS is used in a way the check does not follow",
    ),
    (
        "a list of options handed to a function",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\nSHARED_COPTS = ["-w"]\n\nMORE = sorted(SHARED_COPTS)\n\nSHARED_PATCHES')),
        "SHARED_COPTS is used in a way the check does not follow",
    ),
    (
        "a list of options given to a function of these files by the attribute's name",
        shared(
            lambda root: (
                edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\nSHARED_COPTS = ["-w"]\n\ndef add_option(copts):\n    copts.append("-pthread")\n\nSHARED_PATCHES'),
                edit(root / "buildfiles/third_party/deepstream.BUILD", '"SHARED_RENAMES", "patched")', '"SHARED_COPTS", "SHARED_RENAMES", "add_option", "patched")\n\nadd_option(copts = SHARED_COPTS)'),
            )
        ),
        "`copts` is given to something that is not a rule the check reads",
    ),
    (
        "a list of definitions given to a function of these files by the attribute's name",
        shared(
            lambda root: (
                edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\ndef add_definition(defines):\n    defines.append("Unlisted=1")\n\nSHARED_PATCHES'),
                edit(root / "buildfiles/third_party/deepstream.BUILD", '"SHARED_RENAMES", "patched")', '"SHARED_RENAMES", "add_definition", "patched")\n\nadd_definition(defines = SHARED_RENAMES)'),
            )
        ),
        "`defines` is given to something that is not a rule the check reads",
    ),
    (
        "a function made on the spot and given a list by the attribute's name",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '\npatched(name = "copies")', '\nadd = lambda defines: defines.append("Unlisted=1")\n\nadd(defines = SHARED_RENAMES)\n\npatched(name = "copies")')),
        "`defines` is given to something that is not a rule the check reads",
    ),
    (
        "a list of definitions held by a dict and changed through it",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\nHOLDER = dict(defines = SHARED_RENAMES)\n\nHOLDER.values()[0].append("Unlisted=1")\n\nSHARED_PATCHES')),
        "`defines` is given to something that is not a rule the check reads",
    ),
    (
        "a list of definitions held by a struct and changed through it",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\nHOLDER = struct(defines = SHARED_RENAMES)\n\nHOLDER.defines.append("Unlisted=1")\n\nSHARED_PATCHES')),
        "`defines` is given to something that is not a rule the check reads",
    ),
    (
        "a function's own `native`",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\ndef change(native):\n    native.cc_library(name = "x", defines = SHARED_RENAMES)\n\nSHARED_PATCHES')),
        "`native` is bound in these files, where it has to mean Bazel's own",
    ),
    (
        "a function named for a rule",
        shared(lambda root: edit(root / "bazel/shared.bzl", "\nSHARED_PATCHES", '\ndef cc_library(name, defines):\n    defines.append("Unlisted=1")\n\nSHARED_PATCHES')),
        "`cc_library` is bound in these files, where it has to mean Bazel's own",
    ),
    (
        "a feature of the toolchain switched on",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", '    name = "element",', '    name = "element",\n    features = ["opt"],')),
        "`features` can switch on options the check does not see",
    ),
    (
        "features unpacked from a dictionary",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", "SHARED_RENAMES],\n)", 'SHARED_RENAMES],\n    **{"features": ["opt"]}\n)')),
        "`features` named as a string",
    ),
    (
        "an SDK build file that loads the shared file from another repository",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", "@gst_plugin_dev//bazel:shared.bzl", "@another_repository//bazel:shared.bzl")),
        "buildfiles/third_party/deepstream.BUILD line 2: a loaded macro can apply what the check cannot see",
    ),
    (
        "a patch the SDK's build file names in another repository",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", 'patched(name = "copies")', 'patched(name = "copies")\n\nEXTRA = ["@another_repository//src/shared:shared.patch"]')),
        "a patch that is not named by a label of this repository",
    ),
    (
        "a shared file and no SDK build file",
        shared(lambda root: (root / "buildfiles/third_party/deepstream.BUILD").unlink()),
        "buildfiles/third_party/deepstream.BUILD is not there",
    ),
    (
        "an SDK build file that cannot be read",
        shared(lambda root: edit(root / "buildfiles/third_party/deepstream.BUILD", 'copts = ["-w"]', 'copts = [["-w"]')),
        "buildfiles/third_party/deepstream.BUILD cannot be read",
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
        "a patch made src/lib/first.c something other than a file",
    ),
    (
        "a patch that copies a file to another name",
        lambda d: relocal(d, "diff --git a/second.c b/escaped.c\nsimilarity index 100%\ncopy from second.c\ncopy to escaped.c\n"),
        "left ['escaped.c', 'second.c']: a patch for one file changes that file and nothing else",
    ),
    (
        "a patch that copies one file over another, with its headers indented",
        lambda d: relocal(d, " diff --git a/second.c b/first.c\n copy from second.c\n copy to first.c\n"),
        "left ['first.c', 'second.c']: a patch for one file changes that file and nothing else",
    ),
    (
        "a patch for one file with a change that fits another: it is tried on the one file, and does not fit",
        lambda d: relocal(d, LOCAL + diff(FIRST.replace("return 1", "return 10"), FIRST.replace("return 1", "return 11"), "first.c", "first.c")),
        "does not apply to src/lib/second.c without fuzz",
    ),
    (
        "a patch that renames a file",
        lambda d: relocal(d, "diff --git a/second.c b/escaped.c\nrename from second.c\nrename to escaped.c\n"),
        "left ['escaped.c']: a patch for one file changes that file and nothing else",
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
    """A file's own text may say what git's headers say: a patch is not read for them, and applies."""
    directory = make(scratch / "header-like-text")
    spoken = LICENCE + "/*\ncopy from the input once its stream has been waited for.\nrename to nothing.\n*/\nint second(void) {\n  return 2;\n}\n"
    repin(directory, "src/lib/second.c", spoken)
    relocal(directory, diff(spoken, spoken.replace("return 2", "return 20"), "second.c", "second.c"))
    code, output = apply(directory)
    written = directory.parent.parent / "out/lib/second.c"
    if code != 0 or written.read_text() != spoken.replace("return 2", "return 20").replace("/*", NOTICE, 1):
        failures.append(f"a patch whose context reads like a git header was not applied:\n{output}")


def elsewhere(scratch, failures):
    """The NVIDIA build's way: single files to chosen places, read from an installed SDK, with the shared patches only."""
    directory = make(scratch / "elsewhere")
    root = directory.parent.parent
    # The SDK's files differ from the pinned ones and are not held to their hashes.
    sdk = root / "sdk/lib"
    sdk.mkdir(parents=True)
    first, second = (text.replace("/*\n", "/*\n * As installed.\n", 1) for text in (FIRST, SECOND))
    (sdk / "first.c").write_text(first)
    (sdk / "second.c").write_text(second)
    # A second shared patch, for one file, which goes to a name of its own.
    changed = HEADER.replace("int value;", "int other;")
    for_header = diff(HEADER, changed, "a.h", "a.h")
    (root / "src/shared/header.patch").write_text(for_header)
    edit(
        directory / "MANIFEST",
        "local.patch  src/lib/second.c",
        f"local.patch  src/lib/second.c\npatch {digest(for_header)}  src/shared/header.patch  includes/a.h",
    )
    # The patch for the pin alone is not there to be read.
    (directory / "patches/local.patch").unlink()
    files = ["--file", "src/lib/first.c=one/renamed_first.c", "--file", "src/lib/second.c=two/second.c", "--file", "includes/a.h=renamed.h"]
    out = root / "out"
    code, output = run(directory, "--apply", str(out), "--shared-only", "--from", f"src/lib={sdk}", *files)
    if code != 0 or "3 files copied, 2 changed by 2 patches" not in output:
        failures.append(f"single files from an installed SDK were not applied:\n{output}")
        return
    # The patch for the directory reaches its file wherever that goes and whatever it is called there.
    expected = {
        "one/renamed_first.c": first.replace("return 1", "return 10").replace("/*", NOTICE, 1),
        "two/second.c": second,
        "renamed.h": changed.replace("/*", NOTICE, 1),
    }
    for name, text in expected.items():
        if (out / name).read_text() != text:
            failures.append(f"{name} was not written as the manifest's shared patches make it:\n{(out / name).read_text()}")
    # --verify takes the same words. The SDK's files may lie beside the copies, as they do where a test finds
    # them, and are not counted as copies.
    shutil.copytree(root / "sdk", out / "sdk")
    verify = ["--verify", str(out), "--shared-only", "--from", f"src/lib={out / 'sdk/lib'}", *files]
    code, output = run(directory, *verify)
    if code != 0:
        failures.append(f"copies made of an installed SDK's files were not verified:\n{output}")
    # Only the files that were read are left out. Another file beside them is the build's doing.
    (out / "sdk/lib/extra.c").write_text("int extra;\n")
    code, output = run(directory, *verify)
    if code == 0 or "the build produced sdk/lib/extra.c" not in output:
        failures.append(f"a file beside the installed SDK's files was not reported:\n{output}")
    (out / "sdk/lib/extra.c").unlink()
    (out / "two/second.c").write_text(second + "int more;\n")
    code, output = run(directory, *verify)
    if code == 0 or "two/second.c is not what the manifest's patches make of the pinned file" not in output:
        failures.append(f"a changed copy of an installed SDK's file was verified:\n{output}")
    # A header that reads like the file the directory's patch changes.
    headers = root / "sdk/includes"
    headers.mkdir()
    (headers / "a.h").write_text(FIRST)
    for name, arguments, message in ELSEWHERE_REFUSED:
        target = root / f"out-{name.replace(' ', '-').replace(chr(39), '')}"
        code, output = run(directory, "--apply", str(target), *[item.replace("SDK", str(sdk)).replace("HEADERS", str(headers)) for item in arguments])
        if code == 0 or message not in output:
            failures.append(f"apply, {name}: not refused with `{message}`:\n{output}")
        if target.exists():
            failures.append(f"apply, {name}: wrote copies before failing")


# What --apply must refuse of the words the NVIDIA build uses.
ELSEWHERE_REFUSED = [
    ("a file that is not pinned", ["--shared-only", "--file", "src/lib/third.c=third.c"], "src/lib/third.c is not a pinned file"),
    ("a file named outside the output", ["--shared-only", "--file", "src/lib/first.c=../first.c"], "must be relative paths that do not leave"),
    (
        "another directory's file given the name a patch changes",
        ["--shared-only", "--from", "includes=HEADERS", "--file", "src/lib/second.c=backend/second.c", "--file", "includes/a.h=backend/first.c"],
        "does not apply to src/lib without fuzz",
    ),
    (
        "a patch for a file that is not being copied",
        ["--shared-only", "--file", "src/lib/first.c=first.c", "--file", "src/lib/second.c=second.c"],
        "src/shared/header.patch applies to includes/a.h, which is not being copied",
    ),
    ("an installed directory nothing is copied from", ["--shared-only", "--from", "includes=SDK", "--file", "src/lib/first.c=first.c"], "none of the files being copied is pinned under it"),
    ("an installed file that is missing", ["--shared-only", "--from", "src/lib=SDK/nowhere", "--file", "src/lib/first.c=first.c"], "cannot be read"),
    ("the pin's own patch, when it is not left out", ["--from", "src/lib=SDK", "--file", "src/lib/first.c=first.c", "--file", "src/lib/second.c=second.c"], "differs from the manifest: third_party/deepstream/patches/local.patch"),
    ("a file given twice", ["--shared-only", "--file", "src/lib/first.c=a.c", "--file", "src/lib/first.c=b.c"], "name each pinned directory or file once"),
]


def script_module():
    """The script as a module, for the two cases that watch its renames: no file system fails one on request."""
    spec = importlib.util.spec_from_file_location("sync_deepstream_sources_under_test", SCRIPT)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def snapshot(root):
    """Every path under `root` with what it holds, to see whether a run wrote anything. A link is its target, and a file that cannot be read is its mode."""

    def held(path):
        if path.is_symlink():
            return os.readlink(path)
        if path.is_dir():
            return None
        return path.read_bytes() if os.access(path, os.R_OK) else path.stat().st_mode

    return sorted((path.relative_to(root).as_posix(), held(path)) for path in root.rglob("*"))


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


# Files of the application that a pin holds to its commit where they stand. Upstream's notice is a comment
# of its own with the licence line. A file built on an upstream one keeps that notice and then names its base.
TAG = "LicenseRef-" + "NvidiaProprietary"
# The paragraph a notice under the licence carries, as upstream breaks its lines.
PARAGRAPH = [
    'Licensed under the Apache License, Version 2.0 (the "License");',
    "you may not use this file except in compliance with the License.",
    "You may obtain a copy of the License at",
    "",
    "http://www.apache.org/licenses/LICENSE-2.0",
    "",
    "Unless required by applicable law or agreed to in writing, software",
    'distributed under the License is distributed on an "AS IS" BASIS,',
    "WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.",
    "See the License for the specific language governing permissions and",
    "limitations under the License.",
]


def comment(lines, opens="/*\n", mark=" *", closes=" */\n"):
    """A comment of these lines: a block comment as upstream writes one, or lines that each begin with `mark`."""
    return opens + "".join(f"{mark} {line}\n" if line else f"{mark}\n" for line in lines) + closes


def notice(years, **how):
    return comment([f"SPDX-FileCopyrightText: Copyright (c) {years} Upstream. All rights reserved.", "SPDX-License-Identifier: Apache-2.0", "", *PARAGRAPH], **how)


def changed(base):
    """What the comment after the notice of a file built on `base` says, line for line."""
    return [
        "Changed by HockeyMONStream from the file NVIDIA published as",
        base,
        "at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.",
        "The changes are under HockeyMONStream's own licence, which LICENSING.md states.",
    ]


LINES = {"opens": "", "mark": "//", "closes": ""}
HASHES = {"opens": "", "mark": "#", "closes": ""}
THEIRS = notice("2020-2026")
KEPT = THEIRS + "\nint kept;\n"
BASE = THEIRS + "\nint base(void) {\n  return 1;\n}\n"
# Lines that each begin a comment are one comment: the base is named on the second, by itself.
SAID = comment(changed("src/apps/app/built.c"), **LINES)
BUILT = THEIRS + "\n" + SAID + "\nint base(void) {\n  return 2;\n}\n"
ALSO_BUILT = THEIRS + "\n" + comment(changed("src/apps/app/built.c")) + "\nint other(void) {\n  return 3;\n}\n"
SAMPLE = notice("2018-2026", **HASHES) + "\nsample:\n  enable: 1\n"
CONFIG_SAID = comment(changed("src/apps/app/sample.yml"), **HASHES)
CONFIG = SAMPLE.partition("\n\n")[0] + "\n\n" + CONFIG_SAID + "\nours:\n  enable: 1\n"
# The files as the repository keeps them, and the lines that hold them: two files are built on one base.
OURS = {"src/app/kept.h": KEPT, "src/app/built.cpp": BUILT, "src/app/also.cpp": ALSO_BUILT, "configs/app.yaml": CONFIG}
HELD = [
    f"replaces {digest(KEPT)}  src/app/kept.h  src/apps/app/kept.h",
    f"rebuilt {digest(SAMPLE)}  configs/app.yaml  src/apps/app/sample.yml",
    f"rebuilt {digest(BASE)}  src/app/also.cpp  src/apps/app/built.c",
    f"rebuilt {digest(BASE)}  src/app/built.cpp  src/apps/app/built.c",
]
READ = "1 files of the application are the commit's own and 3 are built on one and say so"
# What the repository the pin names has at the pinned commit: the pinned files, and those the application's stand for.
UPSTREAM = {
    "LICENSE": "Apache License\n",
    "includes/a.h": HEADER,
    "src/lib/first.c": FIRST,
    "src/lib/second.c": SECOND,
    "src/apps/app/kept.h": KEPT,
    "src/apps/app/built.c": BASE,
    "src/apps/app/sample.yml": SAMPLE,
    "src/apps/app/bare.c": "int bare;\n",
}
NO_COMMIT = "commit " + "0" * 40
# What the check says of a list the build file does more with than assign it once and add it to another.
USED = "APPLICATION_FILES is used other than as a list that `+` adds to another"
# What the check says of a comment after a notice that names the base and is not the words a rebuilt file says.
UNSAID = "that comment does not say, line for line"
# What the pin's build file gains with them: the list that names each by its label, and the filegroup the
# tests are given, which takes the list.
GIVEN = """
APPLICATION_FILES = [
    "//configs:app.yaml",
    "//src/app:also.cpp",
    "//src/app:built.cpp",
    "//src/app:kept.h",
]

filegroup(
    name = "pin",
    srcs = glob(["**"]) + APPLICATION_FILES,
)
"""


def label(name):
    return "//" + ":".join(name.rsplit("/", 1))


def hold(directory):
    """Give a pin its files of the application, the lines that hold them and the list that gives them to the tests. Returns the repository's root."""
    root = directory.parent.parent
    for name, text in OURS.items():
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text(text)
    with (directory / "MANIFEST").open("a") as manifest:
        manifest.write("\n" + "\n".join(HELD) + "\n")
    with (directory / "BUILD.bazel").open("a") as build:
        build.write(GIVEN)
    return root


def held(breakage):
    """A case that breaks a pin that holds files of the application."""
    return lambda directory: breakage(hold(directory))


def listed(root):
    return root / "third_party/deepstream/MANIFEST"


def rehold(root, name, text):
    """Change a file of the application and record its new hash, so that only what follows is at fault."""
    old = (root / name).read_text()
    (root / name).write_text(text)
    edit(listed(root), digest(old), digest(text))


def given(root):
    return root / "third_party/deepstream/BUILD.bazel"


def rename(root, old, new):
    """Give a file of the application another name: in the tree, in the manifest and in the build file's list."""
    (root / new).parent.mkdir(parents=True, exist_ok=True)
    (root / old).rename(root / new)
    edit(listed(root), f"  {old}  ", f"  {new}  ")
    edit(given(root), f'"{label(old)}"', f'"{label(new)}"')


def relink(root, name, target):
    """Move a file of the application to `target` and leave a link to it under its name."""
    (root / name).rename(target)
    (root / name).symlink_to(target)


def outside(root):
    """A path beside the repository, and so outside it."""
    return root.parent / f"{root.name}-outside"


def redirect(root, directory):
    """Move a directory of the repository aside and leave a link to it under its name."""
    (root / directory).rename(root / (directory + "-kept"))
    (root / directory).symlink_to(pathlib.PurePosixPath(directory).name + "-kept")


def use(root, statement):
    """Give the pin's build file one more statement that uses the list, between its assignment and the filegroup."""
    edit(given(root), "\nfilegroup(", f"\n{statement}\n\nfilegroup(")


def git(where, *arguments):
    return subprocess.run(["git", "-C", str(where), *arguments], check=True, capture_output=True, text=True).stdout


def checkout(where):
    """A checkout of the repository a pin names, at `where`, and its pinned commit, which it tags v1.

    The checkout has moved on since that commit, and every file has another text in the commit after it: what
    the script reads is the pinned commit, not what is checked out and not what a tag names.
    """
    for name, text in UPSTREAM.items():
        (where / name).parent.mkdir(parents=True, exist_ok=True)
        (where / name).write_text(text)
    # A link at the pinned commit: its bytes there are the path it points to, and no file's.
    (where / "src/apps/app/link.h").symlink_to("kept.h")
    git(where, "init", "--quiet")
    git(where, "add", ".")
    git(where, "commit", "--quiet", "--message", "the release")
    git(where, "tag", "v1")
    commit = git(where, "rev-parse", "HEAD").strip()
    for name in UPSTREAM:
        (where / name).write_text("moved on\n")
    git(where, "commit", "--quiet", "--all", "--message", "later")
    return where, commit


# What --check must refuse of a pin that holds files of the application, with nothing but the tree to read.
HELD_CASES = [
    (
        "a replaced file changed",
        held(lambda root: (root / "src/app/kept.h").write_text(KEPT + "int more;\n")),
        "differs from the manifest: src/app/kept.h, which replaces src/apps/app/kept.h",
    ),
    ("a replaced file is gone", held(lambda root: (root / "src/app/kept.h").unlink()), "missing: src/app/kept.h, which replaces src/apps/app/kept.h"),
    ("a replaced file with no hash", held(lambda root: edit(listed(root), digest(KEPT), "-")), "no hash recorded: src/app/kept.h"),
    (
        "a replaced file under another licence",
        held(lambda root: rehold(root, "src/app/kept.h", KEPT.replace("Apache-2.0", "MIT"))),
        "not marked Apache-2.0: src/app/kept.h",
    ),
    ("a rebuilt file is gone", held(lambda root: (root / "src/app/built.cpp").unlink()), "missing: src/app/built.cpp, which is built on src/apps/app/built.c"),
    (
        "a rebuilt file whose base has no hash",
        held(lambda root: edit(listed(root), f"{digest(BASE)}  src/app/built.cpp", "-  src/app/built.cpp")),
        "no hash recorded: src/apps/app/built.c, on which src/app/built.cpp is built",
    ),
    (
        "a rebuilt file that opens with code",
        held(lambda root: (root / "src/app/built.cpp").write_text("int first;\n" + BUILT)),
        "src/app/built.cpp does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt file with a line before its notice",
        held(lambda root: (root / "src/app/built.cpp").write_text("\n" + BUILT)),
        "src/app/built.cpp does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt file whose notice states another licence",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("Apache-2.0", "MIT"))),
        "src/app/built.cpp does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt file that states the licence only in its second comment",
        held(lambda root: (root / "src/app/built.cpp").write_text("/* Changed here. */\n" + THEIRS.replace("*/", "   src/apps/app/built.c */") + "int base;\n")),
        "src/app/built.cpp does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt file whose notice is not closed",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(" */\n", "\n", 1))),
        "src/app/built.cpp does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt file that still names the tag, below its two comments",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT + f"/* was {TAG} */\n")),
        f"src/app/built.cpp names {TAG}",
    ),
    (
        "a rebuilt file with its base's notice and nothing after it",
        held(lambda root: (root / "src/app/built.cpp").write_text(BASE)),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt file whose second comment names another file",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("src/apps/app/built.c", "src/apps/app/other.c"))),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt file whose second comment names a longer path that begins as its base's does",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("src/apps/app/built.c", "src/apps/app/built.cpp"))),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt file whose second comment names a longer path that ends as its base's does",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("src/apps/app/built.c", "more/src/apps/app/built.c"))),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt file whose second comment names its base's path with another suffix after it",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("src/apps/app/built.c\n", "src/apps/app/built.c.orig\n"))),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt file that names its base only in its third comment",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("// Changed by", "// Changed here.\n\n// Changed by"))),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt file that names its base only below its code",
        held(lambda root: (root / "src/app/built.cpp").write_text(BASE.replace("\nint", "\n// Changed here.\n\nint") + "// From src/apps/app/built.c.\n")),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c",
    ),
    (
        "a rebuilt configuration file whose notice states no licence",
        held(lambda root: (root / "configs/app.yaml").write_text(CONFIG.replace("# SPDX-License-Identifier: Apache-2.0\n", ""))),
        "configs/app.yaml does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt configuration file that names its base only in a value",
        held(lambda root: (root / "configs/app.yaml").write_text(CONFIG.replace(CONFIG_SAID, "from: src/apps/app/sample.yml\n"))),
        "configs/app.yaml does not follow its notice with a comment that names src/apps/app/sample.yml",
    ),
    (
        "a rebuilt configuration file that writes its comments as C does",
        held(lambda root: (root / "configs/app.yaml").write_text(THEIRS + CONFIG.partition("\n\n")[2])),
        "configs/app.yaml does not open with a comment that states Apache-2.0",
    ),
    (
        "a rebuilt source that writes its comments as a configuration file does",
        held(lambda root: (root / "src/app/built.cpp").write_text(CONFIG.replace("sample.yml", "built.c").replace("ours:\n  enable: 1", "int base;"))),
        "src/app/built.cpp does not open with a comment that states Apache-2.0",
    ),
    # The comment after the notice says that the file was changed, in the words the units write, line for line.
    (
        "a rebuilt file whose change comment is cut down to its base's path",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(SAID, "// src/apps/app/built.c\n"))),
        f"src/app/built.cpp names src/apps/app/built.c in the comment after its notice, and {UNSAID}",
    ),
    (
        "a rebuilt file whose change comment names its base at the end of a line",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("published as\n// src/apps", "published as src/apps"))),
        "src/app/built.cpp does not follow its notice with a comment that names src/apps/app/built.c, the file it is built on, on a line of its own",
    ),
    (
        "a rebuilt file whose change comment lacks its last sentence",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("// The changes are under HockeyMONStream's own licence, which LICENSING.md states.\n", ""))),
        f"src/app/built.cpp names src/apps/app/built.c in the comment after its notice, and {UNSAID}",
    ),
    (
        "a rebuilt file whose change comment lacks its first line",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("// Changed by HockeyMONStream from the file NVIDIA published as\n", ""))),
        f"src/app/built.cpp names src/apps/app/built.c in the comment after its notice, and {UNSAID}",
    ),
    (
        "a rebuilt file whose change comment lacks its third line",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("// at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.\n", ""))),
        f"src/app/built.cpp names src/apps/app/built.c in the comment after its notice, and {UNSAID}",
    ),
    (
        "a rebuilt file whose change comment says a line more",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("// The changes are", "// And nothing else was.\n// The changes are"))),
        f"src/app/built.cpp names src/apps/app/built.c in the comment after its notice, and {UNSAID}",
    ),
    (
        "a rebuilt file whose change comment says one word otherwise",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("// Changed by HockeyMONStream", "// Adapted by HockeyMONStream"))),
        f"src/app/built.cpp names src/apps/app/built.c in the comment after its notice, and {UNSAID}",
    ),
    (
        "a rebuilt configuration file whose change comment is cut down to its base's path",
        held(lambda root: (root / "configs/app.yaml").write_text(CONFIG.replace(CONFIG_SAID, "# src/apps/app/sample.yml\n"))),
        f"configs/app.yaml names src/apps/app/sample.yml in the comment after its notice, and {UNSAID}",
    ),
    # The notice is one as the base carries it: the licence line alone is not a notice.
    (
        "a rebuilt file whose notice is cut down to its licence line",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(THEIRS, "/* SPDX-License-Identifier: Apache-2.0 */\n"))),
        "src/app/built.cpp opens with a notice that has no copyright line",
    ),
    (
        "the same file: its notice has no paragraph either",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(THEIRS, "/* SPDX-License-Identifier: Apache-2.0 */\n"))),
        "src/app/built.cpp opens with a notice that lacks the paragraph a file under Apache-2.0 carries",
    ),
    (
        "a rebuilt file whose notice has no copyright line",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(" * SPDX-FileCopyrightText: Copyright (c) 2020-2026 Upstream. All rights reserved.\n", ""))),
        "src/app/built.cpp opens with a notice that has no copyright line",
    ),
    (
        "a rebuilt file whose notice names a holder and no year",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace("Copyright (c) 2020-2026 Upstream", "Copyright (c) Upstream"))),
        "src/app/built.cpp opens with a notice that has no copyright line",
    ),
    (
        "a rebuilt file whose notice has its two lines and no paragraph",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(THEIRS, THEIRS.partition(" *\n")[0] + " */\n"))),
        "src/app/built.cpp opens with a notice that lacks the paragraph a file under Apache-2.0 carries",
    ),
    (
        "a rebuilt file whose notice has a paragraph that is a sentence short",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(" * See the License for the specific language governing permissions and\n * limitations under the License.\n", ""))),
        "src/app/built.cpp opens with a notice that lacks the paragraph a file under Apache-2.0 carries",
    ),
    (
        "a rebuilt file whose notice has a paragraph without the licence's address",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(" * http://www.apache.org/licenses/LICENSE-2.0\n", ""))),
        "src/app/built.cpp opens with a notice that lacks the paragraph a file under Apache-2.0 carries",
    ),
    (
        "a rebuilt file whose notice has a paragraph without its first sentence",
        held(lambda root: (root / "src/app/built.cpp").write_text(BUILT.replace(' * Licensed under the Apache License, Version 2.0 (the "License");\n', ""))),
        "src/app/built.cpp opens with a notice that lacks the paragraph a file under Apache-2.0 carries",
    ),
    (
        "a rebuilt configuration file whose notice is cut down to its licence line",
        held(lambda root: (root / "configs/app.yaml").write_text("# SPDX-License-Identifier: Apache-2.0\n\n" + CONFIG_SAID + "\nours:\n  enable: 1\n")),
        "configs/app.yaml opens with a notice that has no copyright line",
    ),
    (
        "a rebuilt file of a kind whose comments the check does not read",
        held(lambda root: rename(root, "configs/app.yaml", "configs/app.txt")),
        "configs/app.txt is built on src/apps/app/sample.yml, and the check does not know how a file of its kind writes a comment",
    ),
    (
        "a replaced file named under third_party/",
        held(lambda root: rename(root, "src/app/kept.h", "third_party/app/kept.h")),
        "third_party/app/kept.h is under third_party/",
    ),
    (
        "a rebuilt file named in the pin's own directory",
        held(lambda root: rename(root, "src/app/built.cpp", "third_party/deepstream/src/lib/built.cpp")),
        "third_party/deepstream/src/lib/built.cpp is under third_party/",
    ),
    (
        "a file that one line replaces and another builds on a base",
        held(lambda root: edit(listed(root), "src/app/also.cpp", "src/app/kept.h")),
        "src/app/kept.h is named twice",
    ),
    (
        "a file named by two lines, spelled two ways",
        held(lambda root: edit(listed(root), "src/app/also.cpp", "src/./app//built.cpp")),
        "src/app/built.cpp is named twice",
    ),
    (
        "a local path that leaves the repository",
        held(lambda root: edit(listed(root), "  src/app/kept.h  ", "  ../app/kept.h  ")),
        "paths must stay inside the repository",
    ),
    (
        "a local path from the root of the file system",
        held(lambda root: edit(listed(root), "  src/app/kept.h  ", f"  {root}/src/app/kept.h  ")),
        "paths must stay inside the repository",
    ),
    (
        "an upstream path that leaves its repository",
        held(lambda root: edit(listed(root), "  src/apps/app/kept.h", "  ../apps/app/kept.h")),
        "paths must stay inside the repository",
    ),
    (
        "a line whose file the build file's list does not name",
        held(lambda root: edit(given(root), '    "//src/app:kept.h",\n', "")),
        "src/app/kept.h is not among the files BUILD.bazel gives the check",
    ),
    (
        "lines, and a build file with no such list",
        held(lambda root: edit(given(root), GIVEN, "")),
        "configs/app.yaml is not among the files BUILD.bazel gives the check",
    ),
    (
        "a file in the build file's list that no line names",
        held(lambda root: edit(given(root), '    "//src/app:kept.h",\n', '    "//src/app:kept.h",\n    "//src/app:more.h",\n')),
        "BUILD.bazel gives the check src/app/more.h, which no `replaces` or `rebuilt` line names",
    ),
    (
        "a list the filegroup does not take",
        held(lambda root: edit(given(root), 'glob(["**"]) + APPLICATION_FILES', 'glob(["**"])')),
        "the `pin` filegroup does not add APPLICATION_FILES to its `srcs`",
    ),
    (
        "a list the filegroup takes only some of",
        held(lambda root: edit(given(root), 'glob(["**"]) + APPLICATION_FILES', 'glob(["**"]) + [name for name in APPLICATION_FILES if "kept" in name]')),
        "the `pin` filegroup does not add APPLICATION_FILES to its `srcs`",
    ),
    (
        "a list that another filegroup takes, and not the one the tests are given",
        held(lambda root: edit(given(root), 'name = "pin"', 'name = "others"')),
        "the `pin` filegroup does not add APPLICATION_FILES to its `srcs`",
    ),
    (
        "a list put together from parts",
        held(lambda root: edit(given(root), '    "//src/app:kept.h",\n]', '] + ["//src/app:kept.h"]')),
        "APPLICATION_FILES is not a plain list of labels of this repository",
    ),
    (
        "a list that names a file of another repository",
        held(lambda root: edit(given(root), '"//src/app:kept.h"', '"@elsewhere//src/app:kept.h"')),
        "APPLICATION_FILES is not a plain list of labels of this repository",
    ),
    (
        "a list assigned a second time",
        held(lambda root: edit(given(root), "\nfilegroup(", '\nAPPLICATION_FILES = ["//src/app:kept.h"]\n\nfilegroup(')),
        "APPLICATION_FILES is assigned twice",
    ),
    ("a list that is added to after its assignment", held(lambda root: use(root, 'APPLICATION_FILES += ["//src/app:more.h"]')), f"line 33: {USED}"),
    ("a list that is emptied after its assignment", held(lambda root: use(root, "APPLICATION_FILES.clear()")), f"line 33: {USED}"),
    ("a list that is appended to", held(lambda root: use(root, 'APPLICATION_FILES.append("//src/app:more.h")')), f"line 33: {USED}"),
    ("a list an item of which is assigned", held(lambda root: use(root, 'APPLICATION_FILES[0] = "//src/app:more.h"')), f"line 33: {USED}"),
    ("a list that is given another name", held(lambda root: use(root, "ALSO = APPLICATION_FILES")), f"line 33: {USED}"),
    ("a list that is handed to a function", held(lambda root: use(root, 'filegroup(name = "more", srcs = sorted(APPLICATION_FILES))')), f"line 33: {USED}"),
    (
        "a replaced file that is a link to a file of the repository with the same bytes",
        held(lambda root: relink(root, "src/app/kept.h", root / "src/app/elsewhere.h")),
        "src/app/kept.h is reached through a link, which leads to",
    ),
    (
        "a replaced file that is a link to a file outside the repository",
        held(lambda root: relink(root, "src/app/kept.h", outside(root))),
        "src/app/kept.h is reached through a link, which leads to",
    ),
    (
        "a rebuilt file that is a link to a file of the repository",
        held(lambda root: relink(root, "src/app/built.cpp", root / "src/app/elsewhere.cpp")),
        "src/app/built.cpp is reached through a link, which leads to",
    ),
    (
        "a rebuilt file below a directory that is a link",
        held(lambda root: redirect(root, "src/app")),
        "src/app/built.cpp is reached through a link, which leads to",
    ),
    ("a line whose hash is not one", held(lambda root: edit(listed(root), digest(KEPT), "0123abcd")), "MANIFEST:18: not a field"),
    ("a line with one path", held(lambda root: edit(listed(root), "src/app/kept.h  src/apps/app/kept.h", "src/app/kept.h")), "MANIFEST:18: not a field"),
    ("a line of a kind the manifest does not have", held(lambda root: edit(listed(root), "replaces ", "copies ")), "MANIFEST:18: not a field"),
]

# What --compare must refuse of such a pin: (what was broken, how, given the root and the checkout, the message).
COMPARE_CASES = [
    (
        "an upstream path the commit does not have, for a replaced file",
        lambda root, upstream: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app/gone.h"),
        "not in the pinned commit: src/apps/app/gone.h, which the manifest says src/app/kept.h replaces",
    ),
    (
        "an upstream path the commit does not have, for a rebuilt file",
        lambda root, upstream: (
            edit(listed(root), "src/app/built.cpp  src/apps/app/built.c", "src/app/built.cpp  src/apps/app/gone.c"),
            edit(root / "src/app/built.cpp", "src/apps/app/built.c", "src/apps/app/gone.c"),
        ),
        "not in the pinned commit: src/apps/app/gone.c, which the manifest says src/app/built.cpp is built on",
    ),
    (
        "an upstream path that is a link in the commit, for a replaced file",
        lambda root, upstream: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app/link.h"),
        "a link in the pinned commit, and no file: src/apps/app/link.h, which the manifest says src/app/kept.h replaces",
    ),
    (
        "an upstream path that is a link in the commit, for a rebuilt file",
        lambda root, upstream: edit(listed(root), "src/app/built.cpp  src/apps/app/built.c", "src/app/built.cpp  src/apps/app/link.h"),
        "a link in the pinned commit, and no file: src/apps/app/link.h, which the manifest says src/app/built.cpp is built on",
    ),
    (
        "a replaced file that is a link to a file with the commit's bytes",
        lambda root, upstream: relink(root, "src/app/kept.h", root / "src/app/elsewhere.h"),
        "src/app/kept.h is reached through a link, which leads to",
    ),
    (
        "an upstream path that is a directory of the commit",
        lambda root, upstream: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app"),
        "not in the pinned commit: src/apps/app, which the manifest says src/app/kept.h replaces",
    ),
    (
        # Git lists what is under such a path: the first file there is not the file the line names.
        "an upstream path that ends in a slash",
        lambda root, upstream: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app/"),
        "not in the pinned commit: src/apps/app/, which the manifest says src/app/kept.h replaces",
    ),
    (
        "a replaced file that is not the commit's, with its own hash recorded",
        lambda root, upstream: rehold(root, "src/app/kept.h", KEPT + "int more;\n"),
        "differs from the pinned commit: src/app/kept.h, which replaces src/apps/app/kept.h",
    ),
    (
        "a base whose recorded hash is not the commit's",
        lambda root, upstream: edit(listed(root), f"{digest(BASE)}  src/app/built.cpp", f"{digest(KEPT)}  src/app/built.cpp"),
        "differs from the pinned commit: the hash recorded for src/apps/app/built.c, on which src/app/built.cpp is built",
    ),
    (
        "a rebuilt file whose first comment is its base's notice under another year",
        lambda root, upstream: edit(root / "src/app/built.cpp", "2020-2026", "2020-2027"),
        "src/app/built.cpp does not open with the notice src/apps/app/built.c has at the pinned commit, unchanged",
    ),
    (
        "a rebuilt configuration file whose first comment is not its base's",
        lambda root, upstream: edit(root / "configs/app.yaml", "All rights reserved.", "Some rights reserved."),
        "configs/app.yaml does not open with the notice src/apps/app/sample.yml has at the pinned commit, unchanged",
    ),
    (
        "a base of a kind whose comments the check does not read",
        lambda root, upstream: (
            edit(listed(root), "configs/app.yaml  src/apps/app/sample.yml", "configs/app.yaml  LICENSE"),
            edit(root / "configs/app.yaml", "src/apps/app/sample.yml", "LICENSE"),
        ),
        "LICENSE is the base of configs/app.yaml, and the check does not know how a file of its kind writes a comment",
    ),
    (
        "a base that opens with no comment",
        lambda root, upstream: (
            edit(listed(root), f"{digest(BASE)}  src/app/built.cpp  src/apps/app/built.c", f"{digest('int bare;' + chr(10))}  src/app/built.cpp  src/apps/app/bare.c"),
            edit(root / "src/app/built.cpp", "src/apps/app/built.c", "src/apps/app/bare.c"),
        ),
        "src/apps/app/bare.c opens with no comment at the pinned commit: src/app/built.cpp has no notice of its base's to keep",
    ),
    (
        "a pinned file that is not the commit's, with its own hash recorded",
        lambda root, upstream: repin(root / "third_party/deepstream", "includes/a.h", HEADER + "int more;\n"),
        "differs from the pinned commit: includes/a.h",
    ),
    (
        "a pinned file the commit does not have",
        lambda root, upstream: (
            (root / "third_party/deepstream/includes/a.h").rename(root / "third_party/deepstream/includes/b.h"),
            edit(listed(root), "  includes/a.h", "  includes/b.h"),
        ),
        "includes/b.h is not in ",
    ),
    (
        "a checkout that does not have the commit",
        lambda root, upstream: edit(listed(root), "commit ", "commit 1111111111111111111111111111111111111111\n# was "),
        "does not show commit 1111111111111111111111111111111111111111, which is the pin",
    ),
]

# What --upstream must refuse, and write nothing: the tree has a pinned file to refresh, which stays as it was.
UPSTREAM_CASES = [
    (
        "an upstream path the commit does not have, for a replaced file",
        lambda root: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app/gone.h"),
        "src/apps/app/gone.h is not in ",
    ),
    (
        "an upstream path the commit does not have, for a rebuilt file",
        lambda root: edit(listed(root), "src/app/built.cpp  src/apps/app/built.c", "src/app/built.cpp  src/apps/app/gone.c"),
        "src/apps/app/gone.c is not in ",
    ),
    ("a replaced file that is not there to rewrite", lambda root: (root / "src/app/kept.h").unlink(), "src/app/kept.h is not a file here"),
    (
        "a replaced file that is a link to another",
        lambda root: ((root / "src/app/kept.h").unlink(), (root / "src/app/kept.h").symlink_to("built.cpp")),
        "src/app/kept.h is a link: --upstream writes files",
    ),
    (
        "a rebuilt file below a directory that is a link",
        lambda root: redirect(root, "configs"),
        "configs/app.yaml is reached through /",
    ),
    (
        "an upstream path that is a link in the commit, for a replaced file",
        lambda root: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app/link.h"),
        "src/apps/app/link.h is a link in ",
    ),
    (
        "an upstream path that is a link in the commit, for a rebuilt file",
        lambda root: edit(listed(root), "src/app/built.cpp  src/apps/app/built.c", "src/app/built.cpp  src/apps/app/link.h"),
        "src/apps/app/link.h is a link in ",
    ),
    (
        "a pinned file that is a link in the commit",
        lambda root: edit(listed(root), "  src/lib/second.c", "  src/apps/app/link.h"),
        "src/apps/app/link.h is a link in ",
    ),
    (
        "an upstream path that ends in a slash, under which the commit has files",
        lambda root: edit(listed(root), "  src/apps/app/kept.h", "  src/apps/app/"),
        "src/apps/app/ is not in ",
    ),
    (
        "a replaced file that cannot be read",
        lambda root: ((root / "src/app/kept.h").write_text("as it was before\n"), (root / "src/app/kept.h").chmod(0)),
        "src/app/kept.h cannot be read: Permission denied. --upstream has written nothing",
    ),
    (
        "a replaced file that cannot be written",
        lambda root: ((root / "src/app/kept.h").write_text("as it was before\n"), (root / "src/app/kept.h").chmod(0o444)),
        "src/app/kept.h cannot be written: --upstream has written nothing",
    ),
    (
        "a replaced file in a directory nothing can be written in",
        lambda root: ((root / "src/app/kept.h").write_text("as it was before\n"), (root / "src/app").chmod(0o555)),
        "src/app, where kept.h goes: --upstream has written nothing",
    ),
    (
        "a pinned file that is a link",
        lambda root: ((root / "third_party/deepstream/includes/a.h").unlink(), (root / "third_party/deepstream/includes/a.h").symlink_to("../src/lib/first.c")),
        "third_party/deepstream/includes/a.h is a link: --upstream writes files",
    ),
    (
        "a pinned file whose place a directory has taken",
        lambda root: ((root / "third_party/deepstream/includes/a.h").unlink(), (root / "third_party/deepstream/includes/a.h").mkdir()),
        "includes/a.h is a link, or no file: --upstream writes files, and has written nothing",
    ),
    (
        # A directory that was made for a new pinned file is taken away again, with what was written in it.
        "a replaced file beside which no file can be written, after a directory was made for a new pinned file",
        lambda root: (
            edit(listed(root), f"{digest(SECOND)}  src/lib/second.c", f"{digest(SECOND)}  src/lib/second.c\n-  src/apps/app/built.c"),
            rename(root, "src/app/kept.h", f"src/app/{'k' * 249}.h"),
            (root / f"src/app/{'k' * 249}.h").write_text("as it was before\n"),
        ),
        "--upstream has written nothing",
    ),
    (
        # The name of the file written beside it is too long for a directory: the pinned file written before it is taken back.
        "a replaced file beside which no file can be written, after one was written beside a pinned file",
        lambda root: (rename(root, "src/app/kept.h", f"src/app/{'k' * 249}.h"), (root / f"src/app/{'k' * 249}.h").write_text("as it was before\n")),
        "--upstream has written nothing",
    ),
    (
        "a replaced file named under third_party/",
        lambda root: edit(listed(root), "  src/app/kept.h  ", "  third_party/deepstream/kept.h  "),
        "third_party/deepstream/kept.h is under third_party/",
    ),
    (
        "a pinned file the commit does not have, listed after one it has",
        lambda root: edit(listed(root), "  src/lib/second.c", "  src/lib/third.c"),
        "src/lib/third.c is not in ",
    ),
]

# What --installed must refuse, given the root and an installed SDK of the pinned version.
INSTALLED_CASES = [
    (
        "a replaced file that is not the SDK's",
        lambda root, sdk: (sdk / "sources/apps/app/kept.h").write_text(KEPT + "int more;\n"),
        "differs from the installed SDK: src/app/kept.h, which replaces src/apps/app/kept.h",
    ),
    (
        "a replaced file the SDK does not have",
        lambda root, sdk: (sdk / "sources/apps/app/kept.h").unlink(),
        "not in the installed SDK: src/apps/app/kept.h, which src/app/kept.h replaces",
    ),
    (
        "a replaced file whose upstream directory the check does not place in an SDK",
        lambda root, sdk: edit(listed(root), "  src/apps/app/kept.h", "  elsewhere/app/kept.h"),
        "elsewhere/app/kept.h is under no directory the check knows an installed SDK to keep, so src/app/kept.h is not compared",
    ),
]


def application(scratch, failures):
    """Files of the application held to the pinned commit where they stand: what each mode makes of them, and each refusal."""
    upstream, commit = checkout(scratch / "upstream")

    def pin(name, files=True):
        """A correct pin of the commit the checkout tags, with the application's files or without."""
        directory = make(scratch / name)
        root = hold(directory) if files else directory.parent.parent
        edit(directory / "MANIFEST", NO_COMMIT, f"commit {commit}")
        return directory, root

    def installed(root):
        """An installed SDK of the pinned version. Its copy of a base is not the tag's, which is nothing to the check."""
        sdk = root / "sdk"
        for name, text in (("version", "Version: 1\n"), ("includes/a.h", HEADER), ("sources/apps/app/kept.h", KEPT), ("sources/apps/app/built.c", "another base\n")):
            (sdk / name).parent.mkdir(parents=True, exist_ok=True)
            (sdk / name).write_text(text)
        return sdk

    # The tree alone, a checkout, and an installed SDK: a correct pin passes each, and each says the lines were read.
    directory, root = pin("held")
    for mode in (["--check"], ["--compare", str(upstream)], ["--installed", str(installed(root))]):
        code, output = run(directory, *mode)
        if code != 0 or READ not in output:
            failures.append(f"{mode[0]}: a correct pin that holds files of the application was rejected, or its lines not read:\n{output}")
    if "2 files compared with the SDK at" not in output:
        failures.append(f"--installed did not compare the pinned header and the replaced file, and nothing else:\n{output}")
    # An SDK of another version is reported and not compared, whatever it holds.
    (root / "sdk/version").write_text("Version: 2\n")
    (root / "sdk/sources/apps/app/kept.h").write_text("another release's\n")
    code, output = run(directory, "--installed", str(root / "sdk"))
    if code != 0 or "is 2 and the pin was tagged v1; not compared" not in output:
        failures.append(f"--installed compared the application's files with an SDK of another version:\n{output}")

    # A comment of lines goes on in a line that begins one after white space: the base is named there.
    directory, root = pin("held-indented")
    (root / "src/app/built.cpp").write_text(BUILT.replace("\n// src/apps/app/built.c", "\n  // src/apps/app/built.c"))
    code, output = run(directory, "--check")
    if code != 0 or READ not in output:
        failures.append(f"check, a rebuilt file whose second comment goes on in an indented line: refused:\n{output}")
    # The notice's paragraph is held by its words: with its lines broken otherwise it is the same paragraph to
    # the check, which has only the file to read. That it is the base's notice byte for byte, --compare holds.
    directory, root = pin("held-rewrapped")
    broken = " * you may not use this file except in compliance with the License.\n * You may obtain a copy of the License at\n"
    edit(root / "src/app/built.cpp", broken, " * you may not use this file except in compliance\n * with the License. You may obtain a copy of the License at\n")
    code, output = run(directory, "--check")
    if code != 0 or READ not in output:
        failures.append(f"check, a rebuilt file whose notice has its paragraph's lines broken otherwise: refused:\n{output}")
    code, output = run(directory, "--compare", str(upstream))
    if code == 0 or "src/app/built.cpp does not open with the notice src/apps/app/built.c has at the pinned commit, unchanged" not in output:
        failures.append(f"compare, a rebuilt file whose notice has its paragraph's lines broken otherwise: not held to its base's notice:\n{output}")
    # A file at the repository's root is named by a label of the root package.
    directory, root = pin("held-root")
    (root / "src/app/kept.h").rename(root / "kept.h")
    edit(listed(root), "  src/app/kept.h  ", "  kept.h  ")
    edit(given(root), '"//src/app:kept.h"', '"//:kept.h"')
    code, output = run(directory, "--check")
    if code != 0 or READ not in output:
        failures.append(f"check, a replaced file at the repository's root, named by a label of the root package: refused:\n{output}")
    # A tree a build makes of links to a checkout: every file in it is a link to the checkout's file of that
    # name, the manifest too, and the directories are its own. The check reads through them.
    directory, root = pin("held-forest-source")
    forest = scratch / "held-forest"
    for path in sorted(root.rglob("*")):
        if path.is_dir():
            (forest / path.relative_to(root)).mkdir(parents=True, exist_ok=True)
        else:
            (forest / path.relative_to(root)).parent.mkdir(parents=True, exist_ok=True)
            (forest / path.relative_to(root)).symlink_to(path)
    code, output = run(forest / "third_party/deepstream", "--check")
    if code != 0 or READ not in output:
        failures.append(f"check, a tree of links to a checkout, as a build makes one: refused:\n{output}")
    # Such a tree is read, and not written through: --upstream refuses it, with something to refresh, and the
    # checkout its links lead into is as it was.
    (root / "src/app/kept.h").write_text("as it was before\n")
    before = snapshot(root)
    code, output = run(forest / "third_party/deepstream", "--upstream", str(upstream))
    if code == 0 or "third_party/deepstream/MANIFEST is a link: --upstream writes files" not in output or snapshot(root) != before:
        failures.append(f"upstream, a tree of links to a checkout: not refused for its links, or the checkout was written:\n{output}")
    (root / "src/app/kept.h").write_text(KEPT)
    # In such a tree a file that is a link in the checkout itself is still refused.
    relink(root, "src/app/kept.h", root / "src/app/elsewhere.h")
    code, output = run(forest / "third_party/deepstream", "--check")
    if code == 0 or "src/app/kept.h is reached through a link, which leads to" not in output:
        failures.append(f"check, a tree of links to a checkout in which a replaced file is a link: accepted, or not for that:\n{output}")

    # The build's step reads past the lines: it is given the manifest and the patches, and none of those files.
    directory = make(scratch / "held-apply")
    with (directory / "MANIFEST").open("a") as manifest:
        manifest.write("\n" + "\n".join(HELD) + "\n")
    code, output = apply(directory)
    if code != 0:
        failures.append(f"--apply did not read past the application's lines:\n{output}")
    code, output = run(directory, "--verify", str(directory.parent.parent / "out"), "--copy", "src/lib=lib")
    if code != 0:
        failures.append(f"--verify did not read past the application's lines:\n{output}")

    # A file that is reached through a link is refused and not read: what the link leads to is not held to the
    # manifest, to the checkout or to an SDK. Each file is one problem, the link, in each of the three modes.
    directory, root = pin("held-unread")
    relink(root, "src/app/kept.h", root / "src/app/elsewhere.h")
    relink(root, "src/app/built.cpp", root / "src/app/elsewhere.cpp")
    (root / "src/app/elsewhere.h").write_text("not the commit's bytes, and no licence line\n")
    (root / "src/app/elsewhere.cpp").write_text("int no_notice;\n")
    for mode, against in (("--check", []), ("--compare", [str(upstream)]), ("--installed", [str(installed(root))])):
        code, output = run(directory, mode, *against)
        links = [f"src/app/{name} is reached through a link, which leads to" for name in ("kept.h", "built.cpp")]
        if code == 0 or any(link not in output for link in links) or "2 problems in" not in output:
            failures.append(f"{mode}, two files that are links to files with other text: not refused for the links alone:\n{output}")

    # A file that two lines name stops every mode that reads the manifest, the build's two among them, and nothing
    # is written. The second line is the first again, or builds the same file on the same base again, so that
    # nothing else is wrong with the pin.
    again = "src/app/kept.h is named twice"
    for mode in ("--check", "--compare", "--installed", "--upstream"):
        for line, message in ((HELD[0], again), (HELD[3], "src/app/built.cpp is named twice")):
            directory, root = pin(f"twice{mode}-{message.split('/')[2].split('.')[0]}")
            with listed(root).open("a") as manifest:
                manifest.write(line + "\n")
            if mode == "--upstream":
                # Something to refresh, so that a run that went on would be seen to have written.
                (directory / "LICENSE").write_text("as it was before\n")
            against = {"--check": [], "--installed": [str(installed(root))]}.get(mode, [str(upstream)])
            before = snapshot(root)
            code, output = run(directory, mode, *against)
            if code == 0 or message not in output:
                failures.append(f"{mode}, a file that two lines name: not refused with `{message}`:\n{output}")
            if snapshot(root) != before:
                failures.append(f"{mode}, a file that two lines name: wrote something before refusing")
    directory = make(scratch / "twice-apply")
    with (directory / "MANIFEST").open("a") as manifest:
        manifest.write("\n" + "\n".join(HELD + HELD[:1]) + "\n")
    code, output = apply(directory)
    if code == 0 or again not in output or (directory.parent.parent / "out").exists():
        failures.append(f"--apply, a file that two lines name: not refused with `{again}`, or copies were written:\n{output}")
    directory = make(scratch / "twice-verify")
    code, output = apply(directory)
    with (directory / "MANIFEST").open("a") as manifest:
        manifest.write("\n" + "\n".join(HELD + HELD[:1]) + "\n")
    code, output = run(directory, "--verify", str(directory.parent.parent / "out"), "--copy", "src/lib=lib")
    if code == 0 or again not in output:
        failures.append(f"--verify, a file that two lines name: not refused with `{again}`:\n{output}")

    # The pin is a commit, and the manifest names it by its full id. A name that a checkout can resolve to
    # another commit, as the tag's is, stops every mode that reads the manifest, and nothing is written.
    no_id = "`, which is not a commit's full id of forty hex digits"
    for mode in ("--check", "--compare", "--installed", "--upstream"):
        directory, root = pin(f"named{mode}")
        edit(listed(root), f"commit {commit}", "commit v1")
        (directory / "LICENSE").write_text("as it was before\n")
        against = {"--check": [], "--installed": [str(installed(root))]}.get(mode, [str(upstream)])
        before = snapshot(root)
        code, output = run(directory, mode, *against)
        if code == 0 or "`commit` is `v1" + no_id not in output or snapshot(root) != before:
            failures.append(f"{mode}, a manifest whose commit is a tag's name: not refused, or something was written:\n{output}")
    for name, value in (("cut short", commit[:12]), ("one digit short", commit[:39]), ("with a digit more", commit + "0"), ("in capitals", commit.upper()), ("with HEAD for it", "HEAD")):
        directory, root = pin(f"named-{name.replace(' ', '-')}")
        edit(listed(root), f"commit {commit}", f"commit {value}")
        code, output = run(directory, "--compare", str(upstream))
        # An id that has no letter is the same in capitals.
        if value != commit and (code == 0 or f"`commit` is `{value}" + no_id not in output):
            failures.append(f"--compare, a manifest whose commit is its id {name}: not refused:\n{output}")
    directory = make(scratch / "named-apply")
    edit(directory / "MANIFEST", NO_COMMIT, "commit v1")
    code, output = apply(directory)
    if code == 0 or "`commit` is `v1" + no_id not in output or (directory.parent.parent / "out").exists():
        failures.append(f"--apply, a manifest whose commit is a tag's name: not refused, or copies were written:\n{output}")
    directory = make(scratch / "named-verify")
    code, output = apply(directory)
    edit(directory / "MANIFEST", NO_COMMIT, "commit v1")
    code, output = run(directory, "--verify", str(directory.parent.parent / "out"), "--copy", "src/lib=lib")
    if code == 0 or "`commit` is `v1" + no_id not in output:
        failures.append(f"--verify, a manifest whose commit is a tag's name: not refused:\n{output}")

    # A pin that holds no file needs no list. One that has a list gives it to the tests, though it is empty, and
    # names no file in it.
    for name, more, message in (
        ("an empty list the filegroup takes", 'APPLICATION_FILES = []\n\nfilegroup(name = "pin", srcs = glob(["**"]) + APPLICATION_FILES)\n', None),
        ("an empty list the filegroup does not take", 'APPLICATION_FILES = []\n\nfilegroup(name = "pin", srcs = glob(["**"]))\n', "the `pin` filegroup does not add APPLICATION_FILES"),
        ("a list with a file, and no line", GIVEN, "BUILD.bazel gives the check src/app/kept.h, which no `replaces` or `rebuilt` line names"),
    ):
        directory = make(scratch / f"plain-{name.replace(' ', '-').replace(',', '')}")
        with (directory / "BUILD.bazel").open("a") as build:
            build.write(more)
        code, output = run(directory, "--check")
        if (code != 0) != bool(message) or (message or "4 files match") not in output:
            failures.append(f"check, a pin that holds no file of the application, with {name}: {'not refused' if message else 'refused'}:\n{output}")

    # --upstream: a replaced file is rewritten from the commit, a base's hash recorded, a rebuilt file left alone.
    directory, root = pin("held-upstream")
    correct = listed(root).read_text()
    for known in (digest(KEPT), digest(BASE), digest(SAMPLE), digest(HEADER)):
        edit(listed(root), known, "-")
    # The lines of a kind are written by local path, in whatever order they were.
    edit(listed(root), "src/app/also.cpp", "src/app/SWAP")
    edit(listed(root), "src/app/built.cpp", "src/app/also.cpp")
    edit(listed(root), "src/app/SWAP", "src/app/built.cpp")
    for name in ("src/app/also.cpp", "src/app/built.cpp"):
        (root / name).write_text(OURS["src/app/also.cpp" if name.endswith("built.cpp") else "src/app/built.cpp"])
    OURS_SWAPPED = {**OURS, "src/app/also.cpp": OURS["src/app/built.cpp"], "src/app/built.cpp": OURS["src/app/also.cpp"]}
    (root / "src/app/kept.h").write_text("as it was before\n")
    (root / "src/app/kept.h").chmod(0o640)
    (directory / "includes/a.h").write_text("as it was before\n")
    untouched = {name: (directory / name).stat() for name in ("src/lib/first.c", "LICENSE")}
    code, output = run(directory, "--upstream", str(upstream))
    if code != 0 or READ not in output:
        failures.append(f"--upstream did not refresh a pin that holds files of the application:\n{output}")
    if listed(root).read_text() != correct:
        failures.append(f"--upstream did not record the hashes the commit gives, or did not write the lines by local path:\n{listed(root).read_text()}")
    for name, text in {**OURS_SWAPPED, "third_party/deepstream/includes/a.h": HEADER}.items():
        if (root / name).read_text() != text:
            failures.append(f"--upstream left {name} as:\n{(root / name).read_text()}")
    # A file that already had the commit's bytes is the file it was: nothing was written over it.
    for name, was in untouched.items():
        now = (directory / name).stat()
        if (now.st_ino, now.st_mtime_ns) != (was.st_ino, was.st_mtime_ns):
            failures.append(f"--upstream wrote {name} again, which had the commit's bytes already")
    # A file it rewrote keeps the permissions it had, and nothing it wrote beside a file is left.
    if (root / "src/app/kept.h").stat().st_mode & 0o777 != 0o640:
        failures.append(f"--upstream gave the file it rewrote other permissions: {oct((root / 'src/app/kept.h').stat().st_mode & 0o777)}")
    left = sorted(path.relative_to(root).as_posix() for path in root.rglob(".*upstream-*"))
    if left:
        failures.append(f"--upstream left what it wrote beside its files: {left}")
    # What it leaves is held as --compare holds it: a rebuilt file whose first comment is not its base's fails.
    edit(root / "src/app/built.cpp", "2020-2026", "2020-2027")
    code, output = run(directory, "--upstream", str(upstream))
    if code == 0 or "src/app/built.cpp does not open with the notice src/apps/app/built.c has at the pinned commit, unchanged" not in output:
        failures.append(f"--upstream did not hold a rebuilt file's first comment to its base's:\n{output}")
    # A file of the application below a directory that is a link out of the repository: refused by the check,
    # and --upstream does not write through the link.
    directory, root = pin("held-led-out")
    (outside(root)).mkdir()
    (outside(root) / "victim.h").write_text("of someone else\n")
    (root / "src/linked").symlink_to(outside(root))
    with listed(root).open("a") as manifest:
        manifest.write("replaces -  src/linked/victim.h  src/apps/app/kept.h\n")
    edit(given(root), '    "//src/app:kept.h",\n', '    "//src/app:kept.h",\n    "//src/linked:victim.h",\n')
    before = snapshot(root)
    for mode, said in (("--check", "src/linked/victim.h is reached through a link, which leads to"), ("--upstream", "src/linked/victim.h is reached through /")):
        code, output = run(directory, mode, *([str(upstream)] if mode == "--upstream" else []))
        if code == 0 or said not in output:
            failures.append(f"{mode}, a file below a directory that is a link out of the repository: not refused with `{said}`:\n{output}")
    if (outside(root) / "victim.h").read_text() != "of someone else\n" or snapshot(root) != before:
        failures.append("--upstream wrote through a directory that is a link out of the repository, or wrote in the repository before refusing")

    # --upstream writes, and is held to more than the modes that read: nothing below the root on the way to a
    # file it holds may be a link, the manifest and the pinned files among them. In each tree here the modes
    # that read pass, because the manifest is reached as the files are, which is all their rule can tell. The
    # refresh is refused, though nothing differs, and refused again with something to refresh behind a link:
    # nothing is written, in the tree or where a link leads.
    def into_a_sub_tree(root, beyond):
        """The manifest and every file a line names are links into one sub-tree of the repository."""
        for name in ["third_party/deepstream/MANIFEST", *OURS]:
            (root / "other" / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).rename(root / "other" / name)
            (root / name).symlink_to(root / "other" / name)
        return root / "other/src/app/kept.h"

    def to_a_mirror(root, beyond):
        """third_party/, src/app/ and configs/ are links to a mirror outside the repository."""
        for name in ("third_party", "src/app", "configs"):
            (beyond / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).rename(beyond / name)
            (root / name).symlink_to(beyond / name)
        return beyond / "src/app/kept.h"

    def a_directory_of_the_pin(root, beyond):
        """A directory of the pin is a link out of the repository."""
        (root / "third_party/deepstream/includes").rename(beyond / "includes")
        (root / "third_party/deepstream/includes").symlink_to(beyond / "includes")
        return beyond / "includes/a.h"

    for name, lay_out, said in (
        ("the manifest and the application's files linked into a sub-tree of the repository", into_a_sub_tree, "third_party/deepstream/MANIFEST is a link: --upstream writes files"),
        ("the pin and the application's directories linked to a mirror outside the repository", to_a_mirror, "third_party/deepstream/MANIFEST is reached through /"),
        ("a directory of the pin linked out of the repository", a_directory_of_the_pin, "third_party/deepstream/includes/a.h is reached through /"),
    ):
        directory, root = pin(f"linked-{lay_out.__name__}")
        beyond = outside(root)
        beyond.mkdir()
        behind = lay_out(root, beyond)
        for mode in (["--check"], ["--compare", str(upstream)]):
            code, output = run(root / "third_party/deepstream", *mode, as_given=True)
            if code != 0 or READ not in output:
                failures.append(f"{mode[0]}, {name}: the modes that read cannot tell it from a build's tree, and pass it; this one did not:\n{output}")
        for what in ("nothing to refresh", "something to refresh behind a link"):
            before = snapshot(root), snapshot(beyond)
            code, output = run(root / "third_party/deepstream", "--upstream", str(upstream), as_given=True)
            if code == 0 or said not in output or "has written nothing" not in output:
                failures.append(f"--upstream, {name}, with {what}: not refused with `{said}`:\n{output}")
            if (snapshot(root), snapshot(beyond)) != before:
                failures.append(f"--upstream, {name}, with {what}: wrote something, in the tree or where a link leads")
            behind.write_text("as it was before\n")

    # A file that is a link to itself has no file at its end. Each mode says so of the file, and none ends in a
    # traceback, whatever the Python.
    directory, root = pin("held-loop")
    (root / "src/app/kept.h").unlink()
    (root / "src/app/kept.h").symlink_to("kept.h")
    itself = "src/app/kept.h is reached through a link, which leads back to itself"
    for mode, against, said in (
        ("--check", [], itself),
        ("--compare", [str(upstream)], itself),
        ("--installed", [str(installed(root))], itself),
        ("--upstream", [str(upstream)], "src/app/kept.h is a link: --upstream writes files"),
    ):
        code, output = run(directory, mode, *against)
        if code == 0 or said not in output or "Traceback" in output:
            failures.append(f"{mode}, a replaced file that is a link to itself: not refused with `{said}`, or with a traceback:\n{output}")
    # The same where a directory above the file is the link.
    directory, root = pin("held-loop-above")
    shutil.rmtree(root / "configs")
    (root / "configs").symlink_to("configs")
    code, output = run(directory, "--check")
    if code == 0 or "configs/app.yaml is reached through a link, which leads back to itself" not in output or "Traceback" in output:
        failures.append(f"--check, a rebuilt file below a directory that is a link to itself: not refused for that, or with a traceback:\n{output}")

    # The repository is where the manifest's own path leads, and not where the path given leads by its name. Here
    # third_party/ is a link to a mirror that has the pin, and the application's files stand beside the link: they
    # are not the files of the root the manifest is in, and the check refuses each.
    directory, root = pin("held-beside-a-linked-pin")
    outside(root).mkdir()
    (root / "third_party").rename(outside(root) / "third_party")
    (root / "third_party").symlink_to(outside(root) / "third_party")
    code, output = run(root / "third_party/deepstream", "--check", as_given=True)
    if code == 0 or any(f"{name} is reached through a link, which leads to {(root / name).resolve()}" not in output for name in OURS):
        failures.append(f"--check, a pin reached through a linked directory, with the application's files beside the link: not refused for each file:\n{output}")
    # A file the manifest gains in a directory the pin does not have yet: --upstream makes the directory for it.
    directory, root = pin("upstream-new-directory")
    edit(listed(root), f"{digest(SECOND)}  src/lib/second.c", f"{digest(SECOND)}  src/lib/second.c\n-  src/apps/app/built.c")
    code, output = run(directory, "--upstream", str(upstream))
    made = directory / "src/apps/app/built.c"
    if code != 0 or not made.is_file() or made.read_text() != BASE or f"{digest(BASE)}  src/apps/app/built.c" not in listed(root).read_text():
        failures.append(f"--upstream, a pinned file in a directory the pin does not have yet: not written, or not recorded:\n{output}")
    # What --upstream cannot promise: a rename that fails after another succeeded is not undone. The script
    # stops there: the first file is in place, the others are as they were, nothing it wrote beside them is
    # left, and it says which file could not be put in place and how many were.
    script, rename = script_module(), os.replace
    renames = scratch / "renames"
    renames.mkdir()
    targets = [(renames / name, f"new {name}\n".encode()) for name in ("a", "b", "c")]
    for file, _ in targets:
        file.write_text("as it was before\n")
    renamed = []

    def second_fails(source, target):
        renamed.append(pathlib.Path(target).name)
        if len(renamed) == 2:
            raise OSError(errno.EIO, "made to fail")
        rename(source, target)

    os.replace, said = second_fails, None
    try:
        script.write_all(targets)
    except SystemExit as stopped:
        said = str(stopped)
    finally:
        os.replace = rename
    state = [file.read_text() for file, _ in targets]
    left = sorted(entry.name for entry in renames.iterdir() if entry.name not in ("a", "b", "c"))
    wanted = ["new a\n", "as it was before\n", "as it was before\n"]
    if said is None or f"{renames / 'b'} could not be put in place" not in said or "1 of 3 files were" not in said or state != wanted or left or renamed != ["a", "b"]:
        failures.append(f"a rename that fails after one succeeded: the script did not stop there, say how many files were in place and leave the rest as it was: {said}; {state}; {left}; {renamed}")
    # A directory that loses its write bit after the script looked at it: the second rename fails there, and so
    # does the removal of what was written beside the two files not in place. The script still ends in its
    # message and not in a traceback: how many files are in place, and each file it could not remove, by name.
    lost = scratch / "lost"
    lost.mkdir()
    targets = [(lost / name, f"new {name}\n".encode()) for name in ("a", "b", "c")]
    for file, _ in targets:
        file.write_text("as it was before\n")
    renamed = []

    def directory_lost(source, target):
        renamed.append(pathlib.Path(target).name)
        if len(renamed) == 2:
            lost.chmod(0o555)
        rename(source, target)

    os.replace, said = directory_lost, "did not stop"
    try:
        script.write_all(targets)
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        os.replace = rename
        lost.chmod(0o755)
    beside = [str(lost / f".{name}.upstream-{os.getpid()}") for name in ("b", "c")]
    state = [file.read_text() for file, _ in targets]
    left = sorted(str(entry) for entry in lost.iterdir() if entry.name not in ("a", "b", "c"))
    told = [f"{lost / 'b'} could not be put in place", "1 of 3 files were", "It could not remove 2 of the files it wrote beside its targets", *(f"{name} (Permission denied)" for name in beside)]
    if any(part not in said for part in told) or state != wanted or left != beside:
        failures.append(f"a rename that fails in a directory that lost its write bit: the script did not say how many files were in place and name what it could not remove: {said}; {state}; {left}")
    # The same while the files are still being written beside their targets: no file is in place, and what could
    # not be taken back is named.
    early = scratch / "early"
    early.mkdir()
    targets = [(early / name, f"new {name}\n".encode()) for name in ("a", "b")]
    for file, _ in targets:
        file.write_text("as it was before\n")
    written = []

    def directory_lost_early(name, mode="r", *more, **how):
        if "r" not in mode:
            written.append(name)
            if len(written) == 2:
                early.chmod(0o555)
        return open(name, mode, *more, **how)

    script.open, said = directory_lost_early, "did not stop"
    try:
        script.write_all(targets)
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        del script.open
        early.chmod(0o755)
    beside = [str(early / f".a.upstream-{os.getpid()}")]
    state = [file.read_text() for file, _ in targets]
    left = sorted(str(entry) for entry in early.iterdir() if entry.name not in ("a", "b"))
    told = [f"cannot write beside {early / 'b'}", "--upstream has put no file in place", "It could not remove 1 of the files it wrote beside its targets", f"{beside[0]} (Permission denied)"]
    if any(part not in said for part in told) or state != ["as it was before\n"] * 2 or left != beside:
        failures.append(f"a directory that lost its write bit while files were written beside their targets: the script did not say that no file is in place and name what it could not remove: {said}; {state}; {left}")
    # A directory the script made and leaves behind is named too, with what it still holds. Here a new file goes
    # two new directories down, and the inner one loses its write bit before the rename: the file written beside
    # the target cannot be removed, so its directory stays and holds it, and the directory above holds that one.
    deep = scratch / "deep"
    deep.mkdir()
    (deep / "old").write_text("as it was before\n")
    new = deep / "made/inner/new"

    def inner_lost(source, target):
        new.parent.chmod(0o555)
        rename(source, target)

    os.replace, said = inner_lost, "did not stop"
    try:
        script.write_all([(new, b"new\n"), (deep / "old", b"new old\n")])
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        os.replace = rename
        new.parent.chmod(0o755)
    beside = new.with_name(f".new.upstream-{os.getpid()}")
    left = sorted(path.relative_to(deep).as_posix() for path in deep.rglob("*"))
    told = [
        f"{new} could not be put in place",
        "0 of 2 files were",
        f"It could not remove 1 of the files it wrote beside its targets, which are still there: {beside} (Permission denied).",
        f"Directories it made are still there: {new.parent} (which holds {beside.name}), {new.parent.parent} (which holds inner).",
    ]
    if any(part not in said for part in told) or left != ["made", "made/inner", f"made/inner/{beside.name}", "old"] or (deep / "old").read_text() != "as it was before\n":
        failures.append(f"a rename that fails in a directory the script made: the script did not name the file it could not remove and both directories it made, each with what it holds: {said}; {left}")
    # A directory it made that holds nothing and cannot be removed, because the directory above lost its write
    # bit: named, with why. The file written beside the target is gone, so no file is named.
    above = scratch / "above"
    above.mkdir()
    new = above / "made/new"

    def above_lost(source, target):
        above.chmod(0o555)
        raise OSError(errno.EIO, "made to fail")

    os.replace, said = above_lost, "did not stop"
    try:
        script.write_all([(new, b"new\n")])
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        os.replace = rename
        above.chmod(0o755)
    left = sorted(path.relative_to(above).as_posix() for path in above.rglob("*"))
    told = [f"{new} could not be put in place", "0 of 1 files were", f"Directories it made are still there: {new.parent} (Permission denied)."]
    if any(part not in said for part in told) or "It could not remove" in said or left != ["made"]:
        failures.append(f"a rename that fails where the directory the script made cannot be removed: the script did not name the directory, with why it stays, and no file: {said}; {left}")
    # A directory it made that holds a file put in place stays, and is named with that file: the second rename fails.
    placed = scratch / "placed"
    placed.mkdir()
    (placed / "old").write_text("as it was before\n")
    new = placed / "made/new"
    renamed = []

    def second_fails_again(source, target):
        renamed.append(pathlib.Path(target).name)
        if len(renamed) == 2:
            raise OSError(errno.EIO, "made to fail")
        rename(source, target)

    os.replace, said = second_fails_again, "did not stop"
    try:
        script.write_all([(new, b"new\n"), (placed / "old", b"new old\n")])
    except SystemExit as stopped:
        said = str(stopped)
    finally:
        os.replace = rename
    left = sorted(path.relative_to(placed).as_posix() for path in placed.rglob("*"))
    told = [f"{placed / 'old'} could not be put in place", "1 of 2 files were", f"Directories it made are still there: {new.parent} (which holds new)."]
    if any(part not in said for part in told) or "It could not remove" in said or left != ["made", "made/new", "old"] or new.read_text() != "new\n":
        failures.append(f"a rename that fails after a file was put in place in a directory the script made: the script did not name the directory with the file it holds: {said}; {left}")
    # A directory it made that holds two files put in place is named with both, in the order of their names: the
    # third rename fails. A file system lists a directory in an order of its own, which is the order of the names
    # on one and not on another, so the listing is made to give the last name first here.
    pair = scratch / "pair"
    pair.mkdir()
    (pair / "old").write_text("as it was before\n")
    renamed, listing = [], os.scandir

    def third_fails(source, target):
        renamed.append(pathlib.Path(target).name)
        if len(renamed) == 3:
            raise OSError(errno.EIO, "made to fail")
        rename(source, target)

    class LastNameFirst:
        """What os.scandir gives of a directory, last name first."""

        def __init__(self, where):
            with listing(where) as entries:
                self.entries = sorted(entries, key=lambda entry: entry.name, reverse=True)

        def __iter__(self):
            return iter(self.entries)

        def __enter__(self):
            return self

        def __exit__(self, *_):
            return False

    os.replace, os.scandir, said = third_fails, LastNameFirst, "did not stop"
    try:
        script.write_all([(pair / "made/one", b"one\n"), (pair / "made/two", b"two\n"), (pair / "old", b"new old\n")])
    except SystemExit as stopped:
        said = str(stopped)
    finally:
        os.replace, os.scandir = rename, listing
    left = sorted(path.relative_to(pair).as_posix() for path in pair.rglob("*"))
    told = [f"{pair / 'old'} could not be put in place", "2 of 3 files were", f"Directories it made are still there: {pair / 'made'} (which holds one, two)."]
    if any(part not in said for part in told) or "It could not remove" in said or left != ["made", "made/one", "made/two", "old"]:
        failures.append(f"a rename that fails after two files were put in place in a directory the script made: the script did not name the directory with both files it holds: {said}; {left}")
    # A directory it made that is gone when it comes to remove it is not there to name. Here another hand takes
    # the directory away, with the file written in it, before the rename fails: nothing is left, and nothing is
    # said to be.
    away = scratch / "away"
    away.mkdir()
    new = away / "made/new"

    def taken_away(source, target):
        shutil.rmtree(new.parent)
        raise OSError(errno.EIO, "made to fail")

    os.replace, said = taken_away, "did not stop"
    try:
        script.write_all([(new, b"new\n")])
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        os.replace = rename
    if f"{new} could not be put in place" not in said or "0 of 1 files were" not in said or "still there" in said or "It could not remove" in said or list(away.iterdir()):
        failures.append(f"a rename that fails where the directory the script made is gone already: the script named a directory that is not there: {said}; {list(away.iterdir())}")
    # A directory that is gone does not end the taking back: what the script made beside it or above it is still
    # removed, or named. Here two files go into two new directories. The first is put in place, and another hand
    # takes the second directory away before its rename fails: the first directory stays, with its file, and is
    # named, and the one that is gone is not.
    apart = scratch / "apart"
    apart.mkdir()
    renamed = []

    def second_taken_away(source, target):
        renamed.append(pathlib.Path(target).name)
        if len(renamed) == 2:
            shutil.rmtree(apart / "gone")
            raise OSError(errno.EIO, "made to fail")
        rename(source, target)

    os.replace, said = second_taken_away, "did not stop"
    try:
        script.write_all([(apart / "kept/one", b"one\n"), (apart / "gone/two", b"two\n")])
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        os.replace = rename
    left = sorted(path.relative_to(apart).as_posix() for path in apart.rglob("*"))
    told = [f"{apart / 'gone/two'} could not be put in place", "1 of 2 files were", f"Directories it made are still there: {apart / 'kept'} (which holds one)."]
    if any(part not in said for part in told) or "It could not remove" in said or f"{apart / 'gone'} (" in said or left != ["kept", "kept/one"]:
        failures.append(f"a rename that fails where one directory the script made is gone and the one beside it holds a file: the script did not name the one that is there, and it alone: {said}; {left}")
    # And a new file two new directories down, where another hand takes the inner directory away before the rename
    # fails: the outer one holds nothing then and is removed, so nothing is left and nothing is named.
    below = scratch / "below"
    below.mkdir()
    new = below / "made/deep/new"

    def inner_taken_away(source, target):
        shutil.rmtree(new.parent)
        raise OSError(errno.EIO, "made to fail")

    os.replace, said = inner_taken_away, "did not stop"
    try:
        script.write_all([(new, b"new\n")])
    except SystemExit as stopped:
        said = str(stopped)
    except OSError as error:
        said = f"ended in {error!r}, and no message"
    finally:
        os.replace = rename
    if f"{new} could not be put in place" not in said or "0 of 1 files were" not in said or "still there" in said or "It could not remove" in said or list(below.iterdir()):
        failures.append(f"a rename that fails where the inner of two directories the script made is gone: the outer one was not removed, or something was named: {said}; {list(below.iterdir())}")
    # Where a directory it made is removed again, nothing is said of it: the file written in it could not be opened.
    gone = scratch / "gone"
    gone.mkdir()
    new = gone / "made/new"

    def cannot_open(name, mode="r", *more, **how):
        if "r" not in mode:
            raise OSError(errno.EIO, "made to fail")
        return open(name, mode, *more, **how)

    script.open, said = cannot_open, "did not stop"
    try:
        script.write_all([(new, b"new\n")])
    except SystemExit as stopped:
        said = str(stopped)
    finally:
        del script.open
    if f"cannot write beside {new}" not in said or "--upstream has written nothing" not in said or "still there" in said or list(gone.iterdir()):
        failures.append(f"a file that cannot be written in a directory the script made: the directory was not removed again, or something was said to be left: {said}; {list(gone.iterdir())}")
    # What is written beside a target is made new. A file of that name that is there already is someone else's:
    # it stops the script, and stays as it was.
    taken = scratch / "taken"
    taken.mkdir()
    (taken / "a").write_text("as it was before\n")
    there = taken / f".a.upstream-{os.getpid()}"
    there.write_text("of someone else\n")
    said = None
    try:
        script.write_all([(taken / "a", b"new a\n")])
    except SystemExit as stopped:
        said = str(stopped)
    if said is None or f"cannot write beside {taken / 'a'}" not in said or "--upstream has written nothing" not in said or there.read_text() != "of someone else\n" or (taken / "a").read_text() != "as it was before\n":
        failures.append(f"a file where the script writes beside its target: not refused, or written over, or removed: {said}")
    # A licence whose paragraph the script has not been told is refused for a rebuilt file, and not passed.
    said = script.notice_problems("src/app/built.cpp", BUILT.replace("Apache-2.0", "MIT").encode(), "src/apps/app/built.c", "MIT")
    if said != ["src/app/built.cpp is built on src/apps/app/built.c, and the check does not know the paragraph that a notice under MIT carries"]:
        failures.append(f"a rebuilt file under a licence whose paragraph the check does not know: {said}")
    # The manifest is put in place last, after the pinned files and the application's: until every file is in
    # place the manifest is the old one, and --check says which files differ from it.
    directory, root = pin("held-order")
    edit(listed(root), digest(KEPT), "-")
    (root / "src/app/kept.h").write_text("as it was before\n")
    (directory / "includes/a.h").write_text("as it was before\n")
    renamed = []

    def recorded(source, target):
        renamed.append(pathlib.Path(target).name)
        rename(source, target)

    os.replace, arguments, ended = recorded, sys.argv, 0
    sys.argv = [str(SCRIPT), "--directory", str(directory.resolve()), "--upstream", str(upstream)]
    try:
        with contextlib.redirect_stdout(io.StringIO()) as said, contextlib.redirect_stderr(said):
            script.main()
    except SystemExit as stopped:
        ended = stopped.code
    finally:
        os.replace, sys.argv = rename, arguments
    if ended or renamed != ["a.h", "kept.h", "MANIFEST"]:
        failures.append(f"--upstream did not put the pinned file, the application's file and then the manifest in place, the manifest last: {renamed}; {ended}; {said.getvalue()}")
    # A manifest without such lines is written as it always was.
    directory, root = pin("plain-upstream", files=False)
    before = listed(root).read_text()
    code, output = run(directory, "--upstream", str(upstream))
    if code != 0 or listed(root).read_text() != before or "of the application" in output:
        failures.append(f"--upstream rewrote a manifest that holds no file of the application, or spoke of one:\n{output}\n{listed(root).read_text()}")

    for index, (name, breakage, message) in enumerate(HELD_CASES):
        directory = make(scratch / f"held-{index}")
        breakage(directory)
        code, output = run(directory, "--check")
        if code == 0:
            failures.append(f"check, {name}: accepted")
        elif message not in output:
            failures.append(f"check, {name}: failed without saying `{message}`:\n{output}")
    for index, (name, breakage, message) in enumerate(COMPARE_CASES):
        directory, root = pin(f"compare-{index}")
        breakage(root, upstream)
        code, output = run(directory, "--compare", str(upstream))
        if code == 0:
            failures.append(f"compare, {name}: accepted")
        elif message not in output:
            failures.append(f"compare, {name}: failed without saying `{message}`:\n{output}")
    # The pin is the commit, and a tag can be moved, as upstream moved the one this pin was made at. A checkout
    # whose tag names a later commit, in which every file has another text, is held to the commit all the same,
    # and so is a checkout without the tag: the comparison passes, and a refresh writes the commit's bytes.
    moved, _ = checkout(scratch / "moved")
    git(moved, "tag", "--force", "v1", "HEAD")
    untagged, _ = checkout(scratch / "untagged")
    git(untagged, "tag", "--delete", "v1")
    for name, other in (("whose tag was moved to a later commit", moved), ("that does not have the tag", untagged)):
        directory, root = pin(f"commit-compare-{other.name}")
        code, output = run(directory, "--compare", str(other))
        if code != 0 or READ not in output:
            failures.append(f"--compare, a checkout {name}: not held to the commit:\n{output}")
        directory, root = pin(f"commit-upstream-{other.name}")
        correct = listed(root).read_text()
        edit(listed(root), digest(KEPT), "-")
        (root / "src/app/kept.h").write_text("as it was before\n")
        (directory / "includes/a.h").write_text("as it was before\n")
        code, output = run(directory, "--upstream", str(other))
        written = ((root / "src/app/kept.h").read_text(), (directory / "includes/a.h").read_text(), listed(root).read_text())
        if code != 0 or written != (KEPT, HEADER, correct):
            failures.append(f"--upstream, a checkout {name}: did not refresh the pin from the commit:\n{output}")
    # A checkout is named by the top of its work tree: git reads a path from where it is started, so a directory
    # under the top is refused, and so is one that is no checkout.
    directory, root = pin("checkout-named")
    # Where git gives no top at all, the script says the command and git's own words, and no cause of its own.
    below, none = f"{upstream / 'src'} is not the top of a checkout's work tree: that is {upstream}", f"Git does not say that {root / 'src'} is the top of a checkout's work tree: `git "
    for name, where, wanted in (("a directory under its top", upstream / "src", below), ("a directory that is no checkout", root / "src", none)):
        for mode in ("--compare", "--upstream"):
            code, output = run(directory, mode, str(where))
            if code == 0 or wanted not in output or (wanted is none and "rev-parse --show-toplevel` ended with status 128: fatal: not a git repository" not in output):
                failures.append(f"{mode}, a checkout named by {name}: not refused, or not in these words:\n{output}")
    # A checkout's replace refs are not followed: the commit's own objects are read. In this checkout the
    # replaced file's object has another put in its place, and the pin is the commit's all the same.
    replaced, _ = checkout(scratch / "replaced")
    (scratch / "other-bytes").write_text("put in its place\n")
    git(replaced, "replace", git(replaced, "rev-parse", f"{commit}:src/apps/app/kept.h").strip(), git(replaced, "hash-object", "-w", str(scratch / "other-bytes")).strip())
    if "put in its place" not in git(replaced, "show", f"{commit}:src/apps/app/kept.h"):
        failures.append("the test's own checkout does not show the object put in the place of another")
    code, output = run(directory, "--compare", str(replaced))
    if code != 0 or READ not in output:
        failures.append(f"--compare, a checkout with a replace ref on a file of the commit: the ref was followed:\n{output}")
    # The checkout read is the one named, whatever the environment tells git of another repository.
    another = scratch / "another-repository"
    another.mkdir()
    git(another, "init", "--quiet")
    code, output = run(directory, "--compare", str(upstream), environment={"GIT_DIR": str(another / ".git")})
    if code != 0 or READ not in output:
        failures.append(f"--compare, with GIT_DIR naming another repository: the checkout named was not the one read:\n{output}")
    # What the script hands to git: none of the variables that name another repository to it, each tried by
    # itself, and a grafts file that is none. A git that stands first on the PATH writes down what it was given.
    fake, seen = fake_git(scratch / "fake-git"), scratch / "fake-git.given"
    for name in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES", "GIT_COMMON_DIR", "GIT_NAMESPACE"):
        seen.unlink(missing_ok=True)
        code, output = run(directory, "--compare", str(upstream), environment={**fake, "FAKE_GIT_GIVEN": str(seen), name: str(another / ".git")})
        handed = [line.split() for line in seen.read_text().splitlines()] if seen.exists() else []
        if code != 0 or READ not in output or not handed or any(word.startswith(f"{name}=") for line in handed for word in line) or any(f"GIT_GRAFT_FILE={os.devnull}" not in line for line in handed):
            failures.append(f"--compare, with {name} naming another repository: the variable was handed to git, or a grafts file was not ruled out, or the checkout named was not the one read:\n{output}\n{handed}")
    # Every git command the pin's reader runs, made to fail one at a time by that git: the script stops, names
    # the command, its status and git's own words, gives no cause of its own for it, and writes nothing. A
    # listing that fails is not a path the commit lacks, and a check that fails is not a commit that is missing.
    asked, commands = scratch / "fake-git.asked", ("rev-parse --show-toplevel", "cat-file -e", "ls-tree -z", "cat-file blob")
    code, output = run(directory, "--compare", str(upstream), environment={**fake, "FAKE_GIT_ASKED": str(asked)})
    unknown = sorted({line for line in asked.read_text().splitlines() if not any(command in line for command in commands)}) if asked.exists() else ["nothing was asked of git"]
    if code != 0 or unknown:
        failures.append(f"--compare through a git that writes down what it is asked: it failed, or the script runs a git command this test does not make fail: {unknown}\n{output}")
    for command in commands:
        for mode in ("--compare", "--upstream"):
            holds, root = pin(f"git-fails-{command.split()[-1].strip('-')}{mode}")
            if mode == "--upstream":
                # A refresh with something to write: a hash it has to record.
                edit(listed(root), digest(KEPT), "-")
            before = snapshot(root)
            code, output = run(holds, mode, str(upstream), environment={**fake, "FAKE_GIT_FAIL": command})
            if code != 1 or f" {command}" not in output or "` ended with status 3: made to fail" not in output or "Traceback" in output or snapshot(root) != before:
                failures.append(f"{mode}, with `git {command}` made to fail: the script did not stop with the command, its status and git's words, or it wrote something:\n{output}")
            if "fetch origin" in output and "If the checkout lacks the commit" not in output:
                failures.append(f"{mode}, with `git {command}` made to fail: the script says that the commit is missing, which git did not say:\n{output}")
    # A git that cannot be started, because the PATH has none or because the one it has cannot be run, a file
    # without its execute bit: the script stops with one line, the whole command it could not start and why, with
    # no traceback, and writes nothing.
    nowhere, barred = scratch / "no-git-here", scratch / "git-not-to-run"
    nowhere.mkdir()
    barred.mkdir()
    (barred / "git").write_text("#!/bin/sh\nexit 0\n")
    (barred / "git").chmod(0o644)
    for name, where, why in (("no git on the PATH", nowhere, "No such file or directory"), ("a git on the PATH that cannot be run", barred, "Permission denied")):
        for mode in ("--compare", "--upstream"):
            holds, root = pin(f"{where.name}{mode}")
            if mode == "--upstream":
                edit(listed(root), digest(KEPT), "-")
            before = snapshot(root)
            code, output = run(holds, mode, str(upstream), environment={"PATH": str(where)})
            wanted = f"`git --no-replace-objects -C {upstream} rev-parse --show-toplevel` could not be started: {why}. A checkout is read through git, which has to be on PATH"
            if code != 1 or output.strip() != wanted or snapshot(root) != before:
                failures.append(f"{mode}, with {name}: the script did not stop with the one line `{wanted}`, or it wrote something:\n{output}")
    # A git command that fails stops the script and is named: its failure is not read as an empty file. In this
    # checkout the replaced file's object cannot be read, and a refresh that needs it writes nothing.
    broken, _ = checkout(scratch / "broken")
    stored = git(broken, "rev-parse", f"{commit}:src/apps/app/kept.h").strip()
    stored = broken / ".git/objects" / stored[:2] / stored[2:]
    stored.chmod(0o644)
    stored.write_bytes(b"not an object\n")
    directory, root = pin("git-fails")
    edit(listed(root), digest(KEPT), "-")
    (root / "src/app/kept.h").write_text("as it was before\n")
    before = snapshot(root)
    code, output = run(directory, "--upstream", str(broken))
    if code == 0 or "cat-file blob" not in output or "ended with status" not in output or "Traceback" in output or snapshot(root) != before:
        failures.append(f"--upstream, a checkout in which git cannot read a file's object: not stopped with the command named, or something was written:\n{output}")
    for index, (name, breakage, message) in enumerate(UPSTREAM_CASES):
        directory, root = pin(f"upstream-{index}")
        (directory / "LICENSE").write_text("as it was before\n")
        breakage(root)
        before = snapshot(root)
        code, output = run(directory, "--upstream", str(upstream))
        if code == 0 or message not in output:
            failures.append(f"upstream, {name}: not refused with `{message}`:\n{output}")
        if snapshot(root) != before:
            failures.append(f"upstream, {name}: wrote something before refusing")
        # What a case made unwritable is given back, so that the scratch directory can be removed.
        for path in root.rglob("*"):
            if not path.is_symlink():
                path.chmod(0o755 if path.is_dir() else 0o644)
    for index, (name, breakage, message) in enumerate(INSTALLED_CASES):
        directory, root = pin(f"installed-{index}")
        sdk = installed(root)
        breakage(root, sdk)
        code, output = run(directory, "--installed", str(sdk))
        if code == 0:
            failures.append(f"installed, {name}: accepted")
        elif message not in output:
            failures.append(f"installed, {name}: failed without saying `{message}`:\n{output}")


def main():
    failures = []
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        code, output = run(make(scratch / "clean"), "--check")
        if code != 0:
            failures.append(f"a correct pin was rejected:\n{output}")
        applies(scratch, failures)
        merged(scratch, failures)
        text_that_reads_like_a_header(scratch, failures)
        refused(scratch, failures)
        elsewhere(scratch, failures)
        application(scratch, failures)
        # A pin whose build file loads a shared file, with an SDK build file beside it, passes too.
        directory = make(scratch / "shared")
        share(directory)
        code, output = run(directory, "--check")
        if code != 0 or "3 definitions and 2 patches" not in output:
            failures.append(f"a correct pin with a shared file was rejected, or not read:\n{output}")
        # Both build files load the C++ rules they call, as Bazel 9 requires, and the pin still passes.
        directory = make(scratch / "rules")
        root = share(directory)
        edit(directory / "BUILD.bazel", "\nHEADER_DEFINITIONS", '\nload("@rules_cc//cc:defs.bzl", "cc_binary", "cc_library")\n\nHEADER_DEFINITIONS')
        edit(root / "buildfiles/third_party/deepstream.BUILD", "\npatched(name", '\nload("@rules_cc//cc:defs.bzl", "cc_library")\n\npatched(name')
        code, output = run(directory, "--check")
        if code != 0 or "3 definitions and 2 patches" not in output:
            failures.append(f"a correct pin whose build files load the C++ rules was rejected, or not read:\n{output}")
        for index, (name, breakage, message) in enumerate(SHARED_CASES):
            directory = make(scratch / f"shared-{index}")
            breakage(directory)
            code, output = run(directory, "--check")
            if code == 0:
                failures.append(f"check, {name}: accepted")
            elif message not in output:
                failures.append(f"check, {name}: failed without saying `{message}`:\n{output}")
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
    # Each failure begins a line with `FAILED: ` and the case's own words; what a script said for it follows.
    for failure in failures:
        print(f"FAILED: {failure}", file=sys.stderr)
    if failures:
        sys.exit(1)
    print(
        f"a correct pin passes the check, applies and verifies; {len(CHECK_CASES)} broken ones fail the check, "
        f"{len(APPLY_CASES)} fail to apply and {len(VERIFY_CASES)} sets of copies fail to verify, each with its own message; "
        f"{len(REFUSED)} ways of writing outside the output or over something are refused, and no refusal leaves a copy behind; "
        f"a pin with a shared file and an SDK build file passes and {len(SHARED_CASES)} broken ones fail; "
        f"single files read from an installed SDK apply and verify, and {len(ELSEWHERE_REFUSED)} such requests are refused; "
        f"a pin that holds files of the application passes the check, a checkout and an installed SDK, and is refreshed from the "
        f"checkout: {len(HELD_CASES) + 2} broken ones fail the check, {len(COMPARE_CASES) + 1} the comparison with a checkout and "
        f"{len(INSTALLED_CASES)} the one with an SDK, and {len(UPSTREAM_CASES) + 1} are not refreshed and nothing is written; a file that "
        "two lines name stops each of the six modes; a tree of links to a checkout passes the check, and a link in the checkout does not; "
        "the manifest is put in place last, and a rename that fails stops the refresh where it is and names what it could not remove; "
        "a checkout is held to the commit, whatever its tag names, is named by its top and is read without its replace refs; a commit "
        "that is not a full id stops each of the six modes; a refresh is refused where a link is on the way to a file it holds, and "
        "the modes that read pass a tree that is laid out as a build's is"
    )


if __name__ == "__main__":
    main()
