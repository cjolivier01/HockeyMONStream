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
reads the directory's BUILD.bazel: the definition lists in that file and the
patches it names must be the ones the manifest lists, no more and no fewer.
It cannot see what a rule's command does; --verify covers that. With
--upstream, every file the manifest lists is read from that checkout at the
pinned commit and written here, and the manifest's hashes are rewritten.
--compare reads the same files from a checkout and writes nothing: it fails
if the tree differs from the pinned commit. --installed does the same against
an installed SDK of the pinned version, whose `sources` directory is the same
text under other paths; an SDK of another version is reported and not compared.

--apply is what the build runs. It copies each pinned directory given with
--copy under OUT, applies the manifest's patches to the copies in the
manifest's order, each only if it has the recorded hash and with no fuzz, and
writes the manifest's notice into the first line of every copy a patch
changed. The patches are read from the manifest and from nowhere else. The
files are patched under their pinned names in a scratch directory, and the
copies reach OUT only when all of that has worked.
--verify BUILT does the same into a scratch directory and compares: the copies
a build produced must be exactly those, so a build that also does something
else to them fails.

To change the pin, edit `commit` and `tag` in MANIFEST and run with
--upstream. To add a file or a patch, add a line with `-` for its hash and do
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
ENTRY = re.compile(r"^([0-9a-f]{64}|-)  (\S+)$")
DEFINE = re.compile(r"^define (\S+)$")
PATCH = re.compile(r"^patch ([0-9a-f]{64}|-)  (\S+)  (\S+)$")
NOTICE = re.compile(r"^notice (\S.*)$")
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
DEFINITION_FLAG = re.compile(r"(?<![A-Za-z0-9_])-[DU](?=[A-Za-z_])")
BARE_FLAGS = ("-D", "-U", "-include", "-imacros")
# A string that names a patch, whatever it is called.
PATCH_NAME = re.compile(r"\.(patch|diff)\b")
PATCH_LABEL = re.compile(r"[\w/:.@-]+\.(patch|diff)")


def inside(name):
    return not name.startswith("/") and ".." not in pathlib.PurePosixPath(name).parts


def digest_of(data):
    return hashlib.sha256(data).hexdigest()


def read_manifest(path):
    """The manifest's fields, its file entries, what the build changes, and its comment lines.

    Files, and what a patch applies to, are named from the directory. Patches
    are named from the repository's root, since most of them are shared with
    the NVIDIA build and live elsewhere. Patches keep the manifest's order,
    which is the order they are applied in.
    """
    fields, entries, comments = {}, [], []
    changes = {"define": [], "patch": [], "notice": None}
    for number, line in enumerate(path.read_text().splitlines(), 1):
        if not line or line.startswith("#"):
            comments.append(line)
            continue
        key, _, value = line.partition(" ")
        if key in FIELDS and value:
            fields[key] = value.strip()
            continue
        define, patch, notice, entry = DEFINE.match(line), PATCH.match(line), NOTICE.match(line), ENTRY.match(line)
        if define:
            changes["define"].append(define.group(1))
        elif patch:
            changes["patch"].append((patch.group(2), patch.group(1), patch.group(3)))
        elif notice and changes["notice"] is None:
            changes["notice"] = notice.group(1)
        elif entry:
            entries.append((entry.group(2), entry.group(1)))
        else:
            sys.exit(f"{path}:{number}: not a field, a `define`, a `patch`, the `notice` or a `<sha256>  <path>` line")
    missing = [key for key in FIELDS if key not in fields]
    if missing:
        sys.exit(f"{path}: missing {', '.join(missing)}")
    for names in ([name for name, _ in entries], [name for name, _, _ in changes["patch"]], changes["define"]):
        if len(set(names)) != len(names):
            sys.exit(f"{path}: an entry is listed twice")
    paths = [name for name, _ in entries] + [name for name, _, _ in changes["patch"]] + [target for _, _, target in changes["patch"]]
    if not all(inside(name) for name in paths):
        sys.exit(f"{path}: paths must stay inside the repository")
    return fields, entries, changes, comments


def write_manifest(path, fields, entries, changes, comments):
    lines = [line for line in comments if line.startswith("#")]
    lines += [f"{key} {fields[key]}" for key in FIELDS]
    lines.append("")
    lines += [f"define {name}" for name in sorted(changes["define"])]
    if changes["notice"] is not None:
        lines.append(f"notice {changes['notice']}")
    lines += [f"patch {digest}  {name}  {target}" for name, digest, target in changes["patch"]]
    lines.append("")
    lines += [f"{digest}  {name}" for name, digest in sorted(entries)]
    path.write_text("\n".join(lines) + "\n")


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


def build_changes(directory):
    """The definitions BUILD.bazel sets and the patches it names, and what keeps the check from seeing more.

    The file is read as syntax, not as text, so quoting and layout do not
    matter. Definitions live in lists whose names end in _DEFINITIONS or
    _RENAMES, each assigned once as a plain list and used in one of two ways:
    as a target's `defines`, or in `["-D" + name for name in LIST]`. Anything
    else that could set a definition or apply a patch without the manifest
    knowing is refused: a list changed after it is assigned or used another
    way, a definition flag or a forced include written out, a patch named
    inside a longer string, a loaded macro.

    This holds the lists and the patch inputs to the manifest. It cannot see
    what a rule's command does; the copies a build produces are compared with
    what the manifest says by --verify.
    """
    try:
        tree = ast.parse((directory / "BUILD.bazel").read_text())
    except SyntaxError as error:
        return set(), set(), [f"BUILD.bazel cannot be read, at line {error.lineno}: the check cannot hold it to the manifest"]
    problems, lists = [], {}
    for node in tree.body:
        if isinstance(node, ast.AugAssign) and isinstance(node.target, ast.Name) and node.target.id.endswith(DEFINITION_LISTS):
            problems.append(f"BUILD.bazel line {node.lineno}: {node.target.id} is changed after it is assigned")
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
            problems.append(f"BUILD.bazel line {node.lineno}: {name} is assigned twice")
        elif isinstance(value, list) and all(isinstance(item, str) for item in value):
            lists[name] = value
        else:
            problems.append(f"BUILD.bazel line {node.lineno}: {name} is not a plain list of definitions")
    # The two uses of a list the check follows, by the node that names the list.
    followed, accepted, applied = set(), set(), set()
    for node in ast.walk(tree):
        if isinstance(node, ast.ListComp) and is_definition_flags(node, lists):
            accepted.add(id(node.elt.left))
            followed.add(id(node.generators[0].iter))
            applied.add(node.generators[0].iter.id)
        elif isinstance(node, ast.keyword) and node.arg in ("defines", "local_defines"):
            if isinstance(node.value, ast.Name) and node.value.id in lists:
                followed.add(id(node.value))
                applied.add(node.value.id)
            else:
                problems.append(f"BUILD.bazel line {node.value.lineno}: `{node.arg}` is not one of the definition lists")
    patches = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Call) and isinstance(node.func, ast.Name) and node.func.id == "load":
            problems.append(f"BUILD.bazel line {node.lineno}: a loaded macro can apply what the check cannot see")
        elif isinstance(node, ast.Name) and node.id in lists and isinstance(node.ctx, ast.Load) and id(node) not in followed:
            problems.append(f"BUILD.bazel line {node.lineno}: {node.id} is used in a way the check does not follow")
        elif isinstance(node, ast.Constant) and isinstance(node.value, str):
            written_out = DEFINITION_FLAG.search(node.value) or (node.value in BARE_FLAGS and id(node) not in accepted)
            if written_out:
                problems.append(f"BUILD.bazel line {node.lineno}: a definition flag outside the definition lists")
            if not PATCH_NAME.search(node.value):
                continue
            if not PATCH_LABEL.fullmatch(node.value):
                problems.append(f"BUILD.bazel line {node.lineno}: a patch named inside a longer string")
            elif node.value.startswith("//"):
                patches.add(node.value[2:].replace(":", "/"))
            else:
                patches.add((pathlib.PurePosixPath("third_party/deepstream") / node.value).as_posix())
    problems += [f"BUILD.bazel: {name} is not applied to any target" for name in sorted(set(lists) - applied)]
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
    problems += [f"BUILD.bazel names a patch the manifest does not list: {name}" for name in sorted(patches - listed)]
    problems += [f"the manifest lists a patch BUILD.bazel does not name: {name}" for name in sorted(listed - patches)]
    named = set(changes["define"])
    problems += [f"BUILD.bazel sets a definition the manifest does not list: {name}" for name in sorted(defines - named)]
    problems += [f"the manifest lists a definition BUILD.bazel does not set: {name}" for name in sorted(named - defines)]
    return problems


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
        found = SPDX.search(data[:4000].decode("utf-8", "replace"))
        if not found or found.group(1) != fields["licence"]:
            problems.append(f"not marked {fields['licence']}: {name}")
    for file in sorted(directory.rglob("*")):
        if not file.is_file():
            continue
        name = file.relative_to(directory).as_posix()
        # Patches are held to the manifest by check_changes.
        if name not in listed and name not in OURS and not name.startswith(PATCHES):
            problems.append(f"not in the manifest: {name}")
    return problems


# Lines by which a patch does more than change the text of a file that is
# there: git's headers for copying, renaming, creating, deleting and changing
# the kind of a file, and binary content. GNU patch follows them, and writes
# where they say. It also knows them behind leading spaces, tabs and X's, so
# they are looked for behind those too.
BEYOND_TEXT = re.compile(
    rb"[ \tX]*(copy from |copy to |rename from |rename to |new file mode |deleted file mode |old mode |new mode |"
    rb"similarity index |dissimilarity index |GIT binary patch|Binary files )"
)
# A unified hunk's header: how many lines of the old and of the new file follow.
HUNK = re.compile(rb"[ \tX]*@@ -\d+(?:,(\d+))? \+\d+(?:,(\d+))? @@")


def beyond_text(patch):
    """The first header of `patch` that does more than change text, or None.

    Headers stand between hunks. The lines of a hunk are the files' own text,
    which may say anything, so they are counted off and not read.
    """
    old = new = 0
    for line in patch.split(b"\n"):
        if old > 0 or new > 0:
            # A line taken out, a line put in, a note about the line before, or a line of both files.
            if line[:1] == b"-":
                old -= 1
            elif line[:1] == b"+":
                new -= 1
            elif line[:1] != b"\\":
                old, new = old - 1, new - 1
            continue
        hunk = HUNK.match(line)
        if hunk:
            old, new = (int(count) if count is not None else 1 for count in hunk.groups())
            continue
        header = BEYOND_TEXT.match(line)
        if header:
            return header.group(1).decode().strip()
    return None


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


def apply_changes(directory, entries, changes, output, copies):
    """Copies of pinned directories under `output`, patched as the manifest says and marked where changed.

    `copies` maps a pinned directory to the name of its copy under `output`.
    Everything is checked against the manifest on the way: a pinned file or a
    patch that does not have its recorded hash stops the build.

    Where the copies go is settled first (check_destinations), and `output` is
    not the pin. The files are then staged in a scratch directory under the
    names the pin gives them, and patched there: a patch sees the files of
    what the manifest says it applies to, and no others, wherever the copies
    are to go. They reach `output` only when every patch has applied.

    So a request that is refused, for where it writes, what it reads or what
    it applies, leaves `output` as it was. Writing the finished copies out is
    not undone if it fails part-way, as on a disk that fills. It runs GNU
    patch, which the host must have.
    """
    root = directory.parent.parent
    pin, out = os.path.realpath(directory), os.path.realpath(output)
    if os.path.commonpath([pin, out]) in (pin, out):
        sys.exit(f"{output} and the pin {directory} contain one another; copies are written elsewhere")
    pinned = {entry for entry, _ in entries}
    planned = []
    for source, name in copies.items():
        if not name or not inside(name) or not inside(source):
            sys.exit(f"--copy {source}={name}: both must be relative paths that do not leave their directory")
        prefix = source.rstrip("/") + "/"
        members = [(entry, digest) for entry, digest in entries if entry.startswith(prefix)]
        if not members:
            sys.exit(f"nothing is pinned under {source}")
        planned += [(entry, digest, pathlib.PurePosixPath(name) / entry[len(prefix) :]) for entry, digest in members]
    check_destinations(output, [relative for _, _, relative in planned])
    # A patch names a pinned file or directory once, so each file has one
    # copy: of two, only one would be patched.
    entries_planned = [entry for entry, _, _ in planned]
    for entry in entries_planned:
        if entries_planned.count(entry) > 1:
            sys.exit(f"{entry} would be copied to more than one place; the directories given with --copy overlap")
    with tempfile.TemporaryDirectory() as scratch:
        staged = pathlib.Path(scratch) / "staged"
        staged.mkdir()
        originals = {}
        for entry, digest, _ in planned:
            data = (directory / entry).read_bytes()
            if digest_of(data) != digest:
                sys.exit(f"differs from the manifest: {entry}")
            (staged / entry).parent.mkdir(parents=True, exist_ok=True)
            (staged / entry).write_bytes(data)
            originals[entry] = data
        for name, digest, target in changes["patch"]:
            file = root / name
            if not file.is_file() or digest_of(file.read_bytes()) != digest:
                sys.exit(f"differs from the manifest: {name}")
            beyond = beyond_text(file.read_bytes())
            if beyond:
                sys.exit(f"{name} has `{beyond}`: a patch here changes the text of files that are there and does nothing else")
            # patch is run inside the scratch directory, so the patch is named in full.
            patch = os.path.abspath(file)
            # A pinned file is patched as that file, in a directory that holds
            # nothing else: whatever the patch says, there is no other file
            # for it to reach. Anything else the manifest names is a
            # directory, patched from inside it with its a/ and b/ paths
            # stripped.
            alone = None
            if target in pinned:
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
        for entry, _, relative in planned:
            (output / relative).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(staged / entry, output / relative)
    return len(originals), changed


def verify_applied(directory, entries, changes, built, copies):
    """Problems with copies a build produced: they must be exactly what apply_changes makes of the manifest.

    This is what catches a build that does something to the copies besides
    running --apply, which reading its build file cannot. Bytes are compared,
    so a copy may be reached through a link, as each is in a test's runfiles.
    A link to a directory is a problem: what lies behind it is not compared.
    So is a directory that cannot be listed.
    """
    problems = []
    with tempfile.TemporaryDirectory() as scratch:
        expected = pathlib.Path(scratch) / "expected"
        apply_changes(directory, entries, changes, expected, copies)
        wanted = {file.relative_to(expected).as_posix(): file for file in expected.rglob("*") if file.is_file()}
        found = {}
        for file, kind in walk(built):
            name = file.relative_to(built).as_posix()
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


def upstream_files(upstream, fields, entries):
    """Each listed file's bytes at the pinned commit of a checkout."""

    def git(*arguments):
        return subprocess.run(["git", "-C", str(upstream), *arguments], capture_output=True)

    if git("cat-file", "-e", fields["commit"] + "^{commit}").returncode != 0:
        sys.exit(f"{upstream} does not have commit {fields['commit']}")
    tagged = git("rev-parse", "--verify", "--quiet", fields["tag"] + "^{commit}")
    if tagged.returncode != 0 or tagged.stdout.decode().strip() != fields["commit"]:
        sys.exit(f"in {upstream}, tag {fields['tag']} is not commit {fields['commit']}")
    for name, _ in entries:
        shown = git("show", f"{fields['commit']}:{name}")
        if shown.returncode != 0:
            sys.exit(f"{name} is not in {fields['commit']}")
        yield name, shown.stdout


def sync(directory, upstream, fields, entries):
    result = []
    for name, data in upstream_files(upstream, fields, entries):
        file = directory / name
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(data)
        result.append((name, digest_of(data)))
    return result


def compare(directory, upstream, fields, entries):
    return [
        f"differs from {fields['tag']}: {name}"
        for name, data in upstream_files(upstream, fields, entries)
        if not (directory / name).is_file() or (directory / name).read_bytes() != data
    ]


# Where an installed SDK keeps what the repository keeps under these prefixes.
INSTALLED = (
    ("includes/", ("includes/", "sources/includes/")),
    ("src/utils/", ("sources/libs/",)),
    ("src/gst-utils/", ("sources/libs/",)),
    ("src/gst-plugins/", ("sources/gst-plugins/",)),
)


def compare_installed(directory, roots, fields, entries):
    """Problems against the first installed SDK found, and a line saying what was done."""
    root = next((root for root in roots if (root / "version").is_file()), None)
    if root is None:
        return [], "no installed SDK; not compared"
    version = ""
    for line in (root / "version").read_text(errors="replace").splitlines():
        if line.startswith("Version:"):
            version = line.split(":", 1)[1].strip()
    if "v" + version != fields["tag"]:
        return [], f"the SDK at {root} is {version or 'of unknown version'} and the pin is {fields['tag']}; not compared"
    problems, compared = [], 0
    for name, _ in entries:
        for prefix, places in INSTALLED:
            if name.startswith(prefix):
                break
        else:
            continue
        installed = next((root / (place + name[len(prefix) :]) for place in places if (root / (place + name[len(prefix) :])).is_file()), None)
        if installed is None:
            problems.append(f"not in the installed SDK: {name}")
        elif installed.read_bytes() != (directory / name).read_bytes():
            problems.append(f"differs from the installed SDK: {name}")
        compared += 1
    return problems, f"{compared} files compared with the SDK at {root}"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--directory", type=pathlib.Path, default=pathlib.Path(__file__).parent.parent / "third_party/deepstream")
    parser.add_argument("--copy", action="append", default=[], metavar="PINNED=NAME", help="with --apply: a pinned directory and the name of its copy")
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
    fields, entries, changes, comments = read_manifest(manifest)
    if arguments.apply or arguments.verify:
        copies = dict(item.split("=", 1) for item in arguments.copy if "=" in item)
        if not copies or len(copies) != len(arguments.copy):
            sys.exit("--apply and --verify need --copy PINNED=NAME, once for each directory")
    if arguments.apply:
        copied, changed = apply_changes(arguments.directory, entries, changes, arguments.apply, copies)
        print(f"{copied} files copied, {changed} changed by {len(changes['patch'])} patches and marked")
        return
    if arguments.verify:
        problems, compared = verify_applied(arguments.directory, entries, changes, arguments.verify, copies)
        for problem in problems:
            print(problem, file=sys.stderr)
        if problems:
            sys.exit(f"{len(problems)} problems in {arguments.verify}")
        print(f"{compared} copies are what the manifest's patches make of the pinned files")
        return
    if arguments.upstream:
        entries = sync(arguments.directory, arguments.upstream, fields, entries)
        root = arguments.directory.parent.parent
        changes["patch"] = [
            (name, digest_of((root / name).read_bytes()) if (root / name).is_file() else digest, target)
            for name, digest, target in changes["patch"]
        ]
        write_manifest(manifest, fields, entries, changes, comments)
    problems = check(arguments.directory, fields, entries) + check_changes(arguments.directory, entries, changes)
    note = ""
    if arguments.compare:
        problems += compare(arguments.directory, arguments.compare, fields, entries)
    if arguments.installed:
        installed, note = compare_installed(arguments.directory, arguments.installed, fields, entries)
        problems += installed
    for problem in problems:
        print(problem, file=sys.stderr)
    if problems:
        sys.exit(f"{len(problems)} problems in {arguments.directory}")
    print(f"{len(entries)} files match {fields['repository']} at {fields['tag']} ({fields['commit'][:12]})")
    print(f"{len(changes['define'])} definitions and {len(changes['patch'])} patches are the ones BUILD.bazel names")
    if note:
        print(note)


if __name__ == "__main__":
    main()
