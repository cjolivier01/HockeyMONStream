#!/usr/bin/env python3
"""Copy the pinned DeepStream sources into third_party/deepstream, check them, or patch copies of them.

third_party/deepstream holds files of NVIDIA's DeepStream repository at one
commit, unmodified, for the AMD build. Its MANIFEST names the repository, the
commit and every file with its SHA-256, and what the build changes on copies
of them: each compile definition, each patch with its hash and what it applies
to, and the notice a changed copy carries.

    scripts/sync_deepstream_sources.py --check
    scripts/sync_deepstream_sources.py --upstream ~/src/DeepStream
    scripts/sync_deepstream_sources.py --compare ~/src/DeepStream
    scripts/sync_deepstream_sources.py --installed /opt/nvidia/deepstream/deepstream
    scripts/sync_deepstream_sources.py --apply OUT --copy src/utils/nvstreammux=backend
    scripts/sync_deepstream_sources.py --verify BUILT --copy src/utils/nvstreammux=backend

--check compares the tree with the manifest and needs nothing else. It also
reads the directory's BUILD.bazel, the .bzl file that loads, and the installed
SDK's build file, buildfiles/third_party/deepstream.BUILD, which is the NVIDIA
build's side: the definition lists in them and the patches they name must be
the ones the manifest lists, no more and no fewer. It cannot see what a rule's
command does; --verify covers that. With
--upstream, every file the manifest lists is read from that checkout at the
pinned commit and written here, and the manifest's hashes are rewritten.
--compare reads the same files from a checkout and writes nothing: it fails
if the tree differs from the pinned commit. --installed does the same against
an installed SDK of the pinned version, whose `sources` directory is the same
text under other paths; an SDK of another version is reported and not compared.

The pin is the commit, and the manifest names it by its full id: every mode
refuses a manifest whose `commit` is anything else, since a checkout would
read whatever a tag or a branch of that name points to. The manifest's `tag`
is the tag that named the commit in the checkout the pin was made from, and
it gives the release whose installed SDK --installed compares with. A tag
can be moved, and upstream has moved this one. So a checkout is held to the
commit alone: where its tag of that name points is not looked at, nor
whether it has one, and a checkout that does not have the commit is refused.
`git fetch origin <commit>` brings the commit into a checkout that lacks it.
A checkout is named by the top of its work tree. It is read with its replace
refs and any grafts file left out, and a git command that fails there stops
the script and is named. So does a git that cannot be started.

--apply is what the build runs. It copies each pinned directory given with
--copy, and each pinned file given with --file, under OUT, applies the
manifest's patches to the copies in the manifest's order, each only if it has
the recorded hash and with no fuzz, and writes the manifest's notice into the
first line of every copy a patch changed. The patches are read from the
manifest and from nowhere else. The files are patched under their pinned
names in a scratch directory, and the copies reach OUT only when all of that
has worked. The NVIDIA build runs the same step on the installed SDK's files:
--from names where a pinned directory's files are read from instead, and
--shared-only leaves out the patches that are for the pin's copy alone.
--verify BUILT does the same into a scratch directory and compares: the copies
a build produced must be exactly those, so a build that also does something
else to them fails.

The manifest also holds files of the application to the same commit, where
they stand, outside the directory. Each is named from the repository's root
and then by its path in NVIDIA's repository:

    replaces <sha256>  src/apps/.../name.h  src/apps/common/includes/name.h
    rebuilt <sha256>  src/apps/.../name.cpp  src/apps/common/src/name.c

A `replaces` file is the commit's file byte for byte, and the hash is its
own. A `rebuilt` file is built on the commit's file, whose hash is recorded;
the base is not copied here. --check hashes the first kind and holds its
licence line as it does a pinned file's. Of the second it holds the notice
and what follows it. The file opens with a comment that is a notice as its
base carries one: the manifest's licence by its SPDX line, a copyright line
and the licence's paragraph. The comment after it says that the file was
changed here, line for line in the words the script holds (CHANGED), with
its base's path on a line of its own. And the proprietary tag is nowhere in
the file. --upstream rewrites a `replaces` file from the checkout and records
the hash of a `rebuilt` file's base; it and --compare also hold a `rebuilt`
file's first comment to its base's own, byte for byte. --installed compares
the `replaces` files with the SDK's and no base, since an installed SDK's
samples are not the pinned commit's throughout. --apply and --verify read
past both kinds: the build needs none of those files. --check reads them from
the repository's root, where a test finds only what it is given: the
directory's BUILD.bazel names each in APPLICATION_FILES, and its `pin`
filegroup takes that list. The check reads the list as text, from its one
assignment, and holds the list and the lines to each other, so that a
checkout names a line's file the list lacks before anything is built. It
cannot see what Bazel makes of the build file: what holds a line's file to
the build is the pin's test under Bazel, which reads the files it was given.

Such a file is the repository's own file of that name. The three modes that
read it, --check, --compare and --installed, follow its path through every
link, and the manifest's too: the file has to be the one of its name under
the root that the manifest's own path ends in. That refuses a file whose
path leads elsewhere than the manifest's does: a link out of the tree, a
link to a file of another name, a directory above it that is a link. A tree
a build makes of links to a checkout passes, because its manifest is a link
into the same checkout, and so does any tree that is laid out so: the rule
cannot tell the two apart. --upstream writes, and is held to more. Nothing
below the repository's root on the way to a file it holds may be a link:
not the manifest, not a pinned file, not a file of the application, and no
directory above one. So it writes in the tree it is given and nowhere else,
and it does not run in a build's tree of links. An upstream path has to be a
regular file of the commit: a link there is refused, and so is a directory.

--upstream writes all it has to write or nothing, as far as a file system
allows. It reads everything first. It leaves a file that already has its
bytes as it is. Before it writes it looks at every other target: a file or
a directory that cannot be written stops it there. Then it writes each new
text to a file beside its target, and only when all are written does it
rename them into place, the manifest last. What it cannot promise: a rename
that fails after others have succeeded is not undone. The manifest is then
still the old one. The script says how many files are in place, removes what
it wrote beside the others, and names each such file it could not remove
and each directory it made that is still there, with what the directory
holds; --check says which files differ from the manifest, and --upstream can
be run again.

To change the pin, edit `commit` in MANIFEST, and `tag` to the tag that names
that commit then, and run with --upstream. To add a file or a patch, add a line with `-` for its hash and do
the same.
"""

import argparse
import ast
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

# Files in the directory that are ours, not upstream's.
OURS = ("BUILD.bazel", "MANIFEST", "README.md")
PATCHES = "patches/"
FIELDS = ("repository", "tag", "commit", "licence")
# The pin is a commit, named by its full id: a tag, a branch or a shorter id can come to mean another commit.
COMMIT = re.compile(r"[0-9a-f]{40}")
ENTRY = re.compile(r"^([0-9a-f]{64}|-)  (\S+)$")
DEFINE = re.compile(r"^define (\S+)$")
PATCH = re.compile(r"^patch ([0-9a-f]{64}|-)  (\S+)  (\S+)$")
NOTICE = re.compile(r"^notice (\S.*)$")
# A file of the application that the manifest holds to the pinned commit where it stands: `replaces` when it
# is the commit's file byte for byte, `rebuilt` when it is built on one. The local path, from the
# repository's root, and then the path in the repository the manifest names.
KINDS = ("replaces", "rebuilt")
APPLICATION = re.compile(r"^(replaces|rebuilt) ([0-9a-f]{64}|-)  (\S+)  (\S+)$")
# No such file is under here: what the directory holds is the pin, and a replaced file gets no second copy.
NOT_UNDER = "third_party"
# What a rebuilt file no longer carries. LICENSING.md says what the tag means.
TAG = b"LicenseRef-NvidiaProprietary"
# How a file writes a comment, by its suffix: C's two ways, or a line that begins with `#`. A rebuilt file
# of another kind is refused until its suffix is added here, with a case in the script's test.
C_COMMENTS = (".c", ".cc", ".cpp", ".cu", ".cuh", ".h", ".hpp", ".inc")
HASH_COMMENTS = (".yaml", ".yml")
# What the notice of a rebuilt file holds beside its SPDX line, as its base's does. A copyright line: the
# word, `(c)`, a year or two, and whose it is. And the paragraph a file under the licence carries, by the
# licence: its words in order, however the lines are broken. A licence without one here is refused until
# its paragraph is added, with a case in the script's test.
COPYRIGHT = re.compile(r"Copyright \(c\) \d{4}(-\d{4})? \S")
PARAGRAPHS = {
    "Apache-2.0": 'Licensed under the Apache License, Version 2.0 (the "License"); you may not use this file except in compliance with the License. '
    "You may obtain a copy of the License at http://www.apache.org/licenses/LICENSE-2.0 Unless required by applicable law or agreed to in "
    'writing, software distributed under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, '
    "either express or implied. See the License for the specific language governing permissions and limitations under the License."
}
# What the comment after that notice says, line for line, as the units of the one-application plan write it.
# The second line is the file it is built on, by its path in the repository the manifest names, and nothing else.
BASE_LINE = "{}"
CHANGED = (
    "Changed by HockeyMONStream from the file NVIDIA published as",
    BASE_LINE,
    "at the commit third_party/deepstream/MANIFEST names; the manifest has that file's hash.",
    "The changes are under HockeyMONStream's own licence, which LICENSING.md states.",
)
# The check reads such a file from the repository's root, and a test finds there only what it is given. The
# pin's BUILD.bazel names each one by its label in this list, and this filegroup, which the tests are given,
# adds the list to its `srcs`.
APPLICATION_FILES, PIN_FILES = "APPLICATION_FILES", "pin"
LABEL = re.compile(r"//([\w./-]*):([\w./+-]+)")
SPDX = re.compile(r"SPDX-License-Identifier:\s*([A-Za-z0-9.+-]+)")
# Upstream's own licence file states its terms in prose and has no SPDX line.
WITHOUT_SPDX = ("LICENSE",)
# Every pinned file opens its licence comment with a line that holds only the
# comment's start. The notice replaces that line, so no line number moves.
COMMENT_START = b"/*"
# In BUILD.bazel, the lists of definitions are the module-level names that end
# like this, and the only place a definition is spelled.
DEFINITION_LISTS = ("_DEFINITIONS", "_RENAMES")
# A definition or an undefinition inside any flag, `-Wp,-DX` included; the
# bare flag, which the accepted comprehension spells; and a forced include,
# which can define anything.
# A definition or a forced include written into a string, in the spellings a
# compiler takes: joined, spaced, with two dashes, or handed to the
# preprocessor. This is a second net; the first is that compiler options are
# written only where the check reads them, each one of a few it knows.
DEFINITION_FLAG = re.compile(
    r"(?<![A-Za-z0-9_-])-(?:[DU]\s*(?=[A-Za-z_])|include|imacros|-define-macro|-undefine-macro|-include|-imacros|Wp,|Xpreprocessor|Xclang)"
)
BARE_FLAGS = ("-D", "-U", "-include", "-imacros")
# The compiler options these build files may pass, in full. None of them can
# define a name or bring in a file.
COMPILER_OPTION = re.compile(r"-(?:fPIC|w|std=[a-z0-9+]+|Wno-(?:error=)?[a-z-]+)")
# Attributes that carry compiler options, and the lists that hold them.
OPTION_ATTRIBUTES = ("copts", "cxxopts", "conlyopts", "nocopts")
# An attribute that switches on options of the toolchain's own.
SWITCHING_ATTRIBUTES = ("features",)
# The rules whose attributes the check reads. A rule the build comes to use
# beside them is added here.
RULES = ("cc_library", "cc_binary", "cc_test")
# Where a build file loads them from. Bazel 9 has no C++ rules built in. This
# one load is not a macro of this repository's: it may name the rules above,
# each as itself, and nothing else.
RULES_FILE = "@rules_cc//cc:defs.bzl"
OPTION_LISTS = ("_COPTS",)
# Attributes that set definitions. As strings they could only be keys of a
# dictionary unpacked into a rule, where no keyword shows.
DEFINING_ATTRIBUTES = ("defines", "local_defines")
# NVIDIA's recipe for the mux and the demux, from the repository's root, and
# the name it has for this repository (MODULE.bazel: a local_repository of ".").
SDK_BUILD = "buildfiles/third_party/deepstream.BUILD"
THIS_REPOSITORY = "@gst_plugin_dev"
# A string that names a patch, whatever it is called.
PATCH_NAME = re.compile(r"\.(patch|diff)\b")
PATCH_LABEL = re.compile(r"[\w/:.@-]+\.(patch|diff)")


def inside(name):
    return not name.startswith("/") and ".." not in pathlib.PurePosixPath(name).parts


def digest_of(data):
    return hashlib.sha256(data).hexdigest()


def through_link(root, name):
    """The first link on the way from `root` down to the file `name` names from it, the file among them. None when there is none.

    Only what is below `root` is looked at: the root itself may be reached
    through links. Nothing is followed, so a link that leads nowhere, or
    back to itself, is found like any other.
    """
    path = pathlib.Path(root)
    for part in pathlib.PurePosixPath(name).parts:
        path = path / part
        if path.is_symlink():
            return path
    return None


def led_astray(directory, local):
    """Where the path of an application's file leads, in words, when that is not the file of that name under the root the manifest's own path ends in. None when it is.

    This is the rule of the modes that read. The path is followed through
    every link, and so is the manifest's: the file has to be the one of its
    name under the root that the manifest's path ends in. That refuses a
    file whose path leads anywhere else than the manifest's does: a link
    out of the tree, a link to a file of another name, a directory above it
    that is one, where the manifest is not reached the same way. It passes
    a tree that is reached through links as a whole, because a build's tree
    is one: every file there is a link into one checkout, the manifest
    among them. It cannot tell such a tree from another that is laid out
    so: a manifest and its files linked into one sub-tree pass. --upstream,
    which writes, is held to more: refuse_links.

    A link that leads back to itself has no file at its end. The path is
    followed by os.path.realpath, which leaves such a link where it is and
    raises nothing, on every Python: what is still a link below the root is
    one of those.
    """
    repository = pathlib.Path(os.path.realpath(directory / "MANIFEST")).parent.parent.parent
    leads = pathlib.Path(os.path.realpath(directory.parent.parent / local))
    if leads != repository / pathlib.PurePosixPath(local):
        return f"to {leads}"
    return "back to itself" if through_link(repository, local) else None


ASTRAY = "is reached through a link, which leads"


def refuse_links(directory, entries, application):
    """Stops --upstream unless every file it holds is reached from the repository's root through directories alone.

    --upstream writes, so it is held to more than the modes that read. The
    root is the directory two above the pin's, as the path given names it,
    and nothing below it on the way to a file may be a link: not the file,
    and no directory above it. The files are the manifest, every pinned
    file and every file of the application a line names, whether or not
    this run would write it. So the root is one the manifest is reached
    from through directories, as each file is, and a write ends in the
    tree the path names: not in a mirror a directory is linked to, and
    not in the checkout a build's tree of links points into. The root may
    itself be reached through links. Nothing has been written when this
    stops. A directory that someone makes a link while the script runs is
    not defended against.
    """
    root = directory.parent.parent
    own = pathlib.PurePosixPath(directory.parent.name, directory.name)
    held = [own / "MANIFEST"] + [own / name for name, _ in entries]
    held += [pathlib.PurePosixPath(local) for kind in KINDS for local, _, _ in application[kind]]
    for name in held:
        link = through_link(root, name)
        if link:
            how = "is a link" if link == root / name else f"is reached through {link}, which is a link"
            sys.exit(f"{name} {how}: --upstream writes files, through directories that are no links, and has written nothing")


# What tells git to read another repository than the one it is started in.
ELSEWHERE = ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES", "GIT_COMMON_DIR", "GIT_NAMESPACE")


def git_ran(where, *arguments, feed=None):
    """Git in a repository, however it ends: what the command printed, its exit status, and what there is to say of that end.

    The last is the command, its status and git's own words: a caller that
    has more to say of a failure says it with those, so that no failure is
    told as a cause git did not give. What can stand in for a repository's
    own objects is left out: replace refs, which --no-replace-objects turns
    off, and a grafts file, which GIT_GRAFT_FILE names. And the repository
    is the one at `where`: the variables that name another to git are not
    handed on. A git that cannot be started, as where PATH has none, stops
    the script with the command and why.
    """
    command = ["git", "--no-replace-objects", "-C", str(where), *arguments]
    environment = {name: value for name, value in os.environ.items() if name not in ELSEWHERE}
    try:
        ran = subprocess.run(command, capture_output=True, input=feed, env={**environment, "GIT_GRAFT_FILE": os.devnull})
    except OSError as error:
        sys.exit(f"`{' '.join(command)}` could not be started: {error.strerror}. A checkout is read through git, which has to be on PATH")
    return ran.stdout, ran.returncode, f"`{' '.join(command)}` ended with status {ran.returncode}: {ran.stderr.decode('utf-8', 'replace').strip() or 'it said nothing'}"


def run_git(where, *arguments, feed=None, allowed=(0,)):
    """What a git command printed in a repository, and its exit status, which is one of `allowed`.

    Any other status stops the script, with the command and what git said
    (git_ran): no command fails in silence, and no failure is read as an
    empty answer.
    """
    printed, status, said = git_ran(where, *arguments, feed=feed)
    if status not in allowed:
        sys.exit(said)
    return printed, status


def refuse_below_top(where, why):
    """Stops unless `where` is the top of a checkout's work tree.

    Git reads a path from the directory it is started in, and looks for a
    repository in the directories above one that is none: named by a
    directory under its top, a checkout gives part of a commit or another
    file, and a directory that is no checkout gives the repository it
    stands in. `why` says what is read there. Where git does not answer,
    the command and its words are given, and no cause of the script's own.
    """
    top, status, said = git_ran(where, "rev-parse", "--show-toplevel")
    if status != 0:
        sys.exit(f"Git does not say that {where} is the top of a checkout's work tree: {said}. {why}")
    top = top.decode("utf-8", "surrogateescape").removesuffix("\n")
    if os.path.realpath(top) != os.path.realpath(where):
        sys.exit(f"{where} is not the top of a checkout's work tree: that is {top}. {why}")


# What a checkout is compared with: the commit the manifest names, and not the tag, which can be moved.
PINNED = "the pinned commit"


def read_manifest(path):
    """The manifest's fields, its file entries, what the build changes, its comment lines, and the application's files.

    Files, and what a patch applies to, are named from the directory. Patches
    are named from the repository's root, since most of them are shared with
    the NVIDIA build and live elsewhere. Patches keep the manifest's order,
    which is the order they are applied in.

    The application's files are the `replaces` and the `rebuilt` lines, each
    as (local path, hash, upstream path). The local path is named from the
    repository's root and the upstream path from the root of the repository
    the manifest names. A file is named by one such line, and none is under
    third_party/: every mode stops on a manifest that says otherwise, the one
    that writes among them. Every mode also stops on a `commit` that is not
    a commit's full id: a checkout would read whatever a tag or a branch of
    that name came to point to.
    """
    fields, entries, comments = {}, [], []
    changes = {"define": [], "patch": [], "notice": None}
    application = {kind: [] for kind in KINDS}
    for number, line in enumerate(path.read_text().splitlines(), 1):
        if not line or line.startswith("#"):
            comments.append(line)
            continue
        key, _, value = line.partition(" ")
        if key in FIELDS and value:
            fields[key] = value.strip()
            continue
        define, patch, notice, entry = DEFINE.match(line), PATCH.match(line), NOTICE.match(line), ENTRY.match(line)
        held = APPLICATION.match(line)
        if define:
            changes["define"].append(define.group(1))
        elif patch:
            changes["patch"].append((patch.group(2), patch.group(1), patch.group(3)))
        elif notice and changes["notice"] is None:
            changes["notice"] = notice.group(1)
        elif held:
            application[held.group(1)].append((held.group(3), held.group(2), held.group(4)))
        elif entry:
            entries.append((entry.group(2), entry.group(1)))
        else:
            sys.exit(
                f"{path}:{number}: not a field, a `define`, a `patch`, the `notice`, a `replaces`, a `rebuilt` or a `<sha256>  <path>` line"
            )
    missing = [key for key in FIELDS if key not in fields]
    if missing:
        sys.exit(f"{path}: missing {', '.join(missing)}")
    if not COMMIT.fullmatch(fields["commit"]):
        sys.exit(f"{path}: `commit` is `{fields['commit']}`, which is not a commit's full id of forty hex digits: the pin is a commit, and any other name can come to mean another")
    for names in ([name for name, _ in entries], [name for name, _, _ in changes["patch"]], changes["define"]):
        if len(set(names)) != len(names):
            sys.exit(f"{path}: an entry is listed twice")
    held = [line for kind in KINDS for line in application[kind]]
    paths = [name for name, _ in entries] + [name for name, _, _ in changes["patch"]] + [target for _, _, target in changes["patch"]]
    paths += [local for local, _, _ in held] + [upstream for _, _, upstream in held]
    if not all(inside(name) for name in paths):
        sys.exit(f"{path}: paths must stay inside the repository")
    # One file, however its path is spelled: `a/./b` and `a//b` are `a/b`.
    places = [pathlib.PurePosixPath(local) for local, _, _ in held]
    for place in places:
        if places.count(place) > 1:
            sys.exit(f"{path}: {place} is named twice: one `replaces` or `rebuilt` line names a file")
        if place.parts[:1] == (NOT_UNDER,):
            sys.exit(f"{path}: {place} is under {NOT_UNDER}/: a `replaces` or a `rebuilt` line names a file where the application keeps it")
    return fields, entries, changes, comments, application


def manifest_text(fields, entries, changes, comments, application):
    lines = [line for line in comments if line.startswith("#")]
    lines += [f"{key} {fields[key]}" for key in FIELDS]
    lines.append("")
    lines += [f"define {name}" for name in sorted(changes["define"])]
    if changes["notice"] is not None:
        lines.append(f"notice {changes['notice']}")
    lines += [f"patch {digest}  {name}  {target}" for name, digest, target in changes["patch"]]
    lines.append("")
    lines += [f"{digest}  {name}" for name, digest in sorted(entries)]
    # The application's files follow the pin's own, each kind by local path. A manifest without any is written as before.
    held = [f"{kind} {digest}  {local}  {upstream}" for kind in KINDS for local, digest, upstream in sorted(application[kind])]
    if held:
        lines += [""] + held
    return "\n".join(lines) + "\n"


def is_definition_flags(node, lists):
    """Whether a comprehension is `["-D" + name for name in LIST]` over one of the definition lists."""
    if len(node.generators) != 1:
        return False
    generator, element = node.generators[0], node.elt
    return (
        not generator.ifs
        and isinstance(generator.iter, ast.Name)
        and generator.iter.id in lists
        and isinstance(generator.target, ast.Name)
        and isinstance(element, ast.BinOp)
        and isinstance(element.op, ast.Add)
        and isinstance(element.left, ast.Constant)
        and element.left.value == "-D"
        and isinstance(element.right, ast.Name)
        and element.right.id == generator.target.id
    )


def unknown_options(where, value, lists, options, plain=False, read=None):
    """Problems with the compiler options under `value`: each must be one the check knows.

    An attribute's value is lists written out, lists named *_COPTS and the
    comprehension that turns a definition list into flags, joined with `+`.
    A *_COPTS list itself (`plain`) is one list written out. Each place a
    *_COPTS list is named in an attribute is noted in `read`.
    """
    if isinstance(value, ast.List):
        return [
            f"{where} line {item.lineno}: a compiler option the check does not know"
            for item in value.elts
            if not (isinstance(item, ast.Constant) and isinstance(item.value, str) and COMPILER_OPTION.fullmatch(item.value))
        ]
    if not plain:
        if isinstance(value, ast.BinOp) and isinstance(value.op, ast.Add):
            return unknown_options(where, value.left, lists, options, read=read) + unknown_options(where, value.right, lists, options, read=read)
        if isinstance(value, ast.Name) and value.id in options:
            if read is not None:
                read.add(id(value))
            return []
        if isinstance(value, ast.ListComp) and is_definition_flags(value, lists):
            return []
    return [f"{where} line {value.lineno}: compiler options put together in a way the check does not follow"]


def is_rule(function):
    """Whether a call's function is one of RULES, by its own name or as a macro calls it, `native.NAME`."""
    if isinstance(function, ast.Attribute) and isinstance(function.value, ast.Name) and function.value.id == "native":
        return function.attr in RULES
    return isinstance(function, ast.Name) and function.id in RULES


def loads_rules(node):
    """Whether a load statement takes the rules the check reads from where Bazel keeps them, each under its own name."""
    names = [argument.value if isinstance(argument, ast.Constant) else None for argument in node.args]
    return not node.keywords and len(names) > 1 and names[0] == RULES_FILE and all(name in RULES for name in names[1:])


def loaded_files(directory, tree, problems):
    """The .bzl files of this repository that BUILD.bazel loads, with their labels."""
    root = directory.parent.parent
    found = []
    for node in ast.walk(tree):
        if not (isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "load"):
            continue
        if loads_rules(node):
            continue
        label = node.args[0].value if node.args and isinstance(node.args[0], ast.Constant) else None
        file = root / label[2:].replace(":", "/") if isinstance(label, str) and label.startswith("//") else None
        if file is not None and file.suffix == ".bzl" and file.is_file():
            found.append((label, file))
        else:
            problems.append(f"BUILD.bazel line {node.lineno}: a loaded macro can apply what the check cannot see")
    return found


def build_changes(directory):
    """The definitions the build sets and the patches it names, and what keeps the check from seeing more.

    BUILD.bazel is read as syntax, not as text, so quoting and layout do not
    matter. So is each .bzl file of this repository it loads, and so is the
    installed SDK's build file, which is the NVIDIA build's side and may load
    only what BUILD.bazel loads, under this repository's name. Either may also
    load the C++ rules themselves from rules_cc. Definitions
    live in lists whose names end in _DEFINITIONS or _RENAMES, each assigned
    once, at the top of a file, as a plain list, and used in one of two ways:
    as a target's `defines`, or in `["-D" + name for name in LIST]`. Compiler
    options are written only in lists whose names end in _COPTS and in the
    option attributes, put together with `+`, and each is one the check
    knows. Anything else that could set a definition or apply a patch without
    the manifest knowing is refused: a list bound anywhere else or used
    another way, a load that renames what it loads, a definition or a forced
    include written out, an option the check does not know, a defining or an
    option attribute named as a string, a patch named inside a longer string
    or under another repository, a load that cannot be followed.

    This holds the lists and the patch inputs to the manifest. It cannot see
    what a rule's command does; the copies a build produces are compared with
    what the manifest says by --verify.
    """
    problems, trees = [], []
    try:
        trees.append(("BUILD.bazel", ast.parse((directory / "BUILD.bazel").read_text())))
    except SyntaxError as error:
        return set(), set(), [f"BUILD.bazel cannot be read, at line {error.lineno}: the check cannot hold it to the manifest"]
    loaded = loaded_files(directory, trees[0][1], problems)
    for label, file in loaded:
        try:
            tree = ast.parse(file.read_text())
        except SyntaxError as error:
            problems.append(f"{label} cannot be read, at line {error.lineno}: the check cannot hold it to the manifest")
            continue
        trees.append((label, tree))
        # What a loaded file loads in turn is not followed.
        problems += [
            f"{label} line {node.lineno}: a loaded macro can apply what the check cannot see"
            for node in ast.walk(tree)
            if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "load"
        ]
    # The installed SDK's build file is the NVIDIA build's side of the same
    # recipe, held to the same rules. It may load what the pin's build file
    # loads, by the name it has for this repository, and nothing else.
    sdk = directory.parent.parent / SDK_BUILD
    if loaded and not sdk.is_file():
        problems.append(f"{SDK_BUILD} is not there: it shares what BUILD.bazel loads, and is held to the manifest with it")
    if sdk.is_file():
        try:
            tree = ast.parse(sdk.read_text())
        except SyntaxError as error:
            problems.append(f"{SDK_BUILD} cannot be read, at line {error.lineno}: the check cannot hold it to the manifest")
        else:
            trees.append((SDK_BUILD, tree))
            shared = {THIS_REPOSITORY + label for label, _ in loaded}
            for node in ast.walk(tree):
                if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "load":
                    label = node.args[0].value if node.args and isinstance(node.args[0], ast.Constant) else None
                    if label not in shared and not loads_rules(node):
                        problems.append(f"{SDK_BUILD} line {node.lineno}: a loaded macro can apply what the check cannot see")
    lists = {}
    for where, tree in trees:
        top = {id(node.targets[0]) for node in tree.body if isinstance(node, ast.Assign) and len(node.targets) == 1}
        augmented = {id(node.target) for node in ast.walk(tree) if isinstance(node, ast.AugAssign)}
        for node in ast.walk(tree):
            # A list is bound once, by a plain assignment at the top of a file.
            # A second binding of its name, inside a function or by a loop or
            # a parameter, would stand in for it where the list is used.
            if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Store) and node.id.endswith(DEFINITION_LISTS + OPTION_LISTS) and id(node) not in top:
                how = "changed after it is assigned" if id(node) in augmented else "bound somewhere other than the top of the file"
                problems.append(f"{where} line {node.lineno}: {node.id} is {how}")
            if isinstance(node, ast.arg) and node.arg.endswith(DEFINITION_LISTS + OPTION_LISTS):
                problems.append(f"{where} line {node.lineno}: {node.arg} is bound somewhere other than the top of the file")
            if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "load" and node.keywords:
                problems.append(f"{where} line {node.lineno}: a load that renames what it loads")
        for node in tree.body:
            if not (isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name)):
                continue
            name = node.targets[0].id
            if not name.endswith(DEFINITION_LISTS):
                continue
            try:
                value = ast.literal_eval(node.value)
            except (ValueError, SyntaxError):
                value = None
            if name in lists:
                problems.append(f"{where} line {node.lineno}: {name} is assigned twice")
            elif isinstance(value, list) and all(isinstance(item, str) for item in value):
                lists[name] = value
            else:
                problems.append(f"{where} line {node.lineno}: {name} is not a plain list of definitions")
    # Compiler options are written in two places only: a list whose name ends
    # in _COPTS, bound once at the top of a file, and the value of an option
    # attribute, which is put together with `+` from such lists, lists written
    # out and the comprehension that turns a definition list into flags. Every
    # option in them is one the check knows.
    options = {}
    for where, tree in trees:
        for node in tree.body:
            if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name) and node.targets[0].id.endswith(OPTION_LISTS):
                name = node.targets[0].id
                if name in options:
                    problems.append(f"{where} line {node.lineno}: {name} is assigned twice")
                options[name] = node.value
                problems += unknown_options(where, node.value, lists, options, plain=True)
    # A list is read where a rule takes it as an attribute, and the rules are
    # these few by name. A keyword of an attribute's name in a call of
    # anything else passes no attribute: a function, a dict or a struct can
    # hold what it is given and hand it on to be changed. So that the names
    # mean Bazel's rules, nothing in these files may bind them, or `native`.
    for where, tree in trees:
        for node in ast.walk(tree):
            bound = (
                node.id
                if isinstance(node, ast.Name) and isinstance(node.ctx, ast.Store)
                else node.arg
                if isinstance(node, ast.arg)
                else node.name
                if isinstance(node, ast.FunctionDef)
                else None
            )
            if bound in RULES + ("native",):
                problems.append(f"{where} line {node.lineno}: `{bound}` is bound in these files, where it has to mean Bazel's own")
    passed_on = set()
    for where, tree in trees:
        for node in ast.walk(tree):
            if isinstance(node, ast.Call) and not is_rule(node.func):
                passed_on.update(id(keyword) for keyword in node.keywords)
                problems += [
                    f"{where} line {keyword.value.lineno}: `{keyword.arg}` is given to something that is not a rule the check reads"
                    for keyword in node.keywords
                    if keyword.arg in DEFINING_ATTRIBUTES + OPTION_ATTRIBUTES + SWITCHING_ATTRIBUTES
                ]
    read = set()
    for where, tree in trees:
        for node in ast.walk(tree):
            if id(node) in passed_on:
                continue
            if isinstance(node, ast.keyword) and node.arg in OPTION_ATTRIBUTES:
                problems += unknown_options(where, node.value, lists, options, read=read)
            elif isinstance(node, ast.keyword) and node.arg in SWITCHING_ATTRIBUTES:
                problems.append(f"{where} line {node.value.lineno}: `{node.arg}` can switch on options the check does not see")
            elif isinstance(node, ast.Constant) and node.value in OPTION_ATTRIBUTES + SWITCHING_ATTRIBUTES:
                problems.append(f"{where} line {node.lineno}: `{node.value}` named as a string; options are passed by the keyword")
    # A list of options is named where an attribute takes it and nowhere else,
    # so that nothing can change it after it is read.
    for where, tree in trees:
        for node in ast.walk(tree):
            if isinstance(node, ast.Name) and node.id in options and isinstance(node.ctx, ast.Load) and id(node) not in read:
                problems.append(f"{where} line {node.lineno}: {node.id} is used in a way the check does not follow")
    # The two uses of a list the check follows, by the node that names the list.
    followed, accepted, applied, patches = set(), set(), set(), set()
    for where, tree in trees:
        for node in ast.walk(tree):
            if isinstance(node, ast.ListComp) and is_definition_flags(node, lists):
                accepted.add(id(node.elt.left))
                followed.add(id(node.generators[0].iter))
                applied.add(node.generators[0].iter.id)
            elif isinstance(node, ast.keyword) and node.arg in DEFINING_ATTRIBUTES and id(node) not in passed_on:
                if isinstance(node.value, ast.Name) and node.value.id in lists:
                    followed.add(id(node.value))
                    applied.add(node.value.id)
                else:
                    problems.append(f"{where} line {node.value.lineno}: `{node.arg}` is not one of the definition lists")
    for where, tree in trees:
        for node in ast.walk(tree):
            if isinstance(node, ast.Name) and node.id in lists and isinstance(node.ctx, ast.Load) and id(node) not in followed:
                problems.append(f"{where} line {node.lineno}: {node.id} is used in a way the check does not follow")
            elif isinstance(node, ast.Constant) and isinstance(node.value, str):
                written_out = DEFINITION_FLAG.search(node.value) or (node.value in BARE_FLAGS and id(node) not in accepted)
                if written_out:
                    problems.append(f"{where} line {node.lineno}: a definition flag outside the definition lists")
                if node.value in DEFINING_ATTRIBUTES:
                    problems.append(f"{where} line {node.lineno}: `{node.value}` named as a string; definitions are set by the keyword")
                if not PATCH_NAME.search(node.value):
                    continue
                # A patch is named by its label here, or by its path in the
                # pin's own directory. The SDK's build file names this
                # repository as MODULE.bazel does, and no other.
                repository, slashes, rest = node.value.partition("//")
                if not PATCH_LABEL.fullmatch(node.value):
                    problems.append(f"{where} line {node.lineno}: a patch named inside a longer string")
                elif slashes and repository == ("" if where != SDK_BUILD else THIS_REPOSITORY):
                    patches.add(rest.replace(":", "/"))
                elif slashes or where == SDK_BUILD:
                    problems.append(f"{where} line {node.lineno}: a patch that is not named by a label of this repository")
                else:
                    patches.add((pathlib.PurePosixPath("third_party/deepstream") / node.value).as_posix())
    problems += [f"{name} is not applied to any target" for name in sorted(set(lists) - applied)]
    defines = {item for values in lists.values() for item in values}
    return defines, patches, problems


def check_changes(directory, entries, changes):
    """Problems with what the build changes on copies. The manifest names exactly that."""
    root = directory.parent.parent
    problems = []
    listed = {name for name, _, _ in changes["patch"]}
    pinned = [name for name, _ in entries]
    for name, digest, target in changes["patch"]:
        file = root / name
        if not file.is_file():
            problems.append(f"missing patch: {name}")
        elif digest == "-":
            problems.append(f"no hash recorded: {name}")
        elif digest_of(file.read_bytes()) != digest:
            problems.append(f"differs from the manifest: {name}")
        if target not in pinned and not any(entry.startswith(target.rstrip("/") + "/") for entry in pinned):
            problems.append(f"{name} applies to {target}, which is not pinned")
    for file in sorted((directory / PATCHES).glob("*")):
        name = file.relative_to(root).as_posix()
        if name not in listed:
            problems.append(f"a patch the manifest does not list: {name}")
    notice = changes["notice"]
    if listed and notice is None:
        problems.append("the manifest lists patches and no `notice` for the copies they change")
    if notice is not None and (not notice.startswith(COMMENT_START.decode() + " ") or "*/" in notice):
        problems.append("the `notice` must open a comment and not close it: it replaces the first line of a licence comment")
    defines, patches, unseen = build_changes(directory)
    problems += unseen
    problems += [f"the build names a patch the manifest does not list: {name}" for name in sorted(patches - listed)]
    problems += [f"the manifest lists a patch the build does not name: {name}" for name in sorted(listed - patches)]
    named = set(changes["define"])
    problems += [f"the build sets a definition the manifest does not list: {name}" for name in sorted(defines - named)]
    problems += [f"the manifest lists a definition the build does not set: {name}" for name in sorted(named - defines)]
    return problems


def states(data, licence):
    """Whether a file's bytes, or a comment's, give `licence` as their SPDX identifier: the first one written there."""
    found = SPDX.search(data.decode("utf-8", "replace"))
    return bool(found) and found.group(1) == licence


def check(directory, fields, entries):
    """Every problem with the tree, as text. Empty when it matches the manifest."""
    problems = []
    listed = {name for name, _ in entries}
    for name, digest in entries:
        file = directory / name
        if not file.is_file():
            problems.append(f"missing: {name}")
            continue
        data = file.read_bytes()
        if digest == "-":
            problems.append(f"no hash recorded: {name}")
        elif digest_of(data) != digest:
            problems.append(f"differs from the manifest: {name}")
        if name in WITHOUT_SPDX:
            continue
        if not states(data[:4000], fields["licence"]):
            problems.append(f"not marked {fields['licence']}: {name}")
    for file in sorted(directory.rglob("*")):
        if not file.is_file():
            continue
        name = file.relative_to(directory).as_posix()
        # Patches are held to the manifest by check_changes.
        if name not in listed and name not in OURS and not name.startswith(PATCHES):
            problems.append(f"not in the manifest: {name}")
    return problems


def opening_comments(name, data):
    """The comments a file opens with, in order, each as its bytes. None for a kind of file the check does not read.

    The first begins on the file's first byte. A block comment is one
    comment, and so are lines that each begin a line comment with no other
    line between them. Only space stands between two of them: whatever else
    comes first ends the list, so a comment below code is not one of them.
    """
    suffix = pathlib.PurePosixPath(name).suffix
    if suffix not in C_COMMENTS + HASH_COMMENTS:
        return None
    mark = b"//" if suffix in C_COMMENTS else b"#"
    comments, at = [], 0
    while True:
        if suffix in C_COMMENTS and data.startswith(b"/*", at):
            end = data.find(b"*/", at + 2)
            if end < 0:
                break
            end += 2
        elif data.startswith(mark, at):
            line = at
            while True:
                newline = data.find(b"\n", line)
                end = len(data) if newline < 0 else newline
                # The line below carries the comment on if it begins one too, however far it is indented.
                line = end + 1
                while data[line : line + 1] in (b" ", b"\t"):
                    line += 1
                if newline < 0 or not data.startswith(mark, line):
                    break
        else:
            break
        comments.append(data[at:end])
        at = end
        while data[at : at + 1].isspace():
            at += 1
    return comments


def said_in(name, comment):
    """What a comment says, line by line: without the marks that begin and end it or begin its lines, and without its empty lines."""
    text = comment.decode("utf-8", "replace")
    if text.startswith("/*"):
        text, mark = text[2:-2], "*"
    else:
        mark = "/" if pathlib.PurePosixPath(name).suffix in C_COMMENTS else "#"
    lines = (line.strip().lstrip(mark).strip() for line in text.split("\n"))
    return [line for line in lines if line]


def notice_problems(local, data, upstream, licence):
    """Problems with the notice of a file that is built on an upstream one, with nothing but the file to read.

    The file opens with a comment that is a notice as its base carries one:
    it states the manifest's licence, has a copyright line, and has the
    paragraph a file under that licence carries. Which base's notice it is,
    byte for byte, only the commit says: --compare and --upstream hold that.
    The comment after it says that the file was changed here, in the words
    of CHANGED, line for line, with the base's path in the repository the
    manifest names on a line of its own. The proprietary tag is nowhere in
    the file: a file that is rebuilt no longer carries it.
    """
    comments = opening_comments(local, data)
    if comments is None:
        return [f"{local} is built on {upstream}, and the check does not know how a file of its kind writes a comment"]
    problems = []
    if TAG in data:
        problems.append(f"{local} names {TAG.decode()}: a file built on {upstream} keeps that file's notice and no tag")
    if not comments or not states(comments[0], licence):
        return problems + [f"{local} does not open with a comment that states {licence}: it is built on {upstream} and keeps that file's notice"]
    notice = said_in(local, comments[0])
    if not any(COPYRIGHT.search(line) for line in notice):
        problems.append(f"{local} opens with a notice that has no copyright line: it is built on {upstream} and keeps that file's notice whole")
    if licence not in PARAGRAPHS:
        problems.append(f"{local} is built on {upstream}, and the check does not know the paragraph that a notice under {licence} carries")
    elif PARAGRAPHS[licence] not in " ".join(" ".join(notice).split()):
        problems.append(f"{local} opens with a notice that lacks the paragraph a file under {licence} carries: it is built on {upstream} and keeps that file's notice whole")
    changed = said_in(local, comments[1]) if len(comments) > 1 else []
    wanted = [line.replace(BASE_LINE, upstream) for line in CHANGED]
    if upstream not in changed:
        problems.append(f"{local} does not follow its notice with a comment that names {upstream}, the file it is built on, on a line of its own")
    elif changed != wanted:
        problems.append(f"{local} names {upstream} in the comment after its notice, and that comment does not say, line for line: " + " / ".join(wanted))
    return problems


def given_files(directory):
    """The application's files that the pin's BUILD.bazel names for the tests, by path from the repository's root, as its text reads, and what is wrong there.

    BUILD.bazel names them in one list, APPLICATION_FILES, assigned once at
    the top of the file as a plain list of labels of this repository, and
    the `pin` filegroup's `srcs` is put together with `+` from that list
    among others. A file without the list gives none, which is right for a
    manifest that holds no file. None where the list cannot be read.

    This reads the build file as text, for a message in a checkout before
    anything is built. It is not what holds the build, because it cannot
    see what Bazel makes of the file: a `load` after the assignment binds
    the name again, to a list of the loaded file, and a macro named
    `filegroup` can leave labels out, and the check passes on both. What
    holds a line's file to the build is the pin's test under Bazel, whose
    --check reads the files it was given and fails on one that is missing.

    Of what the text can show: the list is read from that one assignment,
    and Bazel reads a build file to its end. `APPLICATION_FILES += [...]`,
    `APPLICATION_FILES.clear()`, a second assignment, an item assigned or a
    function that is handed the list all give the tests other files than
    the ones read here. So the name may stand in two places only: as the
    target of its assignment, and as one side of a `+`, which makes a new
    list and leaves this one alone.
    """

    def adds(node):
        """Whether an expression is the list, or sums put together with `+` of which one is."""
        if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
            return adds(node.left) or adds(node.right)
        return isinstance(node, ast.Name) and node.id == APPLICATION_FILES

    try:
        tree = ast.parse((directory / "BUILD.bazel").read_text())
    except SyntaxError:
        # build_changes says so.
        return None, []
    assigned = [node for node in tree.body if isinstance(node, ast.Assign) and any(isinstance(target, ast.Name) and target.id == APPLICATION_FILES for target in node.targets)]
    if not assigned:
        return set(), []
    problems = [f"BUILD.bazel line {node.lineno}: {APPLICATION_FILES} is assigned twice" for node in assigned[1:]]
    for parent in ast.walk(tree):
        for node in ast.iter_child_nodes(parent):
            if not (isinstance(node, ast.Name) and node.id == APPLICATION_FILES):
                continue
            target = isinstance(parent, ast.Assign) and parent in assigned and node in parent.targets
            added = isinstance(parent, ast.BinOp) and isinstance(parent.op, ast.Add)
            if not (target or added):
                problems.append(
                    f"BUILD.bazel line {node.lineno}: {APPLICATION_FILES} is used other than as a list that `+` adds to another: "
                    "the check reads it from its one assignment, and what changes it afterwards, or is handed it, gives the tests other files"
                )
    try:
        value = ast.literal_eval(assigned[0].value)
    except (ValueError, SyntaxError):
        value = None
    if not (isinstance(value, list) and all(isinstance(item, str) and LABEL.fullmatch(item) for item in value)):
        return None, problems + [f"BUILD.bazel line {assigned[0].lineno}: {APPLICATION_FILES} is not a plain list of labels of this repository, each `//package:file`"]
    taken = False
    for node in tree.body:
        call = node.value if isinstance(node, ast.Expr) and isinstance(node.value, ast.Call) else None
        if call and isinstance(call.func, ast.Name) and call.func.id == "filegroup":
            given = {keyword.arg: keyword.value for keyword in call.keywords}
            if isinstance(given.get("name"), ast.Constant) and given["name"].value == PIN_FILES and "srcs" in given:
                taken = adds(given["srcs"])
    if not taken:
        problems.append(f"BUILD.bazel: the `{PIN_FILES}` filegroup does not add {APPLICATION_FILES} to its `srcs`, so a test is not given the files the list names")
    return {"/".join(part for part in LABEL.fullmatch(item).groups() if part) for item in value}, problems


def check_application(directory, fields, application):
    """Problems with the application's files the manifest names. Each is held where it stands, outside the directory.

    A `replaces` file is the pinned commit's file: it has the recorded hash,
    and its licence line is the manifest's, as a pinned file's is. A
    `rebuilt` file is this repository's, built on a file of the commit whose
    hash is recorded: what the check holds of it is its notice and the
    comment that says it was changed (notice_problems). Nothing here needs
    the commit; --compare and --upstream read it.

    The files the lines name are exactly the files the pin's BUILD.bazel
    names in its list, as its text reads: a line whose file the list lacks
    is refused here, where the file is still at hand, and so is a file
    listed for no line. Whether Bazel gives a test those files is not seen
    here: the pin's test holds that (given_files).

    Each is the file of its name under the root the manifest's path ends
    in: one whose path leads elsewhere is refused and not read (led_astray).
    """
    root = directory.parent.parent
    given, problems = given_files(directory)
    named = {pathlib.PurePosixPath(local).as_posix() for kind in KINDS for local, _, _ in application[kind]}
    if given is not None:
        problems += [
            f"{name} is not among the files BUILD.bazel gives the check: {APPLICATION_FILES} names the file of every `replaces` and `rebuilt` line"
            for name in sorted(named - given)
        ]
        problems += [f"BUILD.bazel gives the check {name}, which no `replaces` or `rebuilt` line names" for name in sorted(given - named)]
    for kind in KINDS:
        for local, _, _ in application[kind]:
            leads = led_astray(directory, local)
            if leads:
                problems.append(f"{local} {ASTRAY} {leads}: a `replaces` or a `rebuilt` line names a file that stands in the repository under that name")
    for local, digest, upstream in application["replaces"]:
        file = root / local
        if led_astray(directory, local):
            continue
        if not file.is_file():
            problems.append(f"missing: {local}, which replaces {upstream}")
            continue
        data = file.read_bytes()
        if digest == "-":
            problems.append(f"no hash recorded: {local}")
        elif digest_of(data) != digest:
            problems.append(f"differs from the manifest: {local}, which replaces {upstream}")
        if not states(data[:4000], fields["licence"]):
            problems.append(f"not marked {fields['licence']}: {local}")
    for local, digest, upstream in application["rebuilt"]:
        file = root / local
        if digest == "-":
            problems.append(f"no hash recorded: {upstream}, on which {local} is built")
        if led_astray(directory, local):
            continue
        if not file.is_file():
            problems.append(f"missing: {local}, which is built on {upstream}")
            continue
        problems += notice_problems(local, file.read_bytes(), upstream, fields["licence"])
    return problems


def walk(directory):
    """Every path under `directory`, each as (path, kind), with nothing followed and nothing skipped.

    A directory that cannot be listed is an error, not an empty directory.
    """

    def stop(error):
        sys.exit(f"{error.filename} cannot be listed: {error.strerror}")

    for root, directories, files in os.walk(directory, onerror=stop, followlinks=False):
        for name in directories + files:
            path = pathlib.Path(root) / name
            if path.is_symlink():
                yield path, "link to a file" if path.is_file() else "link"
            elif path.is_dir():
                yield path, "directory"
            elif path.is_file():
                yield path, "file"
            else:
                yield path, "other"


def check_destinations(output, relatives):
    """Stops unless every copy can go where it is meant to. Nothing is written.

    No two copies may want the same place, or one a place below another.
    Nothing between the output and a copy may be a link, so that the paths
    compared for that are the places written, and none of them is outside the
    output or written through to somewhere else. Whatever else is on the way
    must be a directory this process may write to, and no copy may exist
    already, so that nothing is written through a file that is a link. The
    output itself may be reached through links.

    This is checked before anything is written. A directory someone else
    changes while the step runs is not defended against.
    """
    out = os.path.realpath(output)
    wanted = set()
    for relative in relatives:
        if relative in wanted:
            sys.exit(f"{output / relative} would be written twice")
        wanted.add(relative)
    for relative in relatives:
        copy = output / relative
        if any(parent in wanted for parent in relative.parents):
            sys.exit(f"{copy} would be written below another copy")
        for parent in list(relative.parents)[:-1]:
            if os.path.islink(output / parent):
                sys.exit(f"{output / parent} is a link; copies are written through directories only")
        if os.path.commonpath([out, os.path.realpath(copy.parent)]) != out:
            sys.exit(f"{copy} would be written outside {output}")
        if os.path.lexists(copy):
            sys.exit(f"{copy} is already there; copies are written where nothing is")
        for parent in copy.parents:
            if os.path.lexists(parent):
                if not os.path.isdir(parent):
                    sys.exit(f"{parent} is in the way of {copy}: it is not a directory")
                if not os.access(parent, os.W_OK | os.X_OK):
                    sys.exit(f"{parent} cannot be written to, so {copy} cannot be made")
                break


def apply_changes(directory, entries, changes, output, copies, files=None, sources=None, shared_only=False):
    """Copies of pinned files under `output`, patched as the manifest says and marked where changed.

    `copies` maps a pinned directory to the name of its copy under `output`,
    and `files` a pinned file to the path of its copy there. Everything is
    checked against the manifest on the way: a pinned file or a patch that
    does not have its recorded hash stops the build.

    Where the copies go is settled first (check_destinations), and `output` is
    not the pin. The files are then staged in a scratch directory under the
    names the pin gives them, and patched there: a patch sees the files of
    what the manifest says it applies to, and no others, wherever the copies
    are to go and whatever they are to be called. They reach `output` only
    when every patch has applied.

    So a request that is refused, for where it writes, what it reads or what
    it applies, leaves `output` as it was. Writing the finished copies out is
    not undone if it fails part-way, as on a disk that fills. It runs GNU
    patch, which the host must have.

    `sources` maps a pinned directory to another place its files are read
    from: an installed SDK's copy of that directory, for the NVIDIA build.
    Those files are the SDK's and are not held to the manifest's hashes; the
    patches still are, and a patch that does not fit them stops the build.
    `shared_only` leaves out the patches the manifest places in the pin's own
    directory, which are for the pin's copy alone.

    Returns how many files were copied, how many a patch changed, how many
    patches were applied, and the files read in place of pinned ones.
    """
    files, sources = files or {}, sources or {}
    root = directory.parent.parent
    pin, out = os.path.realpath(directory), os.path.realpath(output)
    if os.path.commonpath([pin, out]) in (pin, out):
        sys.exit(f"{output} and the pin {directory} contain one another; copies are written elsewhere")
    digests = dict(entries)
    own = pathlib.Path(os.path.abspath(directory)).relative_to(os.path.abspath(root)).as_posix() + "/"
    planned = []
    for source, name in copies.items():
        if not name or not inside(name) or not inside(source):
            sys.exit(f"--copy {source}={name}: both must be relative paths that do not leave their directory")
        prefix = source.rstrip("/") + "/"
        members = [entry for entry in digests if entry.startswith(prefix)]
        if not members:
            sys.exit(f"nothing is pinned under {source}")
        planned += [(entry, pathlib.PurePosixPath(name) / entry[len(prefix) :]) for entry in members]
    for entry, name in files.items():
        if not name or not inside(name) or not inside(entry):
            sys.exit(f"--file {entry}={name}: both must be relative paths that do not leave their directory")
        if entry not in digests:
            sys.exit(f"{entry} is not a pinned file")
        planned.append((entry, pathlib.PurePosixPath(name)))
    check_destinations(output, [relative for _, relative in planned])
    # A patch names a pinned file or directory once, so each file has one
    # copy: of two, only one would be patched.
    entries_planned = [entry for entry, _ in planned]
    for entry in entries_planned:
        if entries_planned.count(entry) > 1:
            sys.exit(f"{entry} would be copied to more than one place; what --copy and --file name overlaps")
    for source in sources:
        if not inside(source) or not any(entry.startswith(source.rstrip("/") + "/") for entry in entries_planned):
            sys.exit(f"--from {source}: none of the files being copied is pinned under it")
    with tempfile.TemporaryDirectory() as scratch:
        staged = pathlib.Path(scratch) / "staged"
        staged.mkdir()
        originals, read = {}, []
        for entry in entries_planned:
            elsewhere = next((source for source in sources if entry.startswith(source.rstrip("/") + "/")), None)
            if elsewhere is None:
                data = (directory / entry).read_bytes()
                if digest_of(data) != digests[entry]:
                    sys.exit(f"differs from the manifest: {entry}")
            else:
                installed = pathlib.Path(sources[elsewhere]) / entry[len(elsewhere.rstrip("/")) + 1 :]
                if not installed.is_file():
                    sys.exit(f"{installed} cannot be read: it is where {entry} was to be read from")
                data = installed.read_bytes()
                read.append(installed)
            (staged / entry).parent.mkdir(parents=True, exist_ok=True)
            (staged / entry).write_bytes(data)
            originals[entry] = data
        applied = 0
        for name, digest, target in changes["patch"]:
            # A patch for the pin's copy alone is one the manifest places in
            # the pin's directory. It is not an input of a build that leaves
            # it out, so it is passed over before it is read.
            if shared_only and name.startswith(own):
                continue
            file = root / name
            if not file.is_file() or digest_of(file.read_bytes()) != digest:
                sys.exit(f"differs from the manifest: {name}")
            # patch is run inside the scratch directory, so the patch is named in full.
            patch = os.path.abspath(file)
            # What a patch can reach is settled by where it is run, not by
            # reading it: GNU patch follows git's headers for copying and
            # renaming, and writes where they say, relative to where it was
            # started. A pinned file is patched as that file, in a directory
            # that holds nothing else. Anything else the manifest names is a
            # directory, patched from inside it with its a/ and b/ paths
            # stripped; only that directory's files are there. What a patch
            # adds, removes or turns into a link is refused below.
            alone = None
            if target in digests:
                staging = target in originals
                alone = staged.parent / "alone"
                where, arguments = alone, [pathlib.PurePosixPath(target).name, patch]
            else:
                staging = any(entry.startswith(target.rstrip("/") + "/") for entry in originals)
                where, arguments = staged / target, ["-p1", "-i", patch]
            if not staging:
                sys.exit(f"{name} applies to {target}, which is not being copied")
            if alone is not None:
                alone.mkdir()
                shutil.move(staged / target, alone / arguments[0])
            result = subprocess.run(
                ["patch", "--quiet", "--fuzz=0", "--no-backup-if-mismatch", *arguments], capture_output=True, text=True, cwd=where
            )
            if result.returncode != 0:
                sys.exit(f"{name} does not apply to {target} without fuzz:\n{result.stdout}{result.stderr}")
            if alone is not None:
                made = sorted(path.name for path, _ in walk(alone))
                if made != [arguments[0]] or (alone / arguments[0]).is_symlink() or not (alone / arguments[0]).is_file():
                    sys.exit(f"{name} applies to {target} and left {made}: a patch for one file changes that file and nothing else")
                shutil.move(alone / arguments[0], staged / target)
                alone.rmdir()
            applied += 1
        # A patch changes the copies and nothing else: it adds no file and
        # removes none, and a copy stays a file of its own, not a link.
        left = {path.relative_to(staged).as_posix() for path, kind in walk(staged) if kind != "directory"}
        for entry in sorted(left ^ set(originals)):
            sys.exit(f"a patch {'added' if entry in left else 'removed'} {entry}; the manifest lists every pinned file")
        for entry in originals:
            if (staged / entry).is_symlink() or not (staged / entry).is_file():
                sys.exit(f"a patch made {entry} something other than a file")
        changed = 0
        for entry, original in originals.items():
            data = (staged / entry).read_bytes()
            if data == original:
                continue
            if changes["notice"] is None:
                sys.exit("the manifest has no `notice` for the copies its patches change")
            first, newline, rest = data.partition(b"\n")
            if first != COMMENT_START or not newline:
                sys.exit(f"{entry} does not open with a line that only starts a comment, so the notice has nowhere to go")
            (staged / entry).write_bytes(changes["notice"].encode() + newline + rest)
            changed += 1
        for entry, relative in planned:
            (output / relative).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(staged / entry, output / relative)
    return len(originals), changed, applied, read


def verify_applied(directory, entries, changes, built, copies, **how):
    """Problems with copies a build produced: they must be exactly what apply_changes makes of the manifest.

    This is what catches a build that does something to the copies besides
    running --apply, which reading its build file cannot. Bytes are compared,
    so a copy may be reached through a link, as each is in a test's runfiles.
    A link to a directory is a problem: what lies behind it is not compared.
    So is a directory that cannot be listed.

    Where the copies are made of an installed SDK's files, those files may lie
    under the directory compared, as they do in a test's runfiles. The very
    files that were read are then not counted as copies; anything else beside
    them is.
    """
    problems = []
    with tempfile.TemporaryDirectory() as scratch:
        expected = pathlib.Path(scratch) / "expected"
        read = {os.path.abspath(file) for file in apply_changes(directory, entries, changes, expected, copies, **how)[3]}
        wanted = {file.relative_to(expected).as_posix(): file for file in expected.rglob("*") if file.is_file()}
        found = {}
        for file, kind in walk(built):
            name = file.relative_to(built).as_posix()
            if os.path.abspath(file) in read:
                continue
            if kind in ("file", "link to a file"):
                found[name] = file
            elif kind == "link":
                problems.append(f"{name} is a link to a directory or to nothing; --verify does not look behind it")
            elif kind == "other":
                problems.append(f"{name} is neither a file nor a directory")
        problems += [f"the build did not produce {name}" for name in sorted(set(wanted) - set(found))]
        problems += [f"the build produced {name}, which the manifest does not account for" for name in sorted(set(found) - set(wanted))]
        problems += [
            f"{name} is not what the manifest's patches make of the pinned file"
            for name in sorted(set(wanted) & set(found))
            if wanted[name].read_bytes() != found[name].read_bytes()
        ]
    return problems, len(wanted)


def pinned_commit(upstream, fields):
    """How a file of the pinned commit is read from a checkout: a function from its path to its bytes, or to None.

    Stops unless `upstream` is the top of a checkout's work tree and the
    checkout has the commit. A path is read from the commit's root, and git
    reads one from where it is started: in a directory below the top it
    would read another file, or none. The pin is the commit, which the
    manifest names by its full id: its tag named the commit in the checkout
    it was pinned from, and where this checkout's tag of that name points,
    or whether it has one, is not looked at. Replace refs and a grafts file
    are not followed, and a git command that fails stops the script
    (run_git).

    The function gives None for a path that is no regular file of the
    commit: one it does not have, a directory, a path that ends in `/`, a
    link, whose bytes are only where it points, or another repository. Its
    `link` says whether a path is a link there.
    """

    def git(*arguments, **how):
        return run_git(upstream, *arguments, **how)

    refuse_below_top(upstream, "The pinned commit is read from a checkout that is named by its root")
    _, status, said = git_ran(upstream, "cat-file", "-e", fields["commit"] + "^{commit}")
    if status != 0:
        sys.exit(
            f"{upstream} does not show commit {fields['commit']}, which is the pin, whatever {fields['tag']} names there: {said}. "
            f"If the checkout lacks the commit, `git -C {upstream} fetch origin {fields['commit']}` brings it"
        )

    def entry(name):
        """What the commit has at a path: ("file", its bytes), or ("link", None), ("directory", None) or (None, None)."""
        listed = git("ls-tree", "-z", fields["commit"], "--", name)[0]
        for record in listed.split(b"\0"):
            # `<mode> <type> <object>`, a tab, and the path.
            about, _, path = record.partition(b"\t")
            if path.decode("utf-8", "replace") == name and len(about.split()) == 3:
                mode, sort, identity = about.split()
                if sort == b"blob" and mode != b"120000":
                    return "file", git("cat-file", "blob", identity.decode())[0]
                return ("link" if sort == b"blob" else "directory"), None
        # A path that ends in a slash lists what is under it.
        return ("directory" if listed else None), None

    def show(name):
        return entry(name)[1]

    show.link = lambda name: entry(name)[0] == "link"
    return show


def absent(show, name, where):
    """How a path that is no regular file of the pinned commit is spoken of: `not in`, or `a link in`."""
    return f"a link in {where}, and no file" if show.link(name) else f"not in {where}"


def upstream_files(show, fields, entries):
    """Each listed file's bytes at the pinned commit of a checkout."""
    for name, _ in entries:
        data = show(name)
        if data is None:
            sys.exit(f"{name} is {absent(show, name, fields['commit'])}")
        yield name, data


def write_all(targets):
    """Write each of `targets`, as (file, bytes), or none of them, as far as a file system allows.

    A file that already holds its bytes is left as it is. For the others,
    what can be seen to be in the way is looked for before anything is
    written: a target that is a link or no file, one that cannot be
    written, a directory nothing can be made in. Then each new text is
    written to a file beside its target, in the same directory, so that a
    rename replaces the target whole. Such a file is made new: one of its
    name that is there already stops the script and is left as it is. Only
    when all of those are written is each renamed into place, in the order
    given. Until the renames begin, a failure leaves every target as it
    was. A rename that fails after others succeeded cannot be undone: the
    script says how many files were put in place and stops.

    Either way it then removes what it wrote beside the targets not put in
    place, and the directories it made that hold nothing. Where that fails
    too, as in a directory that has lost its write bit since the script
    looked at it, it names every file it could not remove, and every
    directory it made that is still there, with what the directory holds:
    one that holds a file it could not remove, one that holds a file put
    in place, one that is empty and cannot be removed. A directory it made
    that is gone when it comes to remove it is not there to name. The
    failure ends in a message and the count, like any other.
    """
    changed = []
    for file, data in targets:
        try:
            same = not file.is_symlink() and file.is_file() and file.read_bytes() == data
        except OSError as error:
            sys.exit(f"{file} cannot be read: {error.strerror}. --upstream has written nothing")
        if not same:
            changed.append((file, data))
    for file, _ in changed:
        if file.is_symlink() or (file.exists() and not file.is_file()):
            sys.exit(f"{file} is a link, or no file: --upstream writes files, and has written nothing")
        if file.exists() and not os.access(file, os.W_OK):
            sys.exit(f"{file} cannot be written: --upstream has written nothing")
        above = next(parent for parent in file.parents if parent.exists())
        if not above.is_dir() or not os.access(above, os.W_OK | os.X_OK):
            sys.exit(f"nothing can be written in {above}, where {file.name} goes: --upstream has written nothing")
    made, beside = [], []

    def taken_back(temporaries):
        """Removes these files written beside targets, and the directories made here that hold nothing. Returns what is left to say: each file it could not remove, and each directory made here that is still there."""
        left, stay = [], []
        for temporary in temporaries:
            try:
                temporary.unlink(missing_ok=True)
            except OSError as error:
                left.append(f"{temporary} ({error.strerror})")
        for parent in reversed(made):
            try:
                parent.rmdir()
            except FileNotFoundError:
                # Gone already, by another hand: a directory that is not there is not left behind.
                continue
            except OSError as error:
                # A directory made here that stays is named whatever keeps it, with what it holds: a file put in
                # place, a file named above, a directory named before it. One that holds nothing is named with why
                # it could not be removed.
                try:
                    holds = sorted(entry.name for entry in os.scandir(parent))
                except OSError:
                    holds = []
                stay.append(f"{parent} ({'which holds ' + ', '.join(holds) if holds else error.strerror})")
        said = ""
        if left:
            said += (
                f" It could not remove {len(left)} of the files it wrote beside its targets, which are still there: {', '.join(left)}. "
                "Remove them by hand: --check takes one in the pin's directory for a file the manifest does not list."
            )
        if stay:
            said += f" Directories it made are still there: {', '.join(stay)}."
        return said

    try:
        for file, data in changed:
            for parent in reversed([parent for parent in file.parents if not parent.exists()]):
                parent.mkdir()
                made.append(parent)
            temporary = file.with_name(f".{file.name}.upstream-{os.getpid()}")
            with open(temporary, "xb") as out:
                beside.append((temporary, file))
                out.write(data)
            if file.exists():
                shutil.copymode(file, temporary)
    except OSError as error:
        left = taken_back([temporary for temporary, _ in beside])
        sys.exit(f"cannot write beside {file}: {error}. --upstream has {'put no file in place' if left else 'written nothing'}.{left}")
    for index, (temporary, file) in enumerate(beside):
        try:
            os.replace(temporary, file)
        except OSError as error:
            left = taken_back([temporary for temporary, _ in beside[index:]])
            sys.exit(
                f"{file} could not be put in place: {error}. {index} of {len(beside)} files were, and the rest are as they were: "
                f"--check says which differ from the manifest, and --upstream can be run again.{left}"
            )


def compare(directory, show, fields, entries):
    return [
        f"differs from {PINNED}: {name}"
        for name, data in upstream_files(show, fields, entries)
        if not (directory / name).is_file() or (directory / name).read_bytes() != data
    ]


def from_upstream(directory, show, fields, application):
    """What --upstream makes of the application's lines: each with the hash the pinned commit gives it, and what to write.

    A `replaces` file is rewritten where it stands with the commit's bytes,
    so it has to be a file there already: --upstream makes none. A `rebuilt`
    file is this repository's and is left alone; its line gets the hash of
    its base. Stops on an upstream path that is no regular file of the
    commit. That no file is reached through a link is settled before this
    (refuse_links). Nothing is written here: the caller writes when
    everything has been read.

    Returns the lines, and the files to rewrite as (file, bytes).
    """
    root = directory.parent.parent
    lines, rewritten = {kind: [] for kind in KINDS}, []
    for kind in KINDS:
        for local, _, upstream in application[kind]:
            data = show(upstream)
            if data is None:
                sys.exit(f"{upstream} is {absent(show, upstream, fields['commit'])}: the manifest says {local} {'replaces' if kind == 'replaces' else 'is built on'} it")
            if kind == "replaces":
                file = root / local
                if not file.is_file():
                    sys.exit(f"{local} is not a file here: --upstream rewrites the file a `replaces` line names, and makes none")
                rewritten.append((file, data))
            lines[kind].append((local, digest_of(data), upstream))
    return lines, rewritten


def compare_application(directory, show, fields, application):
    """Problems with the application's files against the pinned commit, read from a checkout.

    Each upstream path a line names is a file of the commit. A `replaces`
    file is that file byte for byte. The hash a `rebuilt` line records is
    its base's there, and the file opens with its base's own first comment,
    unchanged: a notice that states the same licence in other words, or
    under another year, is not the one the base carries.
    """
    root = directory.parent.parent
    problems = []
    for kind in KINDS:
        for local, digest, upstream in application[kind]:
            data = show(upstream)
            file = root / local
            if data is None:
                problems.append(f"{absent(show, upstream, PINNED)}: {upstream}, which the manifest says {local} {'replaces' if kind == 'replaces' else 'is built on'}")
            elif led_astray(directory, local):
                # check_application says so, and the file it leads to is not read.
                continue
            elif kind == "replaces":
                if not file.is_file() or file.read_bytes() != data:
                    problems.append(f"differs from {PINNED}: {local}, which replaces {upstream}")
            else:
                if digest not in ("-", digest_of(data)):
                    problems.append(f"differs from {PINNED}: the hash recorded for {upstream}, on which {local} is built")
                base = opening_comments(upstream, data)
                ours = opening_comments(local, file.read_bytes()) if file.is_file() else None
                if base is None:
                    problems.append(f"{upstream} is the base of {local}, and the check does not know how a file of its kind writes a comment")
                elif not base:
                    problems.append(f"{upstream} opens with no comment at {PINNED}: {local} has no notice of its base's to keep")
                elif ours and ours[0] != base[0]:
                    problems.append(f"{local} does not open with the notice {upstream} has at {PINNED}, unchanged")
    return problems


# Where an installed SDK keeps what the repository keeps under these prefixes.
INSTALLED = (
    ("includes/", ("includes/", "sources/includes/")),
    ("src/utils/", ("sources/libs/",)),
    ("src/gst-utils/", ("sources/libs/",)),
    ("src/gst-plugins/", ("sources/gst-plugins/",)),
    ("src/apps/", ("sources/apps/",)),
)


def installed_copy(root, name):
    """An installed SDK's copy of a file of the repository: whether INSTALLED knows its directory, and the file or None."""
    for prefix, places in INSTALLED:
        if name.startswith(prefix):
            return True, next((root / (place + name[len(prefix) :]) for place in places if (root / (place + name[len(prefix) :])).is_file()), None)
    return False, None


def compare_installed(directory, roots, fields, entries, application):
    """Problems against the first installed SDK found, and a line saying what was done.

    The application's `replaces` files are compared with the SDK's, as the
    pinned files are. No `rebuilt` file's base is: the samples an SDK
    installs are not the pinned commit's throughout, and the manifest records
    the commit's. The SDK is one of the release the manifest's tag names.
    """
    root = next((root for root in roots if (root / "version").is_file()), None)
    if root is None:
        return [], "no installed SDK; not compared"
    version = ""
    for line in (root / "version").read_text(errors="replace").splitlines():
        if line.startswith("Version:"):
            version = line.split(":", 1)[1].strip()
    if "v" + version != fields["tag"]:
        return [], f"the SDK at {root} is {version or 'of unknown version'} and the pin was tagged {fields['tag']}; not compared"
    problems, compared = [], 0
    for name, _ in entries:
        known, installed = installed_copy(root, name)
        if not known:
            continue
        if installed is None:
            problems.append(f"not in the installed SDK: {name}")
        elif installed.read_bytes() != (directory / name).read_bytes():
            problems.append(f"differs from the installed SDK: {name}")
        compared += 1
    for local, _, upstream in application["replaces"]:
        known, installed = installed_copy(root, upstream)
        file = directory.parent.parent / local
        if not known:
            problems.append(f"{upstream} is under no directory the check knows an installed SDK to keep, so {local} is not compared")
            continue
        if led_astray(directory, local):
            # check_application says so, and the file it leads to is not read.
            continue
        if installed is None:
            problems.append(f"not in the installed SDK: {upstream}, which {local} replaces")
        elif not file.is_file() or installed.read_bytes() != file.read_bytes():
            problems.append(f"differs from the installed SDK: {local}, which replaces {upstream}")
        compared += 1
    return problems, f"{compared} files compared with the SDK at {root}"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--directory", type=pathlib.Path, default=pathlib.Path(__file__).parent.parent / "third_party/deepstream")
    parser.add_argument("--copy", action="append", default=[], metavar="PINNED=NAME", help="with --apply: a pinned directory and the name of its copy")
    parser.add_argument("--file", action="append", default=[], metavar="PINNED=PATH", help="with --apply: a pinned file and the path of its copy")
    parser.add_argument("--from", dest="sources", action="append", default=[], metavar="PINNED=DIR", help="with --apply: read a pinned directory's files from an installed SDK's copy of it")
    parser.add_argument("--shared-only", action="store_true", help="with --apply: leave out the patches kept in the pin's own directory")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--check", action="store_true", help="compare the tree with the manifest")
    mode.add_argument("--upstream", type=pathlib.Path, help="a checkout of the repository the manifest names, to copy from")
    mode.add_argument("--compare", type=pathlib.Path, help="such a checkout, to compare with and not write")
    mode.add_argument("--installed", type=pathlib.Path, nargs="+", help="installed SDK roots; the first that exists is compared")
    mode.add_argument("--apply", type=pathlib.Path, metavar="OUT", help="write patched copies of the --copy directories under OUT")
    mode.add_argument("--verify", type=pathlib.Path, metavar="BUILT", help="compare the copies under BUILT with what --apply would write")
    arguments = parser.parse_args()
    manifest = arguments.directory / "MANIFEST"
    if not manifest.is_file():
        sys.exit(f"No manifest at {manifest}")
    fields, entries, changes, comments, application = read_manifest(manifest)
    if arguments.apply or arguments.verify:
        pairs = [arguments.copy, arguments.file, arguments.sources]
        if any("=" not in item for items in pairs for item in items) or not (arguments.copy or arguments.file):
            sys.exit("--apply and --verify need --copy PINNED=NAME or --file PINNED=PATH; each option takes one pair")
        copies, files, sources = (dict(item.split("=", 1) for item in items) for items in pairs)
        if [len(copies), len(files), len(sources)] != [len(items) for items in pairs]:
            sys.exit("--copy, --file and --from name each pinned directory or file once")
        how = {"files": files, "sources": sources, "shared_only": arguments.shared_only}
    if arguments.apply:
        copied, changed, applied, _ = apply_changes(arguments.directory, entries, changes, arguments.apply, copies, **how)
        print(f"{copied} files copied, {changed} changed by {applied} patches and marked")
        return
    if arguments.verify:
        problems, compared = verify_applied(arguments.directory, entries, changes, arguments.verify, copies, **how)
        for problem in problems:
            print(problem, file=sys.stderr)
        if problems:
            sys.exit(f"{len(problems)} problems in {arguments.verify}")
        print(f"{compared} copies are what the manifest's patches make of the pinned files")
        return
    if arguments.upstream:
        refuse_links(arguments.directory, entries, application)
    show = pinned_commit(arguments.upstream or arguments.compare, fields) if arguments.upstream or arguments.compare else None
    if arguments.upstream:
        # Everything is read before anything is written: a path the commit does not have leaves the tree as it was.
        pinned = list(upstream_files(show, fields, entries))
        application, rewritten = from_upstream(arguments.directory, show, fields, application)
        entries = [(name, digest_of(data)) for name, data in pinned]
        root = arguments.directory.parent.parent
        changes["patch"] = [
            (name, digest_of((root / name).read_bytes()) if (root / name).is_file() else digest, target)
            for name, digest, target in changes["patch"]
        ]
        # The pinned files, the application's, and the manifest last: all of them, or none.
        written = manifest_text(fields, entries, changes, comments, application).encode()
        write_all([(arguments.directory / name, data) for name, data in pinned] + rewritten + [(manifest, written)])
    problems = check(arguments.directory, fields, entries) + check_changes(arguments.directory, entries, changes)
    problems += check_application(arguments.directory, fields, application)
    note = ""
    if arguments.compare:
        problems += compare(arguments.directory, show, fields, entries)
    if show:
        problems += compare_application(arguments.directory, show, fields, application)
    if arguments.installed:
        installed, note = compare_installed(arguments.directory, arguments.installed, fields, entries, application)
        problems += installed
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        sys.exit(f"{len(problems)} problems in {arguments.directory}")
    print(f"{len(entries)} files match {fields['repository']} at commit {fields['commit'][:12]}, pinned as {fields['tag']}")
    print(f"{len(changes['define'])} definitions and {len(changes['patch'])} patches are the ones the build files name")
    if any(application.values()):
        print(f"{len(application['replaces'])} files of the application are the commit's own and {len(application['rebuilt'])} are built on one and say so")
    if note:
        print(note)


if __name__ == "__main__":
    main()
