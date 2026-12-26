#!/usr/bin/env python3
"""Say where the code of an application file is also found, line by line.

The application shares code with the samples of NVIDIA's DeepStream SDK. A
file that is to be replaced by, or rebuilt on, the file DeepStream publishes
under Apache-2.0 has five kinds of code line, and this script counts them:

- **In the base**: every token of the line is in a run that the file's base
  has. The base is its closest file at the pinned commit, the one
  third_party/deepstream/MANIFEST names.
- **Elsewhere in 9.2**, named for the pinned release: every token is in a
  run that a file of the pinned commit has, and one is in no run of the base.
- **Earlier only**: a token is in a run that an earlier release has and no
  file of the pinned commit has.
- **First commit**: a token is in no release, and was in the file's own
  first version in this repository's history, or in the first version of
  another of the files measured with it. Such text was in a file when it was
  first committed, and the history cannot show it being written. This is the
  residue. A file that began outside the history, as one master made
  after it, is measured from the commit where it began, less what that
  commit carried in from another measured file: that is the other file's
  text.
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
one line, where it still stands as the file's first version had it: the
first version's code lines and the file's are aligned, as a diff aligns
them, and a line the alignment pairs with an equal one is such a line. It is
then counted as its base's when the base has that whole line, as text
elsewhere in the pinned commit or of an earlier release when one of those
has it, and otherwise as the first commit's. These lines are listed. A line
of the first version that is no longer where it was is not told this way: a
line as short as `}` is a line of every file, and only its place says whose
it is. Where such a line is, whole, a line of the file's own first version
and of no release, it is listed with the upper bound below.

A configuration file, by its suffix .yaml, .yml or .txt, is measured by the
line where a source is by the run: a line with its comment lines and blank
lines left out and its white space collapsed is in the base, elsewhere in
the pinned commit, in an earlier release only, in a first version or in none
of them, against the configuration files of the pinned commit, of the
earlier releases and of the history. Its base is the configuration file of
the pinned commit that has the most of its lines. A file of any other kind
is refused by name: nothing is measured as what it is not.

For each file it prints a row: the file's lines, its base, the share of its
runs the base has and the share of the base's runs it has, and the five
counts. Then, for each file, where its first version is and the lines
outside its base: for text elsewhere in 9.2 the file that holds most of the
line, for earlier only the releases, and the first-commit lines by whether
the file's own first version has them or another measured file's. Then the
lines that were counted by the whole line, each with what it was counted as.
For a file that began outside the history, the later commits' lines whose
text its first commit carried in from another measured file. Last come the
lines that only an upper bound counts. A later commit wrote them, and a run
of their text is also in the first version of some file the history added,
whatever the file is: text does get copied out of a file into a new one. Or
the line is, whole, a line of the file's own first version that no release
has, and it stands elsewhere than that version had it. These are given apart
and are not residue. The upper bound is the first-commit lines and these.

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
list. The output says how many files were measured together.

--upstream is a checkout of the repository the manifest names; every source
and configuration file of the pinned commit is read from it, wherever the
checkout stands and wherever in the commit's tree the file is. The pin is
the commit: the manifest's tag named it in the checkout the pin was made
from and gives the release its name, and where a checkout's tag points is
not looked at. A
checkout that does not have the commit is refused. Each --earlier is the
`sources` directory of an earlier release, with the `version` file an
installation keeps beside it. --sdk-sources reads sources in a directory in
place of the pinned commit, as the provenance report does: an installed
SDK's samples are not the pinned commit's throughout, and a 9.2.0
installation's sources have no copy of the public headers, so its counts
differ.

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
import subprocess
import sys

# The report and the pin's reader are beside this file. Python does not always look there: a Bazel test starts
# it with PYTHONSAFEPATH set, and where a link to this file stands they are not.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import sdk_provenance_report as report  # noqa: E402
from sync_deepstream_sources import pinned_commit, read_manifest  # noqa: E402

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


def git(repository, *arguments, **how):
    return subprocess.run(["git", "-C", str(repository), *arguments], capture_output=True, **how)


def said(repository, *arguments):
    """What a git command prints, as text."""
    return git(repository, *arguments).stdout.decode("utf-8", "replace")


def blobs(repository, identities):
    """The bytes of each object named, in order, read by one process."""
    batch = git(repository, "cat-file", "--batch", input=b"".join(identity + b"\n" for identity in identities))
    if batch.returncode != 0:
        sys.exit(f"{repository} cannot read its objects: {batch.stderr.decode(errors='replace').strip()}")
    at = 0
    for identity in identities:
        # Each answer is a line `<object> blob <size>`, the bytes, and a newline.
        end = batch.stdout.find(b"\n", at)
        answer = batch.stdout[at:end].split() if end >= 0 else []
        if len(answer) != 3 or answer[:2] != [identity, b"blob"] or not answer[2].isdigit():
            sys.exit(f"{repository} does not have the file {identity.decode()}")
        yield batch.stdout[end + 1 : end + 1 + int(answer[2])]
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
    """The lines of a file that stand where its first version had them: those an alignment of the two pairs with an equal line.

    `first` is the first version's code lines in order, each as its hash,
    and `mine` the file's, each as (number, hash). The alignment is
    difflib's: the longest stretch of equal lines, then the same on either
    side of it. A line is paired at most once, so no more lines are kept
    than the first version has.
    """
    matcher = difflib.SequenceMatcher(None, first, [whole for _, whole in mine], autojunk=False)
    return {mine[block.b + offset][0] for block in matcher.get_matching_blocks() for offset in range(block.size)}


def files_at(repository, commit):
    """Each file of a commit that the script measures, as (path, kind, bytes): by its suffix, and no link, whose text is where it points."""
    listing = git(repository, "ls-tree", "-r", "-z", commit)
    if listing.returncode != 0:
        sys.exit(f"{repository} cannot list commit {commit}: {listing.stderr.decode(errors='replace').strip()}")
    wanted = []
    for record in listing.stdout.split(b"\0"):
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


def release_of(where, version, files, digests, text_of):
    """A release as the script measures against it, from its files as (name, kind, bytes).

    For each kind, each file's units and the files that hold each unit, as
    the report's reader gives a release's runs. For the sources also the
    whole code lines, each with the first file by name that has it.
    `text_of` gives one file's text again, for the whole lines of a base.
    """
    release = {"sources": where, "version": version, "whole": {}, "text": text_of}
    for kind in (SOURCE, CONFIG):
        release[kind] = {"runs": {}, "owners": collections.defaultdict(list)}
    for name, kind, data in sorted(files, key=lambda file: file[0]):
        text = data.decode("utf-8", "replace")
        tokens, units, _ = read(kind, text)
        release[kind]["runs"][name] = set(units)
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
    tree. Nothing is written out: the files are read from the checkout's
    objects. The report knows a release by the version it states, and the
    pin's is the one the manifest's tag names: the tag is the name the
    commit had in the checkout it was pinned from, and nothing is read from
    where a tag points.
    """
    pinned_commit(checkout, fields)

    def text_of(name):
        return git(checkout, "cat-file", "blob", f"{fields['commit']}:{name}").stdout.decode("utf-8", "replace")

    release = release_of(f"commit {fields['commit'][:12]} of {checkout}", fields["tag"].removeprefix("v"), files_at(checkout, fields["commit"]), digests, text_of)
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
    release = release_of(sources, told["version"], files, digests, lambda name: (sources / name).read_text(errors="replace"))
    # The runs of the sources are the report's, read its way.
    release[SOURCE] = {"runs": told["runs"], "owners": told["owners"]}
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
        found = git(root, "rev-parse", "--verify", "--quiet", "--end-of-options", name + "^{commit}")
        if found.returncode != 0:
            sys.exit(
                f"{root} does not have commit {name}. The script reads this repository's history, which an export or a shallow "
                f"clone lacks; `git fetch origin tag history/pre-squash-pull-2` brings the history the default names"
            )
        self.tip = found.stdout.decode().strip()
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
        if listing.returncode != 0:
            sys.exit(f"{self.root} cannot read its history: {listing.stderr.decode(errors='replace').strip()}")
        items, commit, index = listing.stdout.split(b"\0"), None, 0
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
        shown = git(self.root, "cat-file", "blob", f"{commit}:{path}")
        if shown.returncode == 0:
            return shown.stdout
        if missing is not None:
            return missing
        sys.exit(f"{self.root} cannot read `{path}` as commit {commit[:12]} has it: {shown.stderr.decode(errors='replace').strip() or 'git gave nothing'}")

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
            if git(self.root, "merge-base", "--is-ancestor", renamed, commit).returncode == 0:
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
        if log.returncode != 0:
            sys.exit(f"{self.root} cannot read the history of {self.tip}: {log.stderr.decode(errors='replace').strip()}")
        # A commit is `@<commit>`; each file it adds is `:<old mode> <new mode> <old object> <new object> A` and then its path.
        added, commit, fields = [], None, None
        for item in log.stdout.split(b"\0"):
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


def measure(name, kind, text, pinned, earlier, own, holders, whole):
    """One file against the pinned commit, the earlier releases and the first versions: its row, and where its lines are found.

    `own` is what the file's first version gives: its `units`, for a source
    its `lines` in order, and for a file that began outside the history the
    `carried` units and lines its first commit took from another measured
    file. `holders` maps each unit of a first version to the measured files
    whose first version has it, and `whole` is the text of every file the
    history added whole. Returns the base, which is the closest file of the
    pinned commit, as the report chooses it for a source, or None, with the
    two shares; how many lines are of each kind; each line outside the base
    with its kind and what holds it; how many earlier-only lines the file's
    own first version already had; the lines counted by the whole line,
    each with its kind; the lines that only the upper bound counts; and a
    later commit's lines whose text the first commit carried in.
    """
    tokens, units, span = read(kind, text)
    ours = set(units)
    release = pinned[kind]
    shared, _ = report.shared_with(ours, release)
    best = (report.closest(shared, ours, release) if kind == SOURCE else closest_config(shared)) if ours else None
    others = Others(holders, name)
    places = (release["runs"][best[0]] if best else (), release["owners"], set().union(*(one[kind]["owners"] for one in earlier)), own["units"], others)
    kinds, held, of_first, bounded, brought = {}, {}, set(), set(), set()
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
        base = {line for _, line in whole_lines(report.tokens_of(pinned["text"](best[0])))} if best else set()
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
        "row": bool(best and best[2]),
        "of_ours": best[1] / len(ours) if best else 0.0,
        "of_theirs": best[1] / max(len(release["runs"][best[0]]), 1) if best else 0.0,
        "counts": {one: sum(1 for line in kinds.values() if line == one) for one in COUNTED},
        "found": found,
        "of_first": sum(1 for line in of_first if kinds[line] == EARLIER),
        "told": told,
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


def listed(path):
    """The files a list names, one to a line from the repository's root: no blank line and no line that begins with `#`."""
    if not path.is_file():
        sys.exit(
            f"No list of the files measured together at {path}. A file's counts depend on the files measured with it, so the "
            f"script measures the ones {TOGETHER} lists; --together names another list"
        )
    names = [line.strip() for line in path.read_text().splitlines()]
    names = [name for name in names if name and not name.startswith("#")]
    twice = sorted({name for name in names if names.count(name) > 1})
    if twice:
        sys.exit(f"{path} lists {', '.join(twice)} more than once")
    return names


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
    beside = [name for name in dict.fromkeys(arguments.files) if name not in together]
    measured, printed = together + beside, list(dict.fromkeys(arguments.files)) or together
    missing = [name for name in measured if not (arguments.root / name).is_file()]
    if missing:
        sys.exit(f"No file {', '.join(missing)} under {arguments.root}")
    unknown = [name for name in measured if not kind_of(name)]
    if unknown:
        sys.exit(
            f"{', '.join(unknown)}: not measured. The script measures a source ({', '.join(sorted(report.SUFFIXES))}) by its runs of code "
            f"tokens and a configuration file ({', '.join(CONFIGS)}) by its lines, and takes a file of another kind for neither"
        )
    fields = read_manifest(arguments.root / "third_party/deepstream/MANIFEST")[0]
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
    versions = [one["version"] for one in earlier] + [pinned["version"]]
    firsts, where, outside, copies = {}, {}, {}, set()
    for name in measured:
        kind = kind_of(name)
        commit, path, apart, copied = history.first_version(name)
        data = history.text(commit, path) if path else b""
        tokens, units, _ = read(kind, data.decode("utf-8", "replace"))
        firsts[name] = {"units": set(units), "lines": [line for _, line in whole_lines(tokens)] if kind == SOURCE else [], "carried": set(), "carried_lines": set()}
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
        for other in measured:
            if other != name and kind_of(other) == kind_of(name):
                tokens, units, _ = read(kind_of(other), history.text(parent, history.path_at(other, parent), missing=b"").decode("utf-8", "replace"))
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
    for name in sorted(measured):
        if name not in outside and name not in copies:
            for unit in firsts[name]["units"]:
                holders[kind_of(name)][unit].append(name)
    results = {
        name: measure(name, kind_of(name), (arguments.root / name).read_text(errors="replace"), pinned, earlier, firsts[name], holders[kind_of(name)], whole)
        for name in printed
    }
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
            base = "none" if one["base"] is None else f"`{one['base']}`" + ("" if one["row"] else ", which makes no row of the report")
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
        print(f"  - first commit, in its own first version, {counts[OWN]:,} lines: {ranges_of(one['found'], OWN) or 'none'}")
        print(f"  - first commit, in another measured file's first version, {counts[MOVED]:,} lines: {ranges_of(one['found'], MOVED) or 'none'}")
        if one["kind"] == SOURCE:
            told = {line: (0, named[kind]) for line, kind in one["told"].items()}
            print(f"  - counted by the whole line, where the first version had it, {len(told):,} lines: {ranges_of(told, 0) or 'none'}")
        if name in outside:
            print(f"  - later commits', with text its first commit carried in from another measured file, {len(one['carried']):,} lines: {report.ranges(one['carried']) or 'none'}")
        print(f"  - by the upper bound alone, {len(one['bound']):,} lines, which makes it {counts[OWN] + counts[MOVED] + len(one['bound']):,}: {report.ranges(one['bound']) or 'none'}")


if __name__ == "__main__":
    main()
