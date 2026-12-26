#!/usr/bin/env python3
"""Say where the code of an application file is also found, line by line.

The application shares code with the samples of NVIDIA's DeepStream SDK. A
file that is to be replaced by, or rebuilt on, the file DeepStream publishes
under Apache-2.0 has five kinds of code line, and this script counts them:

- **In the base**: every token of the line is in a run that the file's base
  has. The base of a file that third_party/deepstream/MANIFEST holds to the
  pinned commit is the file its `replaces` or `rebuilt` line names. The
  base of any other file is its closest file at the pinned commit, the one
  such a line would name.
- **Elsewhere in 9.2**, named for the pinned release: every token is in a
  run that a file of the pinned commit has, and one is in no run of the base.
- **Earlier only**: a token is in a run that an earlier release has and no
  file of the pinned commit has.
- **First commit**: a token is in no release, and a run that holds it was in
  the file's own first version in this repository's history, or in the
  first version of another of the files measured with it. This is the
  residue. The history cannot show such text being written, except in a
  file that began as a copy, where it can show a line being written in the
  file that was copied. A line is of this kind when one token of it is, so
  such a line can also hold text that a later commit wrote: the list is
  larger than what the first commits wrote. A file that began outside the
  history, as one master made after it, is measured from the commit where
  it began, less what that commit carried in from another measured file:
  that is the other file's text.
- **Later commits**: the rest. No release has the text, and a commit after
  the file's first one wrote it.

A run is ten consecutive code tokens, comments removed and string contents
emptied: the measure of scripts/sdk_provenance_report.py, whose tokenizer,
runs and choice of the closest file this script imports, so that the two
cannot disagree. A token is in a run when one of the ten runs that hold it is
that run. A line with tokens of several kinds counts once, as the first of
earlier only, first commit, later commits, elsewhere, in the base. Blank
lines and comments are not counted.

Runs do not tell a short line by itself. A line of fewer than ten tokens is
known only with its neighbours, so one that a later commit wrote beside it
makes a line of the first version look like a later commit's. A line the
runs give to a later commit is therefore looked at whole, all its tokens as
one line, where an alignment of the file with its first version pairs it
with an equal line: the first version's code lines and the file's are
aligned as a diff aligns them, no line left out for being frequent. Such a
line is taken to stand where the first version had it. It is then counted as
its base's when the base has that whole line, as text elsewhere in the
pinned commit or of an earlier release when one of those has it, and
otherwise as the first commit's. These lines are listed. Three things this
cannot tell. Of two equal lines the alignment can pair one that a later
commit wrote and leave the first version's own unpaired. A whole line is its
code tokens with string contents emptied, as a run is, so a line counted
this way as a release's can differ from the release's inside a string. And
only a line that the runs give to a later commit is looked at whole. A line
of the first version that is no longer where it was is not told this way: a
line as short as `}` is a line of every file, and only its place says whose
it is. Where such a line is, whole, a line of the file's own first version
and of no release, it is listed with the upper bound below.

A configuration file, by its suffix .yaml, .yml or .txt, is measured by the
line where a source is by the run: a line with its comment lines and blank
lines left out and its white space collapsed is in the base, elsewhere in
the pinned commit, in an earlier release only, in a first version or in none
of them, against the configuration files of the pinned commit, of the
earlier releases and of the history. Its base is the one the manifest
records, or the configuration file of the pinned commit that has the most
of its lines. A file of any other kind is refused by name: nothing is
measured as what it is not.

For each file it prints a row: the file's lines, its base, the share of its
runs the base has and the share of the base's runs it has, and the five
counts. Where the base is the one the manifest records the row says so, and
names the closest file where that is another. Then, for each file, where its
first version is and the lines outside its base: for text elsewhere in 9.2
the file that holds most of the line, for earlier only the releases, and the
first-commit lines by whether the file's own first version has them or
another measured file's. Then the lines that were counted by the whole line,
each with what it was counted as. For a file that began outside the history,
the later commits' lines whose text its first commit carried in from another
measured file. Then the lines that only an upper bound counts. A later
commit wrote them, and a run of their text is also in the first version of
some file the history added, whatever the file is: text does get copied out
of a file into a new one. Or the line is, whole, a line of the file's own
first version that no release has, and it stands elsewhere than that version
had it. These are given apart and are not residue. The upper bound is the
first-commit lines and these.

Last comes the second list: what those lists cannot hold. The measure
empties string literals and leaves comments out. So a line of a first
version that differs from a release's only inside a string is counted as the
release's, and a comment is not counted at all. The second list reads the
same files with strings and comments kept, as runs of tokens: code tokens,
each literal whole, each word of a comment. A run stands in a text that has
those tokens next to each other, wherever either breaks its lines. It looks
for the first version's text that no source of the pinned commit or of an
earlier release has, in two units.

- A line of the file as it is, which is listed when it stands in the first
  version and in no release: as a line that differs from a release's only
  inside a string, with that release's line named; as a line whose code is a
  release's and whose comment is not; as another code line; or as a comment
  line.
- A statement of the first version whose code no release has. Every line of
  the file whose code is all of such statements is listed for its statement,
  however the lines were broken since the first version, and though the line
  by itself is text a release has. Where a later commit made such a
  statement a comment, the comment's lines are listed. Where a later commit
  changed such a statement, it no longer stands in the file token for token:
  its lines that the commit left alone are listed where they stand as the
  first version had them, by the alignment the whole-line count uses, if no
  release has the statement as it is now either.

No line of the first-commit lists is listed again. A code line is given
with its text and with what the lists above counted it as: a line they count
as a later commit's can be in it, where the first version has the same text.
A comment line is given by its number. A line whose comment holds code of
the first version is listed once. Where it is listed for its code, among the
first commit's lines or in this list, it is marked there. Only where it is
neither is it listed with the comments that hold code. For a file that began
outside the history, text its first commit carried in from another measured
file is looked for where that file's first version has it, with the file
named. Of a configuration file, whose comment lines the measure leaves out,
the list has the comment lines that stand in its first version and in no
configuration file of a release.

What the second list cannot tell. It holds text to the file's own first
version, and to the releases' files of the same kind: sources to sources. A
statement of the first version that a later commit changed is followed only
by its lines that the commit left where they were: a line of it that was
also moved, or laid out otherwise, is found only if it stands in the first
version and in no release by itself. A statement, here, ends at a `;` or at
a brace that no parenthesis holds, and a line that begins with `#` is one
with the lines that continue it: that is not the language's grammar. An
initializer in braces is cut at its braces, a `#` line inside a statement
cuts it, and a label is read with the statement after it. And a statement
is a release's where a release has its tokens next to each other, whether
or not as a statement of its own. For a file that began outside the history
a statement is whose its code is, and a line is whose its text with its
comments is. And a comment is its words: one that a later commit reworded is
not in it, and a short comment line is a release's where a release's
comments have its words next to each other, though no release has the line.

    git fetch origin tag history/pre-squash-pull-2
    scripts/application_residue.py --upstream ~/src/DeepStream \\
        --earlier ~/sdk/deepstream-7.1/sources --earlier ~/sdk/deepstream-8.0/sources \\
        --earlier ~/sdk/deepstream-9.1/sources \\
        src/apps/apps-common/deepstream_sinks.h src/apps/hstream-cli/deepstream_app.h

A file's first-commit lines can be another file's, so a file's counts depend
on which files are measured with it. The files are therefore measured
together, always the same ones: those scripts/application_files.txt lists,
and any other named on the command line. The files named are the ones
printed, and with none named every listed file is. --together names another
list. The output says how many files were measured together. A name is one
file however it is spelled: `./x` and `a//x` are `x` and `a/x`, in a list
and on the command line, and a list that names a file twice is refused. The
repository's list names every file the manifest holds to the pinned commit:
the script stops where it lacks one. Another list is its caller's choice.

--upstream is a checkout of the repository the manifest names, by the top of
its work tree: every source and configuration file of the pinned commit is
read from it, wherever in the commit's tree the file is. A directory below
the top is refused, because git would list only the part of the commit that
is under it. The pin is the commit, which the manifest names by its full id:
the manifest's tag named it in the checkout the pin was made from and gives
the release its name, and where a checkout's tag points is not looked at. A
checkout that does not have the commit is refused. Each --earlier is the
`sources` directory of an earlier release, with the `version` file an
installation keeps beside it. --sdk-sources reads sources in a directory in
place of the pinned commit, as the provenance report does: an installed
SDK's samples are not the pinned commit's throughout, and a 9.2.0
installation's sources have no copy of the public headers, so its counts
differ. A base the manifest records is a path of the pinned commit, so
against sources in a directory every file is measured against its closest
file.

Git is asked for the checkout's and this repository's own objects: replace
refs and a grafts file are not followed, and the variables that name another
repository to git are not handed on. A graft of the history, as one made
for `git blame`, would otherwise put every file's first commit elsewhere. A
git command that fails stops the script and is named: none is read as an
empty answer. A shallow clone of this repository is refused, because git
shows every file as added where the history is cut.

--history is the last commit of the history in which the files came into
this repository, where the branch read holds that history as one commit: a
commit that HEAD reaches has the same tree. The default is the tag
history/pre-squash-pull-2, the head of pull request 2
(https://github.com/cjolivier01/HockeyMONStream/pull/2), whose 1,609 commits
master holds as 8c1fdf27d and no branch holds. A fresh clone has the tag. A
clone made before December 24, 2026 gets it with
`git fetch origin tag history/pre-squash-pull-2`.

A file's first version is found from its name today, back to that one
commit and then through the history, by the renames git sees and by one it
does not: a commit that deletes one file and adds one of the same name and
kind moved it, if at least half of what the added file holds is the deleted
file's. Below that the added file is a new one. A copy is not followed: a
file that a commit makes as a copy of another begins at that commit,
whatever it was copied from. A file that was removed and added again begins
where it was added last: what it was before is another file's life. A file
that began outside the history, in a commit other than the one that holds
it, has its first version in that commit. Of that version, the text another
measured file had just before, under the name it had then, is not the
file's own, and such a file gives no other file a first version. Nor does a
copy: its first version is the file it was copied from as that then stood,
with what later commits had written there. A first version that git cannot
give stops the script: it reads none as empty.

What the counts cannot say: a run of ten tokens can be shared by chance; a
short edit hides its neighbours, and a line that ends in `;` shares a run
with the nine tokens after it; a short line of the first version that has
moved and stands beside later text is a later commit's, or the upper
bound's; and text taken in a later commit from a source that is in none of
the releases read counts as written by that commit.
"""

import argparse
import collections
import difflib
import hashlib
import pathlib
import re
import sys

# The report and the pin's reader are beside this file. Python does not always look there: a Bazel test starts
# it with PYTHONSAFEPATH set, and where a link to this file stands they are not.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import sdk_provenance_report as report  # noqa: E402
from sync_deepstream_sources import KINDS, git_ran, pinned_commit, read_manifest, refuse_below_top, run_git  # noqa: E402

# The tag that names the head of pull request 2 (https://github.com/cjolivier01/HockeyMONStream/pull/2),
# 0e383deeb: the last of the 1,609 commits in which the application came into this repository. Master holds them
# as one commit, 8c1fdf27d, which has the same tree.
HISTORY = "history/pre-squash-pull-2"
# The files that are measured together, one to a line, from the repository's root.
TOGETHER = "scripts/application_files.txt"
# The two kinds of file the script measures: a source by its runs of ten code tokens, as the report does, and a
# configuration file by its lines. The sources' suffixes are the report's.
SOURCE, CONFIG = "source", "configuration file"
CONFIGS = (".yaml", ".yml", ".txt")
# A commit that deletes one file and adds one of the same name and kind moved it, if at least this share of
# the added file's runs, or lines, are the deleted file's. Git takes a rename at the same share.
MOVE_FLOOR = 0.5
# The six kinds a token can be, in the order it is looked for: the base, the pinned commit, the earlier
# releases, the file's own first version, another measured file's, none. A row counts the fourth and the fifth
# together, as the first commit's.
BASE, ELSEWHERE, EARLIER, OWN, MOVED, LATER = range(6)
# The order in which a line with tokens of several kinds is counted: as the first of these.
COUNTED = (EARLIER, OWN, MOVED, LATER, ELSEWHERE, BASE)
# The second list reads a source with its strings and comments kept. What a piece of it is: a code token, a
# string or character literal, or a word of a comment.
CODE, LITERAL, COMMENT = "code", "literal", "comment"
# A code token or the end of a line, in the code between two comments or literals: the report's tokens, and the
# line breaks to count the lines by.
STEP = re.compile(r"\n|" + report.TOKEN.pattern)
# What follows a backslash that ends a line.
CONTINUES = re.compile(r"[ \t\r]*\n")
# What opens a comment on a line of one, or begins a line of a block comment; and what ends a block comment.
COMMENT_START, COMMENT_END = re.compile(r"^\s*(//+|/\*+|\*+/|\*+)?"), re.compile(r"\*+/\s*$")
# What a line of the second list is: one that differs from a release's only inside a literal, one whose code
# is a release's and whose comment is not, or another; one that is listed for the statement it is of; and a
# comment line that holds code of the first version.
STRING, COMMENTED, OTHER, WITHIN, FORMER = "string", "commented", "other", "within", "former"
# What marks a line that is listed for its code and whose comment holds code of the first version.
HOLDS_CODE = "its comment holds code of the first version"
# What the second list has of a file it lists nothing of.
NOTHING = ((), (), (), ())


def git(repository, *arguments, feed=None):
    """What a git command prints in a repository, as bytes.

    Git is run as the pin's reader runs it (run_git): a command that fails
    stops the script and is named, so that no failure is read as an empty
    answer; replace refs and a grafts file are not followed, so that the
    history and the files read are the repository's own; and the
    repository is the one named, whatever the environment says of another.
    """
    return run_git(repository, *arguments, feed=feed)[0]


def said(repository, *arguments):
    """What a git command prints, as text."""
    return git(repository, *arguments).decode("utf-8", "replace")


def blobs(repository, identities):
    """The bytes of each object named, in order, read by one process."""
    batch = git(repository, "cat-file", "--batch", feed=b"".join(identity + b"\n" for identity in identities))
    at = 0
    for identity in identities:
        # Each answer is a line `<object> blob <size>`, the bytes, and a newline.
        end = batch.find(b"\n", at)
        answer = batch[at:end].split() if end >= 0 else []
        if len(answer) != 3 or answer[:2] != [identity, b"blob"] or not answer[2].isdigit():
            sys.exit(f"{repository} does not have the file {identity.decode()}")
        yield batch[end + 1 : end + 1 + int(answer[2])]
        at = end + 1 + int(answer[2]) + 1


def kind_of(name):
    """How a file is measured, by its suffix: as a source, as a configuration file, or None for a file the script does not measure."""
    suffix = pathlib.PurePosixPath(name).suffix
    return SOURCE if suffix in report.SUFFIXES else CONFIG if suffix in CONFIGS else None


def digest(domain, text):
    """A hash of a line, of a kind of its own: a run's hash is the report's."""
    return hashlib.blake2b(f"{domain}\x1f{text}".encode("utf-8", "replace"), digest_size=8).digest()


def config_lines(text):
    """A configuration file's lines that say something, each with its number: no blank line, no comment line, white space collapsed."""
    found = []
    for number, line in enumerate(text.split("\n"), 1):
        line = " ".join(line.split())
        if line and not line.startswith("#"):
            found.append((line, number))
    return found


def read(kind, text):
    """A text as it is measured: its tokens, each with the line it begins on, its units in order, and how many tokens a unit spans.

    A source's tokens are the report's and its units the report's runs of
    ten: the run that begins at each token but the last few. A configuration
    file's tokens are its lines, and each is a unit by itself.
    """
    if kind == SOURCE:
        tokens = report.tokens_of(text)
        return tokens, report.run_hashes(tokens), report.RUN
    tokens = config_lines(text)
    return tokens, [digest("line", line) for line, _ in tokens], 1


def units_of(kind, text):
    """The units of a text: a source's runs, a configuration file's lines."""
    return report.runs_of(text) if kind == SOURCE else set(read(kind, text)[1])


def whole_lines(tokens):
    """A source's code lines in order, each as (its number, a hash of all the tokens that begin on it)."""
    lines = {}
    for word, line in tokens:
        lines.setdefault(line, []).append(word)
    return [(line, digest("whole", "\x1f".join(words))) for line, words in lines.items()]


def kept_lines(first, mine):
    """The lines of a file that an alignment with its first version pairs with an equal line: taken for the lines that stand where that version had them, each with the place in `first` of the line it is paired with.

    `first` is the first version's code lines in order, each as its hash,
    and `mine` the file's, each as (number, hash). The alignment is
    difflib's: the longest stretch of equal lines, then the same on either
    side of it, with no line left out for being frequent. A line is paired
    at most once, so no more lines are kept than the first version has.

    What it cannot tell: of two equal lines it can pair one that a later
    commit wrote and leave the first version's own unpaired. And a line's
    hash is of its code tokens, with string contents emptied, so two lines
    that differ only inside a string are equal here.
    """
    matcher = difflib.SequenceMatcher(None, first, [whole for _, whole in mine], autojunk=False)
    return {mine[block.b + offset][0]: block.a + offset for block in matcher.get_matching_blocks() for offset in range(block.size)}


def files_at(repository, commit):
    """Each file of a commit that the script measures, as (path, kind, bytes): by its suffix, and no link, whose text is where it points."""
    listing = git(repository, "ls-tree", "-r", "-z", commit)
    wanted = []
    for record in listing.split(b"\0"):
        if not record:
            continue
        # `<mode> <type> <object>`, a tab, and the path.
        entry, _, name = record.partition(b"\t")
        mode, sort, identity = entry.split()
        name = name.decode("utf-8", "replace")
        if sort == b"blob" and mode != b"120000" and kind_of(name):
            wanted.append((identity, name))
    for (_, name), data in zip(wanted, blobs(repository, [identity for identity, _ in wanted])):
        yield name, kind_of(name), data


def release_of(where, version, files, digests):
    """A release as the script measures against it, from its files as (name, kind, bytes).

    For each kind, each file's units and the files that hold each unit, as
    the report's reader gives a release's runs, and each file's text, which
    the second list is held to and a base's whole lines are read from. For
    the sources also the whole code lines, each with the first file by name
    that has it.
    """
    release = {"sources": where, "version": version, "whole": {}}
    for kind in (SOURCE, CONFIG):
        release[kind] = {"runs": {}, "owners": collections.defaultdict(list), "texts": {}}
    for name, kind, data in sorted(files, key=lambda file: file[0]):
        text = data.decode("utf-8", "replace")
        tokens, units, _ = read(kind, text)
        release[kind]["runs"][name] = set(units)
        release[kind]["texts"][name] = text
        if kind == SOURCE:
            for _, whole in whole_lines(tokens):
                release["whole"].setdefault(whole, name)
        digests[hashlib.sha256(data).hexdigest()].add(version)
    for kind in (SOURCE, CONFIG):
        for name in sorted(release[kind]["runs"]):
            for unit in release[kind]["runs"][name]:
                release[kind]["owners"][unit].append(name)
    return release


def read_pinned(checkout, fields, digests):
    """The release that is the pinned commit.

    Every source and configuration file of the commit, wherever in its
    tree: the checkout is named by the top of its work tree, and one named
    by a directory below it is refused, because git would list only what
    is under that directory. Nothing is written out: the files are read
    from the checkout's own objects, with no replace ref followed. The
    report knows a release by the version it states, and the pin's is the
    one the manifest's tag names: the tag is the name the commit had in
    the checkout it was pinned from, and nothing is read from where a tag
    points.
    """
    pinned_commit(checkout, fields)
    release = release_of(f"commit {fields['commit'][:12]} of {checkout}", fields["tag"].removeprefix("v"), files_at(checkout, fields["commit"]), digests)
    if not release[SOURCE]["runs"]:
        sys.exit(f"No sources in {checkout} at {fields['commit']}")
    return release


def read_directory(sources, digests):
    """A release whose sources are in a directory.

    Its sources are read by the report's own reader, which also gives the
    version the release states. Its configuration files and the sources'
    whole lines are read here, from the same files.
    """
    told = report.read_release(sources)
    files = []
    for path in sorted(sources.rglob("*")):
        kind = kind_of(path.name)
        if kind and path.is_file():
            files.append((path.relative_to(sources).as_posix(), kind, path.read_bytes()))
    release = release_of(sources, told["version"], files, digests)
    # The runs of the sources are the report's, read its way.
    release[SOURCE].update(runs=told["runs"], owners=told["owners"])
    return release


class History:
    """The history in which the files came into this repository, behind the one commit that holds it.

    `tip` is its last commit and `squash` the commit HEAD reaches that has
    the same tree: the oldest such commit that the history itself does not
    reach. The history's own commits are those `tip` reaches and `squash`
    does not.
    """

    def __init__(self, root, name):
        self.root = root
        refuse_below_top(root, "This repository's history is read from its root, which --root names")
        if said(root, "rev-parse", "--is-shallow-repository").strip() != "false":
            sys.exit(
                f"{root} is a shallow clone: its history is cut short, and where it is cut git shows every file as added, so a file's "
                "first version would be read there. `git fetch --unshallow` brings the rest"
            )
        found, status, told = git_ran(root, "rev-parse", "--verify", "--end-of-options", name + "^{commit}")
        if status != 0:
            sys.exit(
                f"{root} does not show commit {name}: {told}. The script reads this repository's history, which an export or a shallow "
                f"clone lacks; if the commit is missing, `git fetch origin tag history/pre-squash-pull-2` brings the history the default names"
            )
        self.tip = found.decode().strip()
        tree = said(root, "rev-parse", self.tip + "^{tree}").strip()
        same = [line.split()[0] for line in said(root, "log", "--format=%H %T", "HEAD", "^" + self.tip).splitlines() if line.split()[1] == tree]
        if not same:
            sys.exit(f"No commit that HEAD reaches has the tree of {name}: --history names the last commit of a history this branch holds as one commit")
        self.squash = same[-1]
        self.candidates, self.moves, self.lives = {}, {}, {}

    def changes(self, command, *arguments):
        """What a `git log` or a `git show` says of files, as (commit, status letter, the path before, the path after), in git's order.

        Read with -z: git then quotes no name, whatever is in it. A commit
        is `@<commit>`; a file is its status and its path, or two paths for
        a rename or a copy.
        """
        listing = git(self.root, command, "-z", "--format=@%H", "--name-status", *arguments)
        items, commit, index = listing.split(b"\0"), None, 0
        while index < len(items):
            item = items[index].lstrip(b"\n").decode("utf-8", "replace")
            if item.startswith("@"):
                commit, index = item[1:], index + 1
            elif item[:1] in ("R", "C") and index + 2 < len(items):
                yield commit, item[:1], items[index + 1].decode("utf-8", "replace"), items[index + 2].decode("utf-8", "replace")
                index += 3
            elif item and index + 1 < len(items):
                path = items[index + 1].decode("utf-8", "replace")
                yield commit, item[:1], path, path
                index += 2
            else:
                index += 1

    def text(self, commit, path, missing=None):
        """The bytes a commit has at a path. Where the path is not a file there: `missing`, or the script stops.

        A first version read as empty would count every line of the file
        as a later commit's, in silence.
        """
        shown, status, told = git_ran(self.root, "cat-file", "blob", f"{commit}:{path}")
        if status == 0:
            return shown
        # Git gave no file. Either the commit has none at the path, which a caller may take for an empty one, or
        # the commit has one and git could not read it, which nobody may: the listing says which.
        listed = git(self.root, "ls-tree", "-z", commit, "--", path).split(b"\0")
        if any(record.partition(b"\t")[2].decode("utf-8", "replace") == path and record.split()[1:2] == [b"blob"] for record in listed):
            sys.exit(f"{self.root} has a file `{path}` in commit {commit[:12]}, and git could not read it there: {told}")
        if missing is not None:
            return missing
        sys.exit(f"{self.root} cannot read `{path}` as commit {commit[:12]} has it: the commit has no file there")

    def moved_from(self, commit, path):
        """Where a file a commit adds was before it, when the commit deletes exactly one file of the same name and kind and the two share enough.

        That is a move git does not see, because the file was changed on the
        way: reformatted, or a C source made a C++ one. At least MOVE_FLOOR
        of the added file's runs, or lines, have to be the deleted file's:
        below that a file of the name went and another came.
        """

        def name_and_kind(path):
            pure = pathlib.PurePosixPath(path)
            return pure.stem, "header" if pure.suffix in (".h", ".hpp") else "source" if pure.suffix in (".c", ".cc", ".cpp") else pure.suffix

        if commit not in self.candidates:
            deleted, added = collections.defaultdict(list), []
            for _, status, name, _ in self.changes("show", "-M", "-l0", commit):
                if status == "D":
                    deleted[name_and_kind(name)].append(name)
                elif status == "A":
                    added.append(name)
            self.candidates[commit] = {name: deleted[name_and_kind(name)][0] for name in added if len(deleted[name_and_kind(name)]) == 1}
        before = self.candidates[commit].get(path)
        if before and (commit, path) not in self.moves:
            kind = kind_of(path)
            share = 1.0
            if kind:
                ours = units_of(kind, self.text(commit, path).decode("utf-8", "replace"))
                theirs = units_of(kind, self.text(commit + "^", before).decode("utf-8", "replace"))
                share = len(ours & theirs) / len(ours) if ours else 0.0
            self.moves[(commit, path)] = share >= MOVE_FLOOR
        return before if before and self.moves[(commit, path)] else None

    def since(self, name):
        """A file on the branch read, from its name today: where it began there, its path then, and its renames since.

        (commit, path, renames): the commit that added the file or made it
        as a copy of another, its path there, and each rename since as
        (commit, the path before it), newest first. The commit is None for a
        file HEAD's history does not have. Git follows a copy into the file
        it was copied from, and a file that was removed into what was added
        again under its name; this does neither: a copy is a file's
        beginning, and so is the last time it was added.
        """
        if name not in self.lives:
            commit, path, renames = None, name, []
            for at, status, before, after in self.changes("log", "--follow", "-M", "--topo-order", "--diff-filter=ARC", "HEAD", "--", name):
                if status == "R":
                    path = before
                    renames.append((at, before))
                else:
                    commit, path = at, after
                    break
            self.lives[name] = (commit, path, renames)
        return self.lives[name]

    def path_at(self, name, commit):
        """The path a file had at a commit that HEAD reaches, from its name today: each rename the commit lacks is undone."""
        path = name
        for renamed, before in self.since(name)[2]:
            # Git ends this with 0 for an ancestor and 1 for none; anything else is a failure, and stops the script.
            if run_git(self.root, "merge-base", "--is-ancestor", renamed, commit, allowed=(0, 1))[1] == 0:
                break
            path = before
        return path

    def first_version(self, name):
        """A file's first version, from its name today: (commit, path, whether it began outside the history, what it was copied from).

        From HEAD back to the commit where the file began here, renames
        followed. If that is the one commit that holds the history, on from
        the history's last commit, through renames and through a move git
        does not see. Any other commit began the file outside the history,
        and its first version is as that commit has it. The last is the
        path of the file a commit of the history made it as a copy of, or
        None. (None, None, False, None) for a file HEAD's history does not
        have.

        In the history too a file begins at the newest commit that adds it
        or makes it as a copy, children before parents: not at the last one
        git lists, which need not be one that added it.
        """
        commit, path, _ = self.since(name)
        if commit is None:
            return None, None, False, None
        if commit != self.squash:
            return commit, path, True, None
        # Where the history's own commits say nothing of the file, it is as the one commit has it.
        tip, found = self.tip, (commit, path)
        while True:
            begun = None
            for at, status, before, after in self.changes("log", "--follow", "-M", "--topo-order", tip, "--", path):
                if status == "R":
                    path = before
                elif status in ("A", "C"):
                    # A file made as a copy of another is a file of its own, and its history ends where it was made.
                    begun = (at, after, before if status == "C" else None)
                    break
            if begun is None:
                return (*found, False, None)
            commit, last, copied = begun
            found = (commit, last)
            before = None if copied else self.moved_from(commit, last)
            if not before:
                return (*found, False, copied)
            tip, path = commit + "^", before

    def added_whole(self):
        """What the upper bound counts beside a file's own first version: the text of every file a commit of the history added, as it added it.

        For each kind the units of those files that the history's last tree
        still has, and how many files of the kind were added. A file a
        commit moved in a way git does not see is not added by it.
        """
        at_tip = {SOURCE: set(), CONFIG: set()}
        for _, kind, data in files_at(self.root, self.tip):
            at_tip[kind].update(read(kind, data.decode("utf-8", "replace"))[1])
        log = git(self.root, "log", "--reverse", "-M", "-l0", "--diff-filter=A", "--raw", "-z", "--no-abbrev", "--format=@%H", self.tip, "^" + self.squash)
        # A commit is `@<commit>`; each file it adds is `:<old mode> <new mode> <old object> <new object> A` and then its path.
        added, commit, fields = [], None, None
        for item in log.split(b"\0"):
            if fields:
                path = item.decode("utf-8", "replace")
                if fields[1] != b"120000" and kind_of(path) and not self.moved_from(commit, path):
                    added.append((fields[3], kind_of(path)))
                fields = None
            elif item.lstrip(b"\n").startswith(b"@"):
                commit = item.lstrip(b"\n")[1:].decode()
            elif item.lstrip(b"\n").startswith(b":"):
                fields = item.split()
        whole = {SOURCE: set(), CONFIG: set()}
        for (_, kind), data in zip(added, blobs(self.root, [identity for identity, _ in added])):
            whole[kind].update(at_tip[kind].intersection(read(kind, data.decode("utf-8", "replace"))[1]))
        return whole, {kind: sum(1 for _, one in added if one == kind) for kind in (SOURCE, CONFIG)}


class Others:
    """The first versions of the other files measured with one: whether one of them holds a unit, and which."""

    def __init__(self, holders, name):
        self.holders, self.name = holders, name

    def of(self, unit):
        return [other for other in self.holders.get(unit, ()) if other != self.name]

    def __contains__(self, unit):
        return any(other != self.name for other in self.holders.get(unit, ()))


def closest_config(shared):
    """The configuration file of a release closest to one of ours: the one that has the most of its lines, then by name. None when none has a line."""
    if not shared:
        return None
    name, count = min(shared.items(), key=lambda item: (-item[1], item[0]))
    return name, count, True


def measure(name, kind, text, pinned, earlier, own, holders, whole, recorded=None):
    """One file against the pinned commit, the earlier releases and the first versions: its row, and where its lines are found.

    `recorded` is the base the manifest records for the file, by its path
    in the pinned commit, or None. A file with one is measured against it:
    the base of a file that is rebuilt is the file it was rebuilt on, and
    the closest file by runs can be another. Without one the base is the
    closest file.

    `own` is what the file's first version gives: its `units`, for a source
    its `lines` in order, and for a file that began outside the history the
    `carried` units and lines its first commit took from another measured
    file. `holders` maps each unit of a first version to the measured files
    whose first version has it, and `whole` is the text of every file the
    history added whole. Returns the base, which is the recorded one or
    the closest file of the pinned commit, as the report chooses it for a
    source, or None, with the two shares, whether it is the recorded one
    and which file is the closest; how many lines are of each kind; each
    code line's kind; each line outside the base with its kind and what
    holds it; how many earlier-only lines the file's own first version
    already had; the lines counted by the whole line, each with its kind;
    the lines that only the upper bound counts; and a later commit's lines
    whose text the first commit carried in.
    """
    tokens, units, span = read(kind, text)
    ours = set(units)
    release = pinned[kind]
    shared, _ = report.shared_with(ours, release)
    closest = (report.closest(shared, ours, release) if kind == SOURCE else closest_config(shared)) if ours else None
    best = closest
    if recorded is not None:
        if recorded not in release["runs"]:
            sys.exit(f"The manifest records `{recorded}` as the base of {name}, and the pinned commit has no {kind} of that name to measure it against")
        # Held to the report's thresholds as any file is, for the same row; a file that shares no run with its base still has that base.
        chosen = report.closest(shared, ours, release, lambda other: other == recorded) if kind == SOURCE and ours else None
        best = chosen or (recorded, shared.get(recorded, 0), kind == CONFIG)
    others = Others(holders, name)
    places = (release["runs"][best[0]] if best else (), release["owners"], set().union(*(one[kind]["owners"] for one in earlier)), own["units"], others)
    kinds, held, of_first, bounded, brought, kept = {}, {}, set(), set(), set(), {}
    for index, (_, line) in enumerate(tokens):
        # The units that hold this token: for a source, the runs that begin on it and on the nine before it.
        holding = units[max(0, index - span + 1) : index + 1]
        found = next((which for which, place in enumerate(places) if any(unit in place for unit in holding)), LATER)
        if found == EARLIER and any(unit in own["units"] for unit in holding):
            of_first.add(line)
        if found == LATER and any(unit in whole[kind] for unit in holding):
            bounded.add(line)
        if found == LATER and any(unit in own["carried"] for unit in holding):
            brought.add(line)
        if line not in kinds or COUNTED.index(found) < COUNTED.index(kinds[line]):
            kinds[line], held[line] = found, collections.Counter()
        if found != kinds[line]:
            continue
        if found == ELSEWHERE:
            held[line].update({holder for unit in holding for holder in release["owners"].get(unit, ())})
        elif found == EARLIER:
            held[line].update(one["version"] for one in earlier if any(unit in one[kind]["owners"] for unit in holding))
        elif found == MOVED:
            held[line].update({holder for unit in holding for holder in others.of(unit)})
    told = {}
    if kind == SOURCE:
        # A line the runs give to a later commit, looked at whole. Where it stands as the first version had it,
        # and is not a line the first commit carried in from another measured file, which stays that file's
        # text, it is the base's, the pinned commit's or an earlier release's when one of them has that line,
        # and otherwise the first commit's. Elsewhere, a whole line of the file's own first version that no
        # release has is the upper bound's.
        mine = whole_lines(tokens)
        kept = kept_lines(own["lines"], mine)
        base = {line for _, line in whole_lines(report.tokens_of(release["texts"][best[0]]))} if best else set()
        firsts = set(own["lines"]) - own["carried_lines"]
        for line, text_of_line in mine:
            if kinds[line] != LATER:
                continue
            versions = [one["version"] for one in earlier if text_of_line in one["whole"]]
            if line not in kept:
                if text_of_line in firsts and text_of_line not in pinned["whole"] and not versions:
                    bounded.add(line)
            elif text_of_line in own["carried_lines"]:
                brought.add(line)
            elif text_of_line in base:
                kinds[line] = told[line] = BASE
            elif text_of_line in pinned["whole"]:
                kinds[line], held[line] = ELSEWHERE, collections.Counter({pinned["whole"][text_of_line]: 1})
                told[line] = ELSEWHERE
            elif versions:
                kinds[line], held[line] = EARLIER, collections.Counter(versions)
                told[line] = EARLIER
                of_first.add(line)
            else:
                kinds[line] = told[line] = OWN
    found = {}
    for line, one in kinds.items():
        if one in (ELSEWHERE, MOVED):
            # The file that holds the most of the line's tokens, and of two that hold as many the first by name.
            found[line] = (one, min(held[line].items(), key=lambda item: (-item[1], item[0]))[0])
        elif one == EARLIER:
            found[line] = (one, ", ".join(each["version"] for each in earlier if each["version"] in held[line]))
        elif one == OWN:
            found[line] = (one, None)
    return {
        "kind": kind,
        "lines": report.line_count(text),
        "base": best[0] if best else None,
        "recorded": recorded is not None,
        "closest": closest[0] if closest else None,
        "row": bool(best and best[2]),
        "of_ours": best[1] / len(ours) if best and ours else 0.0,
        "of_theirs": best[1] / max(len(release["runs"][best[0]]), 1) if best else 0.0,
        "counts": {one: sum(1 for line in kinds.values() if line == one) for one in COUNTED},
        "kinds": kinds,
        "found": found,
        "of_first": sum(1 for line in of_first if kinds[line] == EARLIER),
        "told": told,
        "paired": {line: own["numbers"][place] for line, place in kept.items()},
        "bound": sorted(line for line in bounded if kinds[line] == LATER),
        "carried": sorted(line for line in brought if kinds[line] == LATER),
    }


def ranges_of(found, kind):
    """The lines of one kind as ranges, each with what holds it where something does: 3-5 (7.1.0, 8.0.0), 9 (9.1.1)."""
    spans = []
    for line in sorted(line for line, (one, _) in found.items() if one == kind):
        if spans and spans[-1][1] == line - 1 and spans[-1][2] == found[line][1]:
            spans[-1][1] = line
        else:
            spans.append([line, line, found[line][1]])
    return ", ".join(report.ranges(range(first, last + 1)) + (f" ({holds})" if holds else "") for first, last, holds in spans)


def pieces(text):
    """A source as the second list reads it: every code token, every string or character literal whole, and every line of a comment.

    Returns the pieces, each as (line, what it is, its text), and the lines
    that end in a backslash, which continues them. The code tokens are the
    report's, and a literal or a comment is what the report takes for one:
    a line with its literals emptied and its comments left out is the line
    the measure counted. The backslash that ends a line is left out,
    because where a line is broken is not text. A comment is given line by
    line, without what opens or ends it and without the `*` that a line of
    a block comment begins with, and a line of it that says nothing is
    left out.
    """
    found, continued, line, at = [], set(), 1, 0
    for noise in [*report.NOISE.finditer(text), None]:
        for step in STEP.finditer(text, at, noise.start() if noise else len(text)):
            word = step.group()
            if word == "\n":
                line += 1
            elif word == "\\" and CONTINUES.match(text, step.end()):
                continued.add(line)
            else:
                found.append((line, CODE, word))
        if noise is None:
            break
        literal = noise.group()
        if literal.startswith("/"):
            for offset, part in enumerate(literal.split("\n")):
                said = COMMENT_END.sub("", COMMENT_START.sub("", part)).strip()
                if said:
                    found.append((line + offset, COMMENT, said))
        else:
            found.append((line, LITERAL, literal))
        line += literal.count("\n")
        at = noise.end()
    return found, continued


class Tokens:
    """One character for each token that the files printed hold, as they are and as their first versions were, so that a run of tokens is a string and is looked for in a text as one.

    A token that none of them holds becomes the one character none has. The
    word of a comment is not the code token of the same letters.
    """

    def __init__(self):
        self.known = {}

    def of(self, what, text, learn):
        key = "\0" + text if what == COMMENT else text
        if learn and key not in self.known:
            # Every character but the first, which stands for a token that is not looked for, and the surrogates, which are no characters.
            number = len(self.known) + 1
            self.known[key] = chr(number if number < 0xD800 else number + 0x800)
        return self.known.get(key, "\0")


WHOLE, KEPT, EMPTIED = range(3)


class Reading:
    """A source as three strings of tokens, each with the line every token is on.

    WHOLE has every piece in order, a comment as its words. KEPT has the
    code and the literals. EMPTIED has the code with each literal emptied
    to its two quotes, as the measure empties it. `former` is the code
    that the comments hold, read as code is read: a line that was code
    once and is a comment now is found there. Comments on lines that
    follow each other are read as one text, and a character that no line
    has stands between two that do not.
    """

    def __init__(self, tokens, text, learn=False, former=False):
        found, self.continued = pieces(text)
        strings, self.lines = ([], [], []), ([], [], [])
        # The text of each token of KEPT that is code, and nothing for a literal.
        self.words, self.former, self.former_lines, last = [], [], [], None
        for line, what, piece in found:
            if what == COMMENT:
                for word in piece.split():
                    strings[WHOLE].append(tokens.of(COMMENT, word, learn))
                    self.lines[WHOLE].append(line)
                if former:
                    if last is not None and line > last + 1:
                        self.former.append("\0")
                        self.former_lines.append(line)
                    for _, kind, word in pieces(piece)[0]:
                        if kind != COMMENT:
                            self.former.append(tokens.of(kind, word, False))
                            self.former_lines.append(line)
                    last = line
                continue
            one = tokens.of(what, piece, learn)
            self.words.append(piece if what == CODE else "")
            emptied = one if what == CODE else 2 * tokens.of(CODE, piece[-1], learn)
            for which, added in ((WHOLE, one), (KEPT, one), (EMPTIED, emptied)):
                strings[which].append(added)
                self.lines[which].extend([line] * len(added))
        self.strings = tuple("".join(string) for string in strings)
        self.former = "".join(self.former)

    def by_line(self):
        """Each line that holds anything, with its three strings."""
        found = collections.defaultdict(lambda: ["", "", ""])
        for which in range(3):
            for one, line in zip(self.strings[which], self.lines[which]):
                found[line][which] += one
        return found

    def statements(self):
        """The statements of the code, each as its KEPT string: its code and its literals, without its comments."""
        return [self.strings[KEPT][first:stop] for first, stop in self.bounds()]

    def bounds(self):
        """Where each statement of the code begins and ends in the KEPT string.

        A statement ends with a `;` or a brace that is in no parentheses,
        and a line that begins with `#` is one, with the lines it is
        continued on. What follows the last of them is no statement.
        """
        bounds, start, depth, at, count = [], 0, 0, 0, len(self.words)
        lines = self.lines[KEPT]
        while at < count:
            word = self.words[at]
            if word == "#" and (at == 0 or lines[at - 1] != lines[at]):
                last = lines[at]
                while last in self.continued:
                    last += 1
                stop = at
                while stop < count and lines[stop] <= last:
                    stop += 1
                bounds += [(start, at), (at, stop)]
                start, at, depth = stop, stop, 0
                continue
            depth = depth + 1 if word in ("(", "[") else max(0, depth - 1) if word in (")", "]") else depth
            at += 1
            if depth == 0 and word in (";", "{", "}"):
                bounds.append((start, at))
                start = at
        return [(first, stop) for first, stop in bounds if first != stop]


class Texts:
    """The releases' sources, to look a run of tokens up in: each as its three strings, and for each character the texts that hold it.

    A run is looked for only in the texts that hold the rarest of its
    tokens, in the order the texts were added.
    """

    def __init__(self):
        self.names, self.strings, self.holding = [], [], [collections.defaultdict(list) for _ in range(3)]

    def add(self, name, strings):
        for which, string in enumerate(strings):
            for one in set(string):
                self.holding[which][one].append(len(self.names))
        self.names.append(name)
        self.strings.append(strings)

    def find(self, which, needle, first=None):
        """The first text that holds a run of tokens, by its number, or None: the text numbered `first` is looked at before the others."""
        if first is not None and needle in self.strings[first][which]:
            return first
        rarest = min((self.holding[which].get(one, ()) for one in set(needle)), key=len)
        return next((index for index in rarest if needle in self.strings[index][which]), None)


def comment_lines(text):
    """A configuration file's comment lines that say something, each with its number: white space collapsed, as the measure collapses its other lines."""
    found = []
    for number, line in enumerate(text.split("\n"), 1):
        line = " ".join(line.split())
        if line.startswith("#") and line.strip("# "):
            found.append((line, number))
    return found


def second_list(printed, results, now, firsts, before, givers, releases):
    """What the first-commit lists cannot hold: text that stands in a first version with its strings and comments, and that no release has as that text.

    The measure empties string literals and leaves comments out. So a line
    of a first version that differs from a release's only inside a string
    is counted as the release's, and a comment is not counted at all:
    neither is in the first-commit lists. This reads the same files with
    strings and comments kept, as runs of tokens: code tokens, each literal
    whole, each word of a comment. A run stands in a text that has those
    tokens next to each other, wherever either breaks its lines.

    What is looked for is the first version's own text that no source of
    the pinned commit or of an earlier release has, in two units. Its
    statements, by their code: a line of the file is listed when all its
    code is of statements whose code no release has, where they stand in
    the file today, however their lines were broken since, so a line of
    such a statement is listed though the line by itself is text a release
    has; and a comment's lines are listed when such a statement stands in
    them, read as code: code that a later commit made a comment. A
    statement that a later commit changed is followed by its lines that
    were left alone: one that stands where the first version had it, as the
    measure's alignment pairs the two files' lines, with the same code, is
    listed where no release has the statement it was of, nor the statement
    it is of now. And the
    file's lines as they are: a line is listed when it stands in the first
    version and in no release, which finds the lines of a statement that a
    later commit changed elsewhere, the comments, and a comment on a
    release's code. No line of the first-commit lists is listed again: one
    whose comment holds a statement of the first version is returned apart,
    for the first-commit list to mark, and a code line of this list whose
    comment holds one is marked here and not listed with the comments.

    For a file that began outside the history, text that another measured
    file had just before is that file's, as it is for the first-commit
    lists: it is looked for where it stands in the first version of a file
    that gives others one, with that file named, and not otherwise.

    Each listed line that has code is one of these, the first three for a
    line that stands in the first version and in no release by itself:

    - STRING: with its comments left out and its literals emptied the line
      is a release's text, and with them kept it is not. The release's line
      is named: the base's if the base has it, else the first by name in
      the pinned commit, else in the newest earlier release that has it.
    - COMMENTED: its code, literals kept, is a release's, and its comment
      is not.
    - OTHER: neither of those holds.
    - WITHIN: the line is listed for its statement alone: all its code is
      of statements of the first version whose code no release has.

    A statement or a line whose code is a release's and that has no
    comment is not looked for, though a release has a comment inside that
    code: nothing of it is text no release has.

    A configuration file is measured by the line, comment lines left out,
    so what the lists cannot hold of it is its comment lines: one is
    listed when it stands in the file's first version, by the same rule,
    and in no configuration file of a release, as that line with its white
    space collapsed.

    `now`, `firsts` and `before` are the texts of the files measured: as
    they are, as their first versions had them, and for a file that began
    outside the history the other measured files' texts just before.
    `givers` are the files whose first version gives others one. Returns,
    for each printed file that has such lines, four lists: the code lines
    as (line, class, where a release has it, the file whose first version
    it stands in if that is another, whether its comment holds code of the
    first version); the comment lines that hold code of the first version
    and the other comment lines, each as (line, that file); and the lines
    of the first-commit lists whose comment holds such code.
    """
    found = collections.defaultdict(lambda: ([], [], [], []))
    sources = [name for name in printed if results[name]["kind"] == SOURCE]
    tokens = Tokens()
    # The printed sources' first versions, then the sources as they are: what they hold is all that is looked for. A
    # file's comments are read as code with the tokens its first version gave, so the first versions come first.
    first = {name: Reading(tokens, firsts[name], learn=True) for name in sources}
    head = {name: Reading(tokens, now[name], learn=True, former=True) for name in sources}
    first.update({name: Reading(tokens, firsts[name]) for name in givers[SOURCE] if name not in first})
    carried = {name: [Reading(tokens, text).strings for text in before[name]] for name in sources if name in before}

    def origin(name, which, run):
        """Whose first version a run of the file's own first version is: the file's (None), another's (its name), or no first version's (False)."""
        if not any(run in strings[which] for strings in carried.get(name, ())):
            return None
        return next((giver for giver in givers[SOURCE] if giver != name and run in first[giver].strings[which]), False)

    # What is looked for in the releases: each statement of a first version, by its code, and each line of a file that stands in its first version.
    statements = {name: [(code, origin(name, KEPT, code)) for code in dict.fromkeys(first[name].statements())] for name in sources}
    lines = {}
    for name in sources:
        lines[name] = [
            (line, tuple(strings), origin(name, WHOLE, strings[WHOLE]))
            for line, strings in sorted(head[name].by_line().items())
            if strings[WHOLE] in first[name].strings[WHOLE]
        ]
    texts, of_base, begins = Texts(), {}, {}
    if any(statements.values()) or any(lines.values()):
        for release in releases:
            for other, text in release[SOURCE]["texts"].items():
                if release is releases[0]:
                    of_base[other] = len(texts.names)
                texts.add((release, other), Reading(tokens, text).strings)

    def against(name, strings):
        """What a line of a first version is against the releases: None where one has it, or its class and where a release has it with its literals emptied."""
        if texts.find(WHOLE, strings[WHOLE]) is not None:
            return None
        if not strings[KEPT]:
            return COMMENT, None
        if texts.find(KEPT, strings[KEPT]) is not None:
            return (COMMENTED, None) if strings[KEPT] != strings[WHOLE] else None
        at = texts.find(EMPTIED, strings[EMPTIED], of_base.get(results[name]["base"]))
        if at is None:
            return OTHER, None
        # The line of the release's text on which those tokens begin.
        release, holder = texts.names[at]
        if at not in begins:
            begins[at] = Reading(tokens, release[SOURCE]["texts"][holder]).lines[EMPTIED]
        return STRING, (release, holder, begins[at][texts.strings[at][EMPTIED].find(strings[EMPTIED])])

    looked = {}

    def absent(code):
        """Whether no release has a statement's code."""
        if code not in looked:
            looked[code] = texts.find(KEPT, code) is None
        return looked[code]

    for name in sources:
        counted, kept = results[name]["kinds"], head[name].strings[KEPT]
        # Each token of the file's code that is of a statement of the first version whose code no release has, with whose first version that is.
        of_statement, was_code = {}, {}
        for code, other in statements[name]:
            # A statement whose code a release has is the release's wherever it stands: a comment of its own is found on the line that has it.
            if other is False or not absent(code):
                continue
            at = kept.find(code)
            while at >= 0:
                for index in range(at, at + len(code)):
                    of_statement.setdefault(index, other)
                at = kept.find(code, at + 1)
            at = head[name].former.find(code)
            while at >= 0:
                for line in head[name].former_lines[at : at + len(code)]:
                    was_code.setdefault(line, other)
                at = head[name].former.find(code, at + 1)
        whole_lines = collections.defaultdict(list)
        for index, line in enumerate(head[name].lines[KEPT]):
            whole_lines[line].append(index)
        listed, comments = {}, {}
        for line, strings, other in lines[name]:
            what = against(name, strings) if other is not False else None
            if what is None:
                continue
            if what[0] == COMMENT:
                comments[line] = other
            else:
                listed[line] = (*what, other)
        for line, indexes in whole_lines.items():
            if line not in listed and all(index in of_statement for index in indexes):
                listed[line] = (WITHIN, None, of_statement[indexes[0]])
        # A statement of the first version that a later commit changed no longer stands in the file token for
        # token. A line of it that the commit left alone does: it stands where the first version had it, as the
        # measure's alignment pairs the two files' lines, with the same code. Such a line is listed where no
        # release has the first version's statement it was of, nor the statement it is of now.
        paired, was = results[name]["paired"], first[name]
        if any(line not in listed for line in paired):
            origins, then_of, now_gone, lines_then = dict(statements[name]), {}, set(), collections.defaultdict(list)
            for start, stop in was.bounds():
                code = was.strings[KEPT][start:stop]
                if origins[code] is not False and absent(code):
                    then_of.update((index, origins[code]) for index in range(start, stop))
            for start, stop in head[name].bounds():
                if absent(kept[start:stop]):
                    now_gone.update(range(start, stop))
            for index, line in enumerate(was.lines[KEPT]):
                lines_then[line].append(index)
            for line, indexes in whole_lines.items():
                then = lines_then.get(paired.get(line), ())
                if line in listed or not then or "".join(kept[index] for index in indexes) != "".join(was.strings[KEPT][index] for index in then):
                    continue
                if all(index in now_gone for index in indexes) and all(index in then_of for index in then):
                    listed[line] = (WITHIN, None, then_of[then[0]])
        # A line whose comment holds code of the first version is listed once: with its code where it is listed
        # for that, among the first commit's lines or here, and otherwise with the comments that hold code.
        for line, (kind, where, other) in sorted(listed.items()):
            if counted.get(line) not in (OWN, MOVED):
                found[name][0].append((line, kind, where, other, line in was_code))
        with_code = {line for line, *_ in found[name][0]}
        for line, other in sorted(was_code.items()):
            if counted.get(line) in (OWN, MOVED):
                found[name][3].append(line)
            elif line not in with_code:
                found[name][1].append((line, other))
        found[name][2].extend(sorted((line, other) for line, other in comments.items() if line not in was_code))
    # The configuration files, by the line.
    configs = [name for name in printed if results[name]["kind"] == CONFIG]
    theirs = {line for release in releases for text in release[CONFIG]["texts"].values() for line, _ in comment_lines(text)} if configs else set()
    said = {name: {line for line, _ in comment_lines(firsts[name])} for name in firsts if kind_of(name) == CONFIG}
    for name in configs:
        elsewhere = {line for text in before.get(name, ()) for line, _ in comment_lines(text)}
        for line, number in comment_lines(now[name]):
            if line in theirs or line not in said[name]:
                continue
            other = None
            if line in elsewhere:
                other = next((giver for giver in givers[CONFIG] if giver != name and line in said[giver]), None)
                if other is None:
                    continue
            found[name][2].append((number, other))
    return {name: lists for name, lists in found.items() if any(lists)}


def spelled(name, where):
    """A file's name from the repository's root in the one spelling names are compared by: `./x`, `a//x` and `a/./x` are `x` and `a/x`.

    A file measured twice under two spellings would be counted twice, and
    would be another measured file to itself. A name that is no path from
    the root, or that leaves it, stops the script: `where` says who named it.
    """
    pure = pathlib.PurePosixPath(name)
    if pure.is_absolute() or ".." in pure.parts or not pure.parts:
        sys.exit(f"{where} names `{name}`, which is not a path from the repository's root that stays under it")
    return pure.as_posix()


def listed(path):
    """The files a list names, one to a line from the repository's root, each in its one spelling: no blank line and no line that begins with `#`."""
    if not path.is_file():
        sys.exit(
            f"No list of the files measured together at {path}. A file's counts depend on the files measured with it, so the "
            f"script measures the ones {TOGETHER} lists; --together names another list"
        )
    names = [line.strip() for line in path.read_text().splitlines()]
    names = [spelled(name, path) for name in names if name and not name.startswith("#")]
    twice = sorted({name for name in names if names.count(name) > 1})
    if twice:
        sys.exit(f"{path} lists {', '.join(twice)} more than once, however each line spells it")
    return names


def recorded_bases(application):
    """The base the manifest records for each file it holds to the pinned commit: the upstream path of its `replaces` or `rebuilt` line, by the file's name in its one spelling."""
    return {pathlib.PurePosixPath(local).as_posix(): upstream for kind in KINDS for local, _, upstream in application[kind]}


def unlisted(application, names):
    """The files the manifest holds to the pinned commit that a list of the files measured together lacks."""
    return sorted(set(recorded_bases(application)) - set(names))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    against = parser.add_mutually_exclusive_group(required=True)
    against.add_argument("--upstream", type=pathlib.Path, help="a checkout of the repository the manifest names, with the pinned commit")
    against.add_argument("--sdk-sources", type=pathlib.Path, help="sources in a directory, to measure against in place of the pinned commit")
    parser.add_argument("--earlier", action="append", default=[], type=pathlib.Path, help="the sources of an earlier release, once for each")
    parser.add_argument("--history", default=HISTORY, help="the last commit of the history that says which text came with a file's first commit")
    parser.add_argument("--together", type=pathlib.Path, help=f"the list of the files that are measured together, in place of {TOGETHER}")
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("files", nargs="*", metavar="FILE", help="a file of this repository to print, named from its root; every listed file if none is named")
    arguments = parser.parse_args()
    together = listed(arguments.together or arguments.root / TOGETHER)
    asked = list(dict.fromkeys(spelled(name, "The command line") for name in arguments.files))
    beside = [name for name in asked if name not in together]
    measured, printed = together + beside, asked or together
    missing = [name for name in measured if not (arguments.root / name).is_file()]
    if missing:
        sys.exit(f"No file {', '.join(missing)} under {arguments.root}")
    unknown = [name for name in measured if not kind_of(name)]
    if unknown:
        sys.exit(
            f"{', '.join(unknown)}: not measured. The script measures a source ({', '.join(sorted(report.SUFFIXES))}) by its runs of code "
            f"tokens and a configuration file ({', '.join(CONFIGS)}) by its lines, and takes a file of another kind for neither"
        )
    fields, _, _, _, application = read_manifest(arguments.root / "third_party/deepstream/MANIFEST")
    # The repository's own list names every file the manifest holds to the pinned commit: a file with a line is
    # one of the files measured together. Another list is whoever names it's own choice.
    lacking = [] if arguments.together else unlisted(application, together)
    if lacking:
        sys.exit(f"{TOGETHER} lacks {', '.join(lacking)}: the manifest holds each to the pinned commit with a `replaces` or a `rebuilt` line, and the list names every such file")
    # The base the manifest records for a file is a path of the pinned commit: sources in a directory are other files under other names.
    bases = recorded_bases(application) if arguments.upstream else {}
    # Which releases have a file with these bytes: a first version that is a release's file says where it was taken from.
    digests = collections.defaultdict(set)

    def sizes(release):
        return f"{len(release[SOURCE]['runs']):,} source files and {len(release[CONFIG]['runs']):,} configuration files"

    if arguments.upstream:
        pinned = read_pinned(arguments.upstream, fields, digests)
        what = "the pinned commit"
        print(f"Against {fields['repository']} at commit {fields['commit'][:12]}, pinned as {fields['tag']}: {sizes(pinned)}.")
    else:
        pinned = read_directory(arguments.sdk_sources, digests)
        what = f"DeepStream {pinned['version']}"
        print(f"Against the sources of DeepStream {pinned['version']} under {arguments.sdk_sources}, which are not the pin's: {sizes(pinned)}.")
    earlier = report.in_order([read_directory(sources, digests) for sources in arguments.earlier], pinned)
    print("Earlier releases: " + ("; ".join(f"{one['version']} ({sizes(one)})" for one in earlier) or "none read") + ".")
    history = History(arguments.root, arguments.history)
    whole, added = history.added_whole()
    print(
        f"History: {history.tip[:12]}, which {history.squash[:12]} holds as one commit; its commits added {added[SOURCE]:,} source files "
        f"and {added[CONFIG]:,} configuration files."
    )
    shown = arguments.together or TOGETHER
    print(
        f"Measured together: {len(measured):,} files, the {len(together):,} of {shown}"
        + (f" and {len(beside):,} named beside them" if beside else "")
        + f". Printed: {len(printed):,}."
    )
    if arguments.upstream:
        held = sum(1 for name in printed if name in bases)
        print(f"Bases: the manifest records one for {held:,} of the {len(printed):,} files printed, and each of those is measured against it; the others against their closest file.")
    else:
        print("Bases: every file is measured against its closest file. The manifest records a base by its path in the pinned commit, and these are sources in a directory.")
    versions = [one["version"] for one in earlier] + [pinned["version"]]
    firsts, where, outside, copies = {}, {}, {}, set()
    # The texts the second list reads: each file's first version, and for a file that began outside the history the others' just before.
    first_texts, before_texts = {}, {}
    for name in measured:
        kind = kind_of(name)
        commit, path, apart, copied = history.first_version(name)
        data = history.text(commit, path) if path else b""
        first_texts[name] = data.decode("utf-8", "replace")
        tokens, units, _ = read(kind, first_texts[name])
        code_lines = whole_lines(tokens) if kind == SOURCE else []
        firsts[name] = {"units": set(units), "lines": [line for _, line in code_lines], "numbers": [number for number, _ in code_lines], "carried": set(), "carried_lines": set()}
        same = [version for version in versions if version in digests.get(hashlib.sha256(data).hexdigest(), ())] if path else []
        if apart:
            outside[name] = commit
        if copied:
            copies.add(name)
        where[name] = (
            f"first committed by {commit[:9]} as `{path}`"
            + (f", which is the file of DeepStream {' and '.join(same)} byte for byte" if same else "")
            + (f", as a copy of `{copied}`" if copied else "")
            + (", outside the history" if apart else "")
            if path
            else "not in HEAD's history: it has no first version of its own"
        )
    # A file that began outside the history: what its first commit carried in from another measured file, as
    # that file stood just before under the name it had then, is that file's text and not new with this one.
    for name, commit in outside.items():
        parent, before, lines = commit + "^", set(), set()
        before_texts[name] = []
        for other in measured:
            if other != name and kind_of(other) == kind_of(name):
                before_texts[name].append(history.text(parent, history.path_at(other, parent), missing=b"").decode("utf-8", "replace"))
                tokens, units, _ = read(kind_of(other), before_texts[name][-1])
                before.update(units)
                if kind_of(other) == SOURCE:
                    lines.update(line for _, line in whole_lines(tokens))
        own = firsts[name]
        own["carried"], own["units"], own["carried_lines"] = own["units"] & before, own["units"] - before, set(own["lines"]) & lines
    # The measured files' first versions, by kind: each unit with the files that hold it. A file that began
    # outside the history gives no other file a first version: text moves in from the files the history began.
    # Nor does a file that a commit made as a copy of another: its first version is that file as it then stood,
    # with what later commits had written there, which is not text that came with a first commit.
    holders = {SOURCE: collections.defaultdict(list), CONFIG: collections.defaultdict(list)}
    givers = {SOURCE: [], CONFIG: []}
    for name in sorted(measured):
        if name not in outside and name not in copies:
            givers[kind_of(name)].append(name)
            for unit in firsts[name]["units"]:
                holders[kind_of(name)][unit].append(name)
    now = {name: (arguments.root / name).read_text(errors="replace") for name in printed}
    results = {name: measure(name, kind_of(name), now[name], pinned, earlier, firsts[name], holders[kind_of(name)], whole, bases.get(name)) for name in printed}
    second = second_list(printed, results, now, first_texts, before_texts, givers, [pinned] + earlier[::-1])
    # The second count is named for the release: `Elsewhere in 9.2` against 9.2.0.
    elsewhere = "Elsewhere in " + ".".join(pinned["version"].split(".")[:2])
    named = {BASE: "in the base", ELSEWHERE: elsewhere.lower(), EARLIER: "earlier only", OWN: "first commit"}

    def count(one):
        """The five counts of a row: the first commit's is the file's own first version and the other measured files'."""
        counts = one["counts"]
        return counts[BASE], counts[ELSEWHERE], counts[EARLIER], counts[OWN] + counts[MOVED], counts[LATER]

    for kind, title in ((SOURCE, None), (CONFIG, "Configuration files, by the line: comment lines and blank lines are left out, and white space is collapsed.")):
        rows = {name: one for name, one in results.items() if one["kind"] == kind}
        if not rows:
            continue
        print()
        if title:
            print(title)
            print()
        print(f"| File | Lines | Its base at {what} | Of ours | Of theirs | In the base | {elsewhere} | Earlier only | First commit | Later commits |")
        print("| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
        for name, one in rows.items():
            if one["base"] is None:
                base = "none"
            elif one["recorded"]:
                # A recorded base is held to the report's thresholds as any base is, and the cell says where it makes no row there.
                other = one["closest"] if one["closest"] != one["base"] else None
                base = f"`{one['base']}`, which the manifest records" + ("" if one["row"] else " and which makes no row of the report") + (f"; the closest file is `{other}`" if other else "")
            else:
                base = f"`{one['base']}`" + ("" if one["row"] else ", which makes no row of the report")
            print(f"| `{name}` | {one['lines']:,} | {base} | {one['of_ours']:.0%} | {one['of_theirs']:.0%} | " + " | ".join(f"{number:,}" for number in count(one)) + " |")
        if len(rows) > 1:
            totals = " | ".join(f"**{sum(count(one)[index] for one in rows.values()):,}**" for index in range(5))
            print(f"| **{len(rows)} files** | **{sum(one['lines'] for one in rows.values()):,}** | | | | {totals} |")
    print()
    print("Lines outside a file's base, and what holds their text:")
    print()
    for name, one in results.items():
        counts = one["counts"]
        print(f"- `{name}`: {where[name]}")
        print(f"  - {elsewhere.lower()}, {counts[ELSEWHERE]:,} lines: {ranges_of(one['found'], ELSEWHERE) or 'none'}")
        print(f"  - earlier only, {counts[EARLIER]:,} lines, {one['of_first']:,} of them with a token of the file's first version: {ranges_of(one['found'], EARLIER) or 'none'}")
        # A first-commit line whose comment holds code of the first version says so here: the second list does not list it again.
        found = dict(one["found"])
        for line in second.get(name, NOTHING)[3]:
            found[line] = (found[line][0], f"{found[line][1]}; {HOLDS_CODE}" if found[line][1] else HOLDS_CODE)
        print(f"  - first commit, in its own first version, {counts[OWN]:,} lines: {ranges_of(found, OWN) or 'none'}")
        print(f"  - first commit, in another measured file's first version, {counts[MOVED]:,} lines: {ranges_of(found, MOVED) or 'none'}")
        if one["kind"] == SOURCE:
            told = {line: (0, named[kind]) for line, kind in one["told"].items()}
            print(f"  - counted by the whole line, where the first version had it, {len(told):,} lines: {ranges_of(told, 0) or 'none'}")
        if name in outside:
            print(f"  - later commits', with text its first commit carried in from another measured file, {len(one['carried']):,} lines: {report.ranges(one['carried']) or 'none'}")
        print(f"  - by the upper bound alone, {len(one['bound']):,} lines, which makes it {counts[OWN] + counts[MOVED] + len(one['bound']):,}: {report.ranges(one['bound']) or 'none'}")
    # The second list: what the lists above cannot hold, because the measure empties strings and leaves comments out.
    counted = {BASE: "in the base", ELSEWHERE: elsewhere.lower(), EARLIER: "earlier only", LATER: "as a later commit's"}
    print()
    print(
        "The second list: text that stands in a first version with its strings and comments, that no file of "
        f"{what} or of an earlier release has as that text, and that is not among the first commit's lines above. "
        "A source is read by its tokens, wherever lines are broken: a line is listed when all its code is of statements of the first version "
        "that no release has, or when the line itself stands in the first version and in no release. Such a statement is found where it stands "
        "in the file token for token, and where a later commit changed it, by its lines that stand as the first version had them. "
        "A configuration file's comment line is held by the line. "
        "A code line is given with its text and with what the lists above counted it as, and a comment line by its number. "
        f"A line whose comment holds code of the first version is listed once: where it is listed for its code, here or among the first commit's lines above, it says `{HOLDS_CODE}` there."
    )
    print()
    totals, files, as_release, marked = collections.Counter(), collections.Counter(), 0, [0, 0]
    for name in printed:
        code, former, comments, first = second.get(name, NOTHING)
        marked[1] += len(first)
        if not (code or former or comments):
            continue
        print(f"- `{name}`: {len(code):,} code lines and {len(comments):,} comment lines" + (f", and {len(former):,} comment lines that hold code of the first version" if former else ""))
        lines = now[name].split("\n")
        for line, kind, place, other, holds in code:
            totals[kind] += 1
            marked[0] += holds
            how = counted[results[name]["kinds"][line]]
            as_release += how != counted[LATER]
            if kind == STRING:
                release, holder, at = place
                version = what if release is pinned else f"DeepStream {release['version']}"
                said = f"only a string differs from `{holder}:{at}` of {version}"
            else:
                said = {COMMENTED: "its code is a release's and its comment is not", OTHER: "other", WITHIN: "of a statement that no release has"}[kind]
            print(f"  - {line:,}, counted {how}" + (f", in the first version of `{other}`" if other else "") + f"; {said}" + (f", and {HOLDS_CODE}" if holds else "") + f": `{lines[line - 1].strip()}`")
        for kind in {kind for _, kind, *_ in code}:
            files[kind] += 1
        for kind, title, held in ((FORMER, "comment lines that hold code of the first version", former), (COMMENT, "comment lines", comments)):
            if held:
                totals[kind] += len(held)
                files[kind] += 1
                print(f"  - {title}, {len(held):,}: {ranges_of({line: (0, other) for line, other in held}, 0)}")
    if not totals:
        print("- none")
    print()
    print(
        f"Second list, {len(printed):,} files printed: {totals[STRING]:,} code lines in {files[STRING]:,} files differ from a release's only in a string, "
        f"{totals[COMMENTED]:,} in {files[COMMENTED]:,} have a release's code and a comment that is not one's, {totals[OTHER]:,} in {files[OTHER]:,} are other, "
        f"{totals[WITHIN]:,} in {files[WITHIN]:,} are listed for their statement alone; {as_release:,} of those code lines are counted above as a release's. "
        f"{totals[COMMENT]:,} comment lines in {files[COMMENT]:,} files, and {totals[FORMER]:,} in {files[FORMER]:,} that hold code of a first version. "
        f"{sum(marked):,} lines more hold such code in their comment and are listed for their code, {marked[0]:,} here and {marked[1]:,} among the first commit's lines above, each marked."
    )

if __name__ == "__main__":
    main()
