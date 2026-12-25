#!/usr/bin/env python3
"""application_residue.py counts each line of a file once, as the right one of its five kinds.

The test makes a small tree: a repository, a checkout of an upstream
repository whose pinned commit is tagged and which has moved on since, and
three earlier releases as directories. The repository's master holds a branch
as one commit, as this repository's does. The branch adds a file with text of
its own, edits it, moves it in a way git does not see and renames it; it adds
a file that is a release's and edits it, a file that is another named here,
one that came in whole, copies of its own files and of one master had before
it, and it removes a file. After the one commit master renames a file and,
in the same commit, makes three: one with text it takes from the renamed
file, one that is all text taken out of it, and one as a copy.

Every statement in them is ten tokens that begin with a name and end with a
number of its own. A run of ten tokens is then one statement, or holds the
end of one and the beginning of the next, so it is found only where that
statement is, or where the two follow each other, and each line of the
measured file is of the kind its statements were put in. Real code is not so
tidy: a line that ends in `;` shares a run with the nine tokens after it,
and is counted with them. The repositories are made with git, which the test
needs.
"""

import os
import pathlib
import subprocess
import sys
import tempfile

# The report's functions say what the script's row has to be. Bazel runs this file from a directory of links.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import sdk_provenance_report as report  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("application_residue.py")
# Git as the test and the script run it: with no configuration of the host's or the user's, an author of
# its own and one date, so that the repositories the test makes have the same commits every time.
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

NUMBERS = {}


def statements(*names):
    """One statement for each name, on one line: ten tokens, from a name to a number that no other statement has."""
    return " ".join(f"{name} = make(a, b) + {NUMBERS.setdefault(name, len(NUMBERS) + 1001)}" for name in names) + "\n"


def lines(*names):
    return "".join(statements(name) for name in names)


def respaced(text):
    """The same tokens with every line changed, as a reformatting leaves them: git sees no line of the file it was."""
    return text.replace(" = make(a, b) + ", "=make( a,b )+")


BASE = ["base_one", "base_two", "base_three", "base_four", "base_five", "base_six"]
# The file measured, line by line, with what each line is.
MEASURED = (
    "/* A comment is not code. */\n"  # 1
    + lines(*BASE)  # 2-7: six lines of one file of the pinned commit, its base; a release and two first versions have some too
    + "\n"  # 8
    + lines("other_one", "other_two")  # 9-10: in another file of the pinned commit
    + lines("other_three")  # 11: in two other files, and held by the first by name
    + statements("other_three", "other_four", "other_five")  # 12: held by the file that has all three
    + lines("header_one")  # 13: in a header of the pinned commit outside src/, and in release 1
    + lines("earlier_one", "earlier_two")  # 14-15: in releases 1 and 2; the file's first version has the first too
    + lines("earlier_three")  # 16: in release 3 alone
    + "// A comment between two lines.\n"  # 17
    + lines("earlier_four")  # 18: in release 1 alone
    + lines("first_one", "first_two")  # 19-20: in the file's own first version; the checkout gained the second after its tag
    + lines("moved_one")  # 21: in the first version of another file named
    + lines("written_one")  # 22: a later commit wrote it; a file that came in whole afterwards has it too
    + lines("gone_one")  # 23: in the file's own first version, though the history's last commit lacks it
    + lines("since_two")  # 24: nowhere but in the file, and in what the pinned commit has that is not a source
    + lines("whole_one")  # 25: in the first version of a file that is not named
    + statements("since_three", "earlier_five")  # 26: counted as earlier only, though it begins with text of another kind
    + statements("first_three", "since_four")  # 27: as the first commit's
    + statements("since_five", "base_seven")  # 28: as a later commit's
    + statements("earlier_six", "first_four")  # 29: as earlier only
    + statements("first_five", "base_eight")  # 30: as the first commit's
    + statements("earlier_seven", "base_nine")  # 31: as earlier only
    + statements("other_four", "base_two")  # 32: as text elsewhere in the pinned commit
    + statements("moved_two", "since_six")  # 33: as the first commit's, of the other file
    + statements("first_one", "moved_one")  # 34: as the first commit's, of the file's own
    + statements("since_eight", "other_five")  # 35: as a later commit's
    + lines("written_two")  # 36: a later commit wrote it, before the file was moved in a way git does not see
    + lines("dropped_one")  # 37: a file had it when it was added, and the history's last commit has no such text
    + lines("ancient_one")  # 38: a file had it before the history began
    + lines("moved_gone")  # 39: in the first version of another file named, though the history's last commit lacks it
    + statements("first_five", "whole_one")  # 40: as the first commit's, and not again for what a file that came in whole has of it
    + statements("since_thirteen", "base_three")  # 41: as a later commit's alone: what a first version has of it is its base's text
    + lines("late_one")  # 42: in the first version of a file master made after the history, which gives no file a first version
)
# One statement of the pinned commit's, which is too little for a row of the report; and none.
SMALL = lines("base_two", "since_nine", "since_ten")
ALONE = lines("since_eleven", "since_twelve")
# The upstream repository at its pinned commit. The measured file's base has four lines it does not.
UPSTREAM = {
    "src/apps/sample/sample.c": lines(*BASE, "theirs_one", "theirs_two", "theirs_three", "theirs_four", "base_seven", "base_eight", "base_nine"),
    "src/apps/other/other.c": lines("base_one", "base_two", "theirs_five", "other_one", "other_two", "other_three"),
    "src/apps/third/third.c": lines("other_three", "other_four", "other_five"),
    "includes/public.h": lines("header_one"),
    "README.md": lines("since_two"),
}
# What the checkout gains after the tag: nothing of it is the pinned commit's.
LATER = {"src/apps/sample/later.c": lines("first_two", "since_two")}
RELEASES = {
    "1.0.0": lines("base_one", "earlier_one", "earlier_two", "earlier_four", "earlier_five", "earlier_six", "header_one"),
    "2.0.0": lines("earlier_one", "earlier_two", "earlier_seven"),
    "3.0.0": lines("earlier_three"),
}
# The repository's branch, commit by commit: the files each leaves, and None for one it removes.
FIRST = lines("earlier_one", "base_three", "first_one", "first_two", "first_three", "first_four", "first_five")
SECOND = lines("moved_one", "moved_two", "base_four")
ORIGIN = lines(*(f"origin_{digit}" for digit in "0123456789"))
# Two copies of that file, which stays: git scores the first at eight tenths and the second near a half.
THICK = lines(*(f"origin_{digit}" for digit in "012345678"), "thick_0", "thick_1")
THIN = lines(*(f"origin_{digit}" for digit in "012345"), *(f"thinly_{digit}" for digit in "01234"))
# What master had before the branch left it, and a file the branch makes as a copy of that.
ANCIENT = lines("ancient_one", "ancient_two", "ancient_three", "ancient_four")
LIKEOLD = lines("ancient_two", "ancient_three", "ancient_four", "likeold_one")
# Its first line is one of a file that went, respaced, so that git does not take it for that file renamed.
TWIN = respaced(lines("twin_a_one")) + lines("twin_new")
BRANCH = [
    (
        "files taken from a release, some with text of their own",
        {
            "src/app/src/first.c": FIRST + lines("gone_one"),
            "src/app/second.cpp": SECOND + lines("moved_gone"),
            "src/app/taken.cpp": RELEASES["1.0.0"],
            "src/app/origin.cpp": ORIGIN,
            "src/app/dropped.cpp": lines("dropped_one"),
            "src/app/a/twin.c": lines("twin_a_one", "twin_a_two"),
            "src/app/b/twin.c": lines("twin_b_one", "twin_b_two"),
        },
    ),
    (
        "three of them edited",
        {"src/app/src/first.c": FIRST + lines("written_one", "written_two"), "src/app/second.cpp": SECOND, "src/app/taken.cpp": RELEASES["1.0.0"] + lines("written_three")},
    ),
    ("a C source made a C++ one and reformatted", {"src/app/src/first.c": None, "src/app/first.cpp": respaced(FIRST + lines("written_one", "written_two"))}),
    ("the file renamed", {"src/app/first.cpp": None, "src/app/moved.cpp": respaced(FIRST + lines("written_one", "written_two"))}),
    ("a file that came in whole, and one that went", {"src/app/whole.cpp": lines("written_one", "whole_one"), "src/app/dropped.cpp": None}),
    ("three copies", {"src/app/thick.cpp": THICK, "src/app/thin.cpp": THIN, "src/app/likeold.cpp": LIKEOLD}),
    ("two files of one name and kind go and one comes", {"src/app/a/twin.c": None, "src/app/b/twin.c": None, "src/app/twin.cpp": TWIN}),
]
# What master does after the one commit, all in one commit. It renames the measured file and takes its last
# statement out. It makes a file of two statements of its own and four the renamed file had just before, under
# its old name: the first of the four runs on from a statement of the file's own, so its tokens are in runs of
# both. It makes a file of the statement it took out, and one as a copy of another file.
LATE = lines("late_one", "late_two", "first_four", "first_five", "written_one", "written_two")
SPLIT = lines("written_two")
AFTERCOPY = SECOND + lines("after_one")
# The copy as it is measured: with a line written since, which ends in a statement the copy carried in.
COPY_NOW = AFTERCOPY + statements("since_fourteen", "base_four")
MASTER = {
    "src/app/moved.cpp": None,
    "src/app/measured.cpp": respaced(FIRST + lines("written_one")),
    "src/app/late.cpp": LATE,
    "src/app/split.cpp": SPLIT,
    "src/app/aftercopy.cpp": AFTERCOPY,
}


def git(where, *arguments):
    return subprocess.run(["git", "-C", str(where), *arguments], check=True, capture_output=True, text=True).stdout


def write(root, files):
    for name, text in files.items():
        if text is None:
            (root / name).unlink()
        else:
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            (root / name).write_text(text)


def commit(where, message, files=None):
    write(where, files or {})
    if not (where / ".git").exists():
        git(where, "init", "--quiet", "--initial-branch=master")
    git(where, "add", ".")
    git(where, "commit", "--quiet", "--message", message)
    return git(where, "rev-parse", "HEAD").strip()


def make(scratch):
    """The tree: the repository, the checkout, the earlier releases.

    Returns what the script is told, the pinned release as the report reads it from a directory, the pinned commit,
    the commits of the repository's branch, the one commit that holds them on master, and the one after it.
    """
    checkout = scratch / "checkout"
    write(checkout, UPSTREAM)
    release = report.read_release(checkout)
    # A link at the pinned commit is a file whose text is where it points: the script does not read it as a source.
    (checkout / "src/apps/sample/link.c").symlink_to("sample.c")
    pinned = commit(checkout, "the release")
    git(checkout, "tag", "v4.0.0")
    (checkout / "src/apps/sample/link.c").unlink()
    commit(checkout, "later", LATER)
    earlier = []
    for version, text in RELEASES.items():
        write(scratch / version, {"version": f"Version: {version}\n", "sources/apps/sample.c": text})
        earlier += ["--earlier", str(scratch / version / "sources")]
    root = scratch / "repository"
    fork = commit(root, "where the branch leaves master", {"src/old/ancient.cpp": ANCIENT})
    git(root, "checkout", "--quiet", "-b", "branch")
    branch = [commit(root, message, files) for message, files in BRANCH]
    # Master holds the branch as one commit: its tree, on the commit the branch left.
    squash = git(root, "commit-tree", branch[-1] + "^{tree}", "-p", fork, "-m", "the branch as one commit").strip()
    git(root, "checkout", "--quiet", "master")
    git(root, "reset", "--quiet", "--hard", squash)
    # A commit that changes nothing has the same tree: the one that holds the branch is the oldest with it.
    git(root, "commit", "--quiet", "--allow-empty", "--message", "nothing")
    after = commit(root, "a rename and a file after it", MASTER)
    manifest = f"repository https://example.invalid/sdk\ntag v4.0.0\ncommit {pinned}\nlicence Apache-2.0\n"
    measured = {"src/app/measured.cpp": MEASURED, "src/app/aftercopy.cpp": COPY_NOW, "src/app/small.cpp": SMALL, "src/app/alone.cpp": ALONE}
    write(root, {"third_party/deepstream/MANIFEST": manifest, **measured})
    return root, checkout, earlier, release, pinned, branch, squash, after


def run(*arguments):
    result = subprocess.run([sys.executable, str(SCRIPT), *arguments], capture_output=True, text=True)
    return result.returncode, result.stdout + result.stderr


def row(name, text, release, counts, base=None):
    """The row the script has to print for a file: the base and the two shares are the report's own."""
    ours = report.runs_of(text)
    shared, _ = report.shared_with(ours, release)
    best = report.closest(shared, ours, release)
    if best is None:
        return f"| `{name}` | {report.line_count(text)} | none | 0% | 0% | {counts} |"
    named = base or f"`{best[0]}`"
    return f"| `{name}` | {report.line_count(text)} | {named} | {best[1] / len(ours):.0%} | {best[1] / len(release['runs'][best[0]]):.0%} | {counts} |"


def main():
    failures = []
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        root, checkout, earlier, release, pinned, (taken, edited, unseen, renamed, whole, copied, twins), squash, after = make(scratch)
        told = ["--root", str(root), "--history", twins, *earlier]
        files = [f"src/app/{name}.cpp" for name in ("measured", "second", "taken", "late", "split", "thick", "thin", "likeold", "aftercopy", "twin", "small", "alone")]
        status, output = run("--upstream", str(checkout), *told, *files)
        # The fixture is what the cases below take it for: one file of the pinned commit is close enough for a
        # row of the report and has runs the measured file lacks, so the two shares differ.
        ours = report.runs_of(MEASURED)
        best = report.closest(report.shared_with(ours, release)[0], ours, release)
        if best[0] != "src/apps/sample/sample.c" or not best[2] or len(ours) == len(release["runs"][best[0]]):
            failures.append(f"the test's own tree is not what its cases take it for: {best}")
        thin = "which makes no row of the report"
        expected = [
            f"Against https://example.invalid/sdk at v4.0.0 ({pinned[:12]}): 4 source files.",
            "Earlier releases: 1.0.0 (1 source files), 2.0.0 (1 source files), 3.0.0 (1 source files).",
            f"History: {twins[:12]}, which {squash[:12]} holds as one commit; its commits added 12 source files.",
            "| File | Lines | Its base at `v4.0.0` | Of ours | Of theirs | In the base | Elsewhere in 4.0 | Earlier only | First commit | Later commits |",
            row("src/app/measured.cpp", MEASURED, release, "6 | 6 | 7 | 10 | 10"),
            row("src/app/second.cpp", SECOND, release, "1 | 0 | 0 | 2 | 0", f"`src/apps/sample/sample.c`, {thin}"),
            row("src/app/taken.cpp", RELEASES["1.0.0"] + lines("written_three"), release, "1 | 1 | 5 | 0 | 1", f"`includes/public.h`, {thin}"),
            row("src/app/late.cpp", LATE, release, "0 | 0 | 0 | 4 | 2"),
            row("src/app/split.cpp", SPLIT, release, "0 | 0 | 0 | 0 | 1"),
            row("src/app/thick.cpp", THICK, release, "0 | 0 | 0 | 11 | 0"),
            row("src/app/thin.cpp", THIN, release, "0 | 0 | 0 | 11 | 0"),
            row("src/app/likeold.cpp", LIKEOLD, release, "0 | 0 | 0 | 4 | 0"),
            row("src/app/aftercopy.cpp", COPY_NOW, release, "1 | 0 | 0 | 3 | 1", f"`src/apps/sample/sample.c`, {thin}"),
            row("src/app/twin.cpp", TWIN, release, "0 | 0 | 0 | 2 | 0"),
            row("src/app/small.cpp", SMALL, release, "1 | 0 | 0 | 0 | 2", f"`src/apps/other/other.c`, {thin}"),
            row("src/app/alone.cpp", ALONE, release, "0 | 0 | 0 | 0 | 2"),
            "| **12 files** | **98** | | | | **10** | **7** | **12** | **47** | **19** |",
            # The measured file: found through a rename on master, the one commit, a rename on the branch and a move git does not see.
            f"- `src/app/measured.cpp`: first committed by {taken[:9]} as `src/app/src/first.c`",
            "  - elsewhere in 4.0, 6 lines: 9-11 (src/apps/other/other.c), 12 (src/apps/third/third.c), 13 (includes/public.h), 32 (src/apps/third/third.c)",
            "  - earlier only, 7 lines, 1 of them with a token of the file's first version: 14-15 (1.0.0, 2.0.0), 16 (3.0.0), 18 (1.0.0), 26 (1.0.0), 29 (1.0.0), 31 (2.0.0)",
            "  - first commit, in its own first version, 7 lines: 19-20, 23, 27, 30, 34, 40",
            "  - first commit, in another named file's first version, 3 lines: 21 (src/app/second.cpp), 33 (src/app/second.cpp), 39 (src/app/second.cpp)",
            # The upper bound is the first commit's ten lines, whatever the history's last tree has of them, and the two it alone
            # counts: a later commit's lines with later text that a file added whole has. Line 40 is counted once, and line 41 not.
            "  - by the upper bound alone, 2 lines, which makes it 12: 22, 25",
            f"- `src/app/second.cpp`: first committed by {taken[:9]} as `src/app/second.cpp`",
            "  - first commit, in its own first version, 2 lines: 1-2",
            # A release's file when it was first committed, and edited since: none of it is residue.
            f"- `src/app/taken.cpp`: first committed by {taken[:9]} as `src/app/taken.cpp`, which is the file of DeepStream 1.0.0 byte for byte",
            "  - elsewhere in 4.0, 1 lines: 1 (src/apps/other/other.c)",
            "  - earlier only, 5 lines, 5 of them with a token of the file's first version: 2-3 (1.0.0, 2.0.0), 4-6 (1.0.0)",
            # Made on master after the one commit: its first version is as that commit has it, less what the commit
            # carried in from another named file as that file stood just before, under the name it had then. Of
            # the carried lines, 4 is in the measured file's first version, and 5 and 6 a later commit wrote there.
            f"- `src/app/late.cpp`: first committed by {after[:9]} as `src/app/late.cpp`, outside the history",
            "  - first commit, in its own first version, 3 lines: 1-3",
            "  - first commit, in another named file's first version, 1 lines: 4 (src/app/measured.cpp)",
            "  - later commits', with text its first commit carried in from another named file, 2 lines: 5-6",
            "  - by the upper bound alone, 1 lines, which makes it 5: 5",
            # All of this one is text the commit took out of the measured file: none of it is the file's own.
            f"- `src/app/split.cpp`: first committed by {after[:9]} as `src/app/split.cpp`, outside the history",
            "  - later commits', with text its first commit carried in from another named file, 1 lines: 1",
            # A copy begins where it was made, however much of it is the file it was copied from.
            f"- `src/app/thick.cpp`: first committed by {copied[:9]} as `src/app/thick.cpp`",
            f"- `src/app/thin.cpp`: first committed by {copied[:9]} as `src/app/thin.cpp`",
            "  - first commit, in its own first version, 11 lines: 1-11",
            "  - by the upper bound alone, 0 lines, which makes it 11: none",
            # A copy of a file master had before the branch came with the branch: the one commit holds it, and it began there.
            f"- `src/app/likeold.cpp`: first committed by {copied[:9]} as `src/app/likeold.cpp`",
            "  - first commit, in its own first version, 4 lines: 1-4",
            # A copy master made after the one commit began there, though the file it was copied from did not: what
            # it copied is that file's text, and the line it added is its own. The line written since is a later
            # commit's, and not one of carried text for the statement of its base's that it ends in.
            f"- `src/app/aftercopy.cpp`: first committed by {after[:9]} as `src/app/aftercopy.cpp`, outside the history",
            "  - first commit, in its own first version, 1 lines: 4",
            "  - first commit, in another named file's first version, 2 lines: 1-2 (src/app/second.cpp)",
            "  - later commits', with text its first commit carried in from another named file, 0 lines: none",
            "  - by the upper bound alone, 0 lines, which makes it 3: none",
            # Two files of the name went: neither is where this one was.
            f"- `src/app/twin.cpp`: first committed by {twins[:9]} as `src/app/twin.cpp`",
            "- `src/app/small.cpp`: not in HEAD's history: it has no first version of its own",
            "- `src/app/alone.cpp`: not in HEAD's history: it has no first version of its own",
            "  - elsewhere in 4.0, 0 lines: none",
            "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
            "  - first commit, in its own first version, 0 lines: none",
            "  - first commit, in another named file's first version, 0 lines: none",
            "  - by the upper bound alone, 0 lines, which makes it 0: none",
        ]
        if status != 0:
            failures.append(f"the script failed on a tree it should measure:\n{output}")
        failures += [f"the script did not print `{line}`:\n{output}" for line in expected if line not in output.splitlines()]
        # The releases are told apart by the versions they state, in whatever order they are named.
        status, again = run("--upstream", str(checkout), "--root", str(root), "--history", twins, *earlier[4:], *earlier[:4], *files)
        if status != 0 or again != output:
            failures.append(f"the earlier releases named in another order gave another answer:\n{again}")
        # With no history named the script takes the tag that keeps this repository's, and says how to get it
        # where the tag is not there.
        status, again = run("--upstream", str(checkout), "--root", str(root), *earlier, *files)
        hint = "`git fetch origin tag history/pre-squash-pull-2` brings the history the default names"
        if status == 0 or "does not have commit history/pre-squash-pull-2" not in again or hint not in again:
            failures.append(f"a repository without the tag: not refused with the tag's name and how to fetch it:\n{again}")
        git(root, "tag", "history/pre-squash-pull-2", twins)
        status, again = run("--upstream", str(checkout), "--root", str(root), *earlier, *files)
        if status != 0 or again != output:
            failures.append(f"with no history named, the tag was not taken for it:\n{again}")
        # A file's first-commit lines can be another file's only if that file is named with it.
        status, output = run("--upstream", str(checkout), *told, files[0])
        expected = [
            row("src/app/measured.cpp", MEASURED, release, "6 | 6 | 7 | 7 | 13"),
            "  - first commit, in another named file's first version, 0 lines: none",
            "  - by the upper bound alone, 4 lines, which makes it 11: 21-22, 25, 33",
        ]
        failures += [f"named by itself, the measured file did not give `{line}`:\n{output}" for line in expected if status != 0 or line not in output.splitlines()]
        # In place of the pinned commit, sources in a directory: the pinned commit's src/ alone, as an
        # installed SDK has it. The line that only a header outside src/ has is then in an earlier release only.
        write(scratch / "installed", {"version": "Version: 4.0.0\n", **{"sources/" + name[4:]: text for name, text in UPSTREAM.items() if name.startswith("src/")}})
        status, output = run("--sdk-sources", str(scratch / "installed/sources"), *told, *files)
        wanted = "| `src/app/measured.cpp` | 42 | `apps/sample/sample.c` |"
        if status != 0 or not any(line.startswith(wanted) and line.endswith("| 6 | 5 | 8 | 10 | 10 |") for line in output.splitlines()) or "13-15 (1.0.0, 2.0.0)" in output or "13 (1.0.0)" not in output:
            failures.append(f"sources in a directory were not measured against in place of the pinned commit:\n{output}")
        # A checkout whose tag was moved: the manifest names a commit, and the tag has to be that commit.
        elsewhere = scratch / "moved"
        subprocess.run(["git", "clone", "--quiet", str(checkout), str(elsewhere)], check=True, capture_output=True)
        git(elsewhere, "tag", "--force", "v4.0.0", "HEAD")
        outside = ["--root", str(root), *earlier]
        refused = [
            ("a checkout whose tag is another commit", ["--upstream", str(elsewhere), *told, files[0]], "tag v4.0.0 is not commit"),
            ("a file that is not there", ["--upstream", str(checkout), *told, "src/app/missing.cpp"], "No file src/app/missing.cpp under"),
            ("a history the repository does not have", ["--upstream", str(checkout), "--history", "1" * 40, *outside, files[0]], f"does not have commit {'1' * 40}"),
            (
                "a history whose last tree master does not hold as one commit",
                ["--upstream", str(checkout), "--history", copied, *outside, files[0]],
                f"No commit that HEAD reaches has the tree of {copied}",
            ),
            (
                "an earlier release that is the pinned one",
                ["--upstream", str(checkout), *told, "--earlier", str(scratch / "installed/sources"), files[0]],
                "Each release --earlier names has to be earlier than the one the report is against",
            ),
            ("neither a checkout nor sources", [*told, files[0]], "one of the arguments --upstream --sdk-sources is required"),
        ]
        for name, arguments, message in refused:
            status, output = run(*arguments)
            if status == 0 or message not in output:
                failures.append(f"{name}: not refused with `{message}`:\n{output}")
    for failure in failures:
        print(failure, file=sys.stderr)
    if failures:
        sys.exit(1)
    print(
        "twelve files' lines are counted once each, as their base's text, text elsewhere in the pinned commit, earlier only, the first "
        "commit's or a later one's, against a pinned commit, three earlier releases and a branch that master holds as one commit; "
        f"each base and its shares are the report's; {len(refused)} requests are refused"
    )


if __name__ == "__main__":
    main()
