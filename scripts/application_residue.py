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
  another of the files named with it. Such text was in a file when it was
  first committed, and the history cannot show it being written. This is the
  residue. A file that began outside the history, as one master made
  after it, is measured from the commit where it began, less what that
  commit carried in from another named file: that is the other file's text.
- **Later commits**: the rest. No release has the text, and a commit after
  the file's first one wrote it.

A run is ten consecutive code tokens, comments removed and string contents
emptied: the measure of scripts/sdk_provenance_report.py, whose tokenizer,
runs and choice of the closest file this script imports, so that the two
cannot disagree. A token is in a run when one of the ten runs that hold it is
that run. A line with tokens of several kinds counts once, as the first of
earlier only, first commit, later commits, elsewhere, in the base. Blank
lines and comments are not counted.

For each file it prints a row: the file's lines, its base, the share of its
runs the base has and the share of the base's runs it has, and the five
counts. Then, for each file, where its first version is and the lines
outside its base: for text elsewhere in 9.2 the file that holds most of the
line, for earlier only the releases, and the first-commit lines by whether
the file's own first version has them or another named file's. For a file
that began outside the history, the later commits' lines whose text its
first commit carried in from another named file. Last come the lines that
only an upper bound counts: a later commit wrote them, and
their text is also in the first version of some source file the history
added, whatever the file is. Text does get copied out of a file into a new
one, so these are given apart and are not residue. The upper bound is the
first-commit lines and these.

    git fetch origin tag history/pre-squash-pull-2
    scripts/application_residue.py --upstream ~/src/DeepStream \\
        --earlier ~/sdk/deepstream-7.1/sources --earlier ~/sdk/deepstream-8.0/sources \\
        --earlier ~/sdk/deepstream-9.1/sources \\
        src/apps/apps-common/deepstream_sinks.h src/apps/hstream-cli/deepstream_app.h

--upstream is a checkout of the repository the manifest names; every source
file of the pinned commit is read from it, wherever the checkout stands and
wherever in the commit's tree the file is. Each --earlier is the `sources`
directory of an earlier release, with the `version` file an installation
keeps beside it. --sdk-sources reads sources in a directory in place of the
pinned commit, as the provenance report does: an installed SDK's samples are
not the tag's throughout, and a 9.2.0 installation's sources have no copy of
the public headers, so its counts differ.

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
kind moved it. A copy is not followed: a file that a commit makes as a copy
of another begins at that commit, whatever it was copied from. A file that
began outside the history, in a commit other than the one that holds it,
has its first version in that commit. Of that version, the text another
named file had just before, under the name it had then, is not the file's
own, and such a file gives no other file a first version.

What the counts cannot say: a run of ten tokens can be shared by chance; a
short edit hides its neighbours, and a line that ends in `;` shares a run
with the nine tokens after it; and text taken in a later commit from a
source that is in none of the releases read counts as written by that
commit.
"""

import argparse
import collections
import hashlib
import pathlib
import subprocess
import sys

# The report and the pin's reader are beside this file. Python does not always look there: a Bazel test starts
# it with PYTHONSAFEPATH set, and where a link to this file stands they are not.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import sdk_provenance_report as report  # noqa: E402
from sync_deepstream_sources import pinned_commit, read_manifest  # noqa: E402

# The tag that names the head of pull request 2, 0e383deeb: the last of the 1,609 commits in which the
# application came into this repository. Master holds them as one commit, 8c1fdf27d, which has the same tree.
HISTORY = "history/pre-squash-pull-2"
# The six kinds a token can be, in the order it is looked for: the base, the pinned commit, the earlier
# releases, the file's own first version, another named file's, none. A row counts the fourth and the fifth
# together, as the first commit's.
BASE, ELSEWHERE, EARLIER, OWN, MOVED, LATER = range(6)
# The order in which a line with tokens of several kinds is counted: as the first of these.
COUNTED = (EARLIER, OWN, MOVED, LATER, ELSEWHERE, BASE)


def git(repository, *arguments, **how):
    return subprocess.run(["git", "-C", str(repository), "-c", "core.quotePath=false", *arguments], capture_output=True, **how)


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


def is_source(mode, name):
    """Whether a file of a commit is one the report counts: a source by its suffix, and no link, whose text is where it points."""
    return mode != b"120000" and pathlib.PurePosixPath(name).suffix in report.SUFFIXES


def sources_at(repository, commit):
    """Each source file of a commit, as (path, bytes)."""
    listing = git(repository, "ls-tree", "-r", "-z", commit)
    if listing.returncode != 0:
        sys.exit(f"{repository} cannot list commit {commit}: {listing.stderr.decode(errors='replace').strip()}")
    wanted = []
    for record in listing.stdout.split(b"\0"):
        if not record:
            continue
        # `<mode> <type> <object>`, a tab, and the path.
        entry, _, name = record.partition(b"\t")
        mode, kind, identity = entry.split()
        name = name.decode("utf-8", "replace")
        if kind == b"blob" and is_source(mode, name):
            wanted.append((identity, name))
    for (_, name), data in zip(wanted, blobs(repository, [identity for identity, _ in wanted])):
        yield name, data


def read_pinned(checkout, fields, digests):
    """The release that is the pinned commit, as the report's reader makes one of a directory.

    Every source file of the commit, wherever in its tree, with its runs, and
    the files that hold each run. Nothing is written out: the files are read
    from the checkout's objects. The report knows a release by the version it
    states, and the pin's is its tag's.
    """
    pinned_commit(checkout, fields)
    version, runs = fields["tag"].removeprefix("v"), {}
    for name, data in sources_at(checkout, fields["commit"]):
        runs[name] = report.runs_of(data.decode("utf-8", "replace"))
        digests[hashlib.sha256(data).hexdigest()].add(version)
    if not runs:
        sys.exit(f"No sources in {checkout} at {fields['commit']}")
    owners = collections.defaultdict(list)
    for name in sorted(runs):
        for run in runs[name]:
            owners[run].append(name)
    return {"sources": f"{fields['tag']} of {checkout}", "version": version, "runs": runs, "owners": owners}


def read_directory(sources, digests):
    """A release whose sources are in a directory, as the report reads it, with each file's bytes noted for what is one byte for byte."""
    release = report.read_release(sources)
    for path in sources.rglob("*"):
        if path.suffix in report.SUFFIXES and path.is_file():
            digests[hashlib.sha256(path.read_bytes()).hexdigest()].add(release["version"])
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
        self.moves, self.lives = {}, {}

    def moved_from(self, commit, path):
        """Where a file a commit adds was before it, when the commit deletes exactly one file of the same name and kind.

        That is a move git does not see, because the file was changed on the
        way: reformatted, or a C source made a C++ one.
        """

        def name_and_kind(path):
            pure = pathlib.PurePosixPath(path)
            return pure.stem, "header" if pure.suffix in (".h", ".hpp") else "source" if pure.suffix in (".c", ".cc", ".cpp") else pure.suffix

        if commit not in self.moves:
            deleted, added = collections.defaultdict(list), []
            for line in said(self.root, "show", "--format=", "--name-status", "-M", "-l0", commit).splitlines():
                status, _, name = line.partition("\t")
                if status == "D":
                    deleted[name_and_kind(name)].append(name)
                elif status == "A":
                    added.append(name)
            self.moves[commit] = {name: deleted[name_and_kind(name)][0] for name in added if len(deleted[name_and_kind(name)]) == 1}
        return self.moves[commit].get(path)

    def since(self, name):
        """A file on the branch read, from its name today: where it began there, its path then, and its renames since.

        (commit, path, renames): the commit that added the file or made it
        as a copy of another, its path there, and each rename since as
        (commit, the path before it), newest first. The commit is None for a
        file HEAD's history does not have. Git follows a copy into the file
        it was copied from, and this does not: a copy is a file's beginning.
        """
        if name not in self.lives:
            commit, path, renames = None, name, []
            for line in said(self.root, "log", "--follow", "-M", "--diff-filter=ARC", "--format=@%H", "--name-status", "HEAD", "--", name).splitlines():
                if line.startswith("@"):
                    commit = line[1:]
                elif line[:1] == "R":
                    path = line.split("\t")[1]
                    renames.append((commit, path))
                elif line[:1] == "A":
                    path = line.split("\t")[1]
                elif line[:1] == "C":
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
        """A file's first version, from its name today: (commit, path, whether it began outside the history).

        From HEAD back to the commit where the file began here, renames
        followed. If that is the one commit that holds the history, on from
        the history's last commit, through renames and through a move git
        does not see. Any other commit began the file outside the history,
        and its first version is as that commit has it. (None, None, False)
        for a file HEAD's history does not have.
        """
        commit, path, _ = self.since(name)
        if commit is None:
            return None, None, False
        if commit != self.squash:
            return commit, path, True
        # Where the history's own commits say nothing of the file, it is as the one commit has it.
        tip, found = self.tip, (commit, path)
        while True:
            commit, last, copied = None, path, False
            for line in said(self.root, "log", "--follow", "-M", "--format=@%H", "--name-status", tip, "--", path).splitlines():
                if line.startswith("@"):
                    if copied:
                        break
                    commit = line[1:]
                elif line.strip() and commit:
                    parts = line.split("\t")
                    last = parts[1] if parts[0].startswith("R") else parts[-1]
                    # A file made as a copy of another is a file of its own, and its history ends where it was made.
                    copied = parts[0].startswith("C")
            if commit is None:
                return (*found, False)
            found = (commit, last)
            before = None if copied else self.moved_from(commit, last)
            if not before:
                return (*found, False)
            tip, path = commit + "^", before

    def text(self, commit, path):
        return git(self.root, "cat-file", "blob", f"{commit}:{path}").stdout

    def added_whole(self):
        """The runs of every source file a commit of the history added, as it added it, that the history's last tree still has.

        A file a commit moved in a way git does not see is not added by it.
        This is what the upper bound counts beside a file's own first version.
        """
        at_tip = set()
        for _, data in sources_at(self.root, self.tip):
            at_tip.update(report.runs_of(data.decode("utf-8", "replace")))
        log = git(self.root, "log", "--reverse", "-M", "-l0", "--diff-filter=A", "--raw", "-z", "--no-abbrev", "--format=@%H", self.tip, "^" + self.squash)
        if log.returncode != 0:
            sys.exit(f"{self.root} cannot read the history of {self.tip}: {log.stderr.decode(errors='replace').strip()}")
        # A commit is `@<commit>`; each file it adds is `:<old mode> <new mode> <old object> <new object> A` and then its path.
        added, commit, fields = [], None, None
        for item in log.stdout.split(b"\0"):
            if fields:
                path = item.decode("utf-8", "replace")
                if is_source(fields[1], path) and not self.moved_from(commit, path):
                    added.append(fields[3])
                fields = None
            elif item.lstrip(b"\n").startswith(b"@"):
                commit = item.lstrip(b"\n")[1:].decode()
            elif item.lstrip(b"\n").startswith(b":"):
                fields = item.split()
        runs = set()
        for data in blobs(self.root, added):
            runs.update(at_tip.intersection(report.runs_of(data.decode("utf-8", "replace"))))
        return runs, len(added)


def measure(name, text, pinned, earlier, firsts, donors, whole, carried):
    """One file against the pinned commit, the earlier releases and the first versions: its row, and where its lines are found.

    `firsts` maps each file named to the runs of its own first version,
    `donors` to the runs another file can have taken from it, `whole` is the
    runs of every file the history added whole, and `carried` the runs this
    file's first commit took from another named file. Returns the base,
    which is the closest file of the pinned commit as the report chooses it,
    or None, with the two shares; how many code lines are of each kind; each
    line outside the base with its kind and what holds it; how many
    earlier-only lines hold a token of the file's own first version; the
    lines that only the upper bound counts, which are a later commit's with
    a token in a run of `whole`; and a later commit's lines with a token in
    a run of `carried`.
    """
    tokens = report.tokens_of(text)
    hashes = report.run_hashes(tokens)
    ours = set(hashes)
    shared, _ = report.shared_with(ours, pinned)
    best = report.closest(shared, ours, pinned) if ours else None
    others = collections.defaultdict(list)
    for other in sorted(donors):
        if other != name:
            for run in donors[other]:
                others[run].append(other)
    places = (pinned["runs"][best[0]] if best else (), pinned["owners"], set().union(*(one["owners"] for one in earlier)), firsts[name], others)
    kinds, held, of_first, bounded, brought = {}, {}, set(), set(), set()
    for index, (_, line) in enumerate(tokens):
        # The runs that hold this token: those that begin on it and on the nine before it.
        holding = hashes[max(0, index - report.RUN + 1) : index + 1]
        kind = next((which for which, runs in enumerate(places) if any(run in runs for run in holding)), LATER)
        if kind == EARLIER and any(run in firsts[name] for run in holding):
            of_first.add(line)
        if kind == LATER and any(run in whole for run in holding):
            bounded.add(line)
        if kind == LATER and any(run in carried for run in holding):
            brought.add(line)
        if line not in kinds or COUNTED.index(kind) < COUNTED.index(kinds[line]):
            kinds[line], held[line] = kind, collections.Counter()
        if kind != kinds[line]:
            continue
        if kind == ELSEWHERE:
            held[line].update({holder for run in holding for holder in pinned["owners"].get(run, ())})
        elif kind == EARLIER:
            held[line].update(one["version"] for one in earlier if any(run in one["owners"] for run in holding))
        elif kind == MOVED:
            held[line].update({holder for run in holding for holder in others.get(run, ())})
    found = {}
    for line, kind in kinds.items():
        if kind in (ELSEWHERE, MOVED):
            # The file that holds the most of the line's tokens, and of two that hold as many the first by name.
            found[line] = (kind, min(held[line].items(), key=lambda item: (-item[1], item[0]))[0])
        elif kind == EARLIER:
            found[line] = (kind, ", ".join(one["version"] for one in earlier if one["version"] in held[line]))
        elif kind == OWN:
            found[line] = (kind, None)
    return {
        "lines": report.line_count(text),
        "base": best[0] if best else None,
        "row": bool(best and best[2]),
        "of_ours": best[1] / len(ours) if best else 0.0,
        "of_theirs": best[1] / max(len(pinned["runs"][best[0]]), 1) if best else 0.0,
        "counts": {kind: sum(1 for one in kinds.values() if one == kind) for kind in COUNTED},
        "found": found,
        "of_first": sum(1 for line in of_first if kinds[line] == EARLIER),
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


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    against = parser.add_mutually_exclusive_group(required=True)
    against.add_argument("--upstream", type=pathlib.Path, help="a checkout of the repository the manifest names, with the pinned commit")
    against.add_argument("--sdk-sources", type=pathlib.Path, help="sources in a directory, to measure against in place of the pinned commit")
    parser.add_argument("--earlier", action="append", default=[], type=pathlib.Path, help="the sources of an earlier release, once for each")
    parser.add_argument("--history", default=HISTORY, help="the last commit of the history that says which text came with a file's first commit")
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    parser.add_argument("files", nargs="+", metavar="FILE", help="a file of this repository, named from its root")
    arguments = parser.parse_args()
    missing = [name for name in arguments.files if not (arguments.root / name).is_file()]
    if missing:
        sys.exit(f"No file {', '.join(missing)} under {arguments.root}")
    fields = read_manifest(arguments.root / "third_party/deepstream/MANIFEST")[0]
    # Which releases have a file with these bytes: a first version that is a release's file says where it was taken from.
    digests = collections.defaultdict(set)
    if arguments.upstream:
        pinned = read_pinned(arguments.upstream, fields, digests)
        what = f"`{fields['tag']}`"
        print(f"Against {fields['repository']} at {fields['tag']} ({fields['commit'][:12]}): {len(pinned['runs']):,} source files.")
    else:
        pinned = read_directory(arguments.sdk_sources, digests)
        what = f"DeepStream {pinned['version']}"
        print(f"Against the sources of DeepStream {pinned['version']} under {arguments.sdk_sources}, which are not the pin's: {len(pinned['runs']):,} source files.")
    earlier = report.in_order([read_directory(sources, digests) for sources in arguments.earlier], pinned)
    print("Earlier releases: " + (", ".join(f"{one['version']} ({len(one['runs']):,} source files)" for one in earlier) or "none read") + ".")
    history = History(arguments.root, arguments.history)
    whole, added = history.added_whole()
    print(f"History: {history.tip[:12]}, which {history.squash[:12]} holds as one commit; its commits added {added:,} source files.")
    versions = [one["version"] for one in earlier] + [pinned["version"]]
    firsts, where, outside = {}, {}, {}
    for name in dict.fromkeys(arguments.files):
        commit, path, apart = history.first_version(name)
        data = history.text(commit, path) if path else b""
        firsts[name] = report.runs_of(data.decode("utf-8", "replace")) if path else set()
        same = [version for version in versions if version in digests.get(hashlib.sha256(data).hexdigest(), ())] if path else []
        if apart:
            outside[name] = commit
        where[name] = (
            f"first committed by {commit[:9]} as `{path}`"
            + (f", which is the file of DeepStream {' and '.join(same)} byte for byte" if same else "")
            + (", outside the history" if apart else "")
            if path
            else "not in HEAD's history: it has no first version of its own"
        )
    # A file that began outside the history: what its first commit carried in from another named file, as that
    # file stood just before under the name it had then, is that file's text and not new with this one.
    carried = {}
    for name, commit in outside.items():
        parent, before = commit + "^", set()
        for other in firsts:
            if other != name:
                before.update(report.runs_of(history.text(parent, history.path_at(other, parent)).decode("utf-8", "replace")))
        carried[name], firsts[name] = firsts[name] & before, firsts[name] - before
    # Such a file gives no other file a first version: text moves in from the files the history began.
    donors = {name: set() if name in outside else runs for name, runs in firsts.items()}
    measured = {
        name: measure(name, (arguments.root / name).read_text(errors="replace"), pinned, earlier, firsts, donors, whole, carried.get(name, set()))
        for name in firsts
    }
    # The second count is named for the release: `Elsewhere in 9.2` against 9.2.0.
    elsewhere = "Elsewhere in " + ".".join(pinned["version"].split(".")[:2])

    def count(one):
        """The five counts of a row: the first commit's is the file's own first version and the other named files'."""
        counts = one["counts"]
        return counts[BASE], counts[ELSEWHERE], counts[EARLIER], counts[OWN] + counts[MOVED], counts[LATER]

    print()
    print(f"| File | Lines | Its base at {what} | Of ours | Of theirs | In the base | {elsewhere} | Earlier only | First commit | Later commits |")
    print("| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for name, one in measured.items():
        base = "none" if one["base"] is None else f"`{one['base']}`" + ("" if one["row"] else ", which makes no row of the report")
        print(f"| `{name}` | {one['lines']:,} | {base} | {one['of_ours']:.0%} | {one['of_theirs']:.0%} | " + " | ".join(f"{number:,}" for number in count(one)) + " |")
    if len(measured) > 1:
        totals = " | ".join(f"**{sum(count(one)[index] for one in measured.values()):,}**" for index in range(5))
        print(f"| **{len(measured)} files** | **{sum(one['lines'] for one in measured.values()):,}** | | | | {totals} |")
    print()
    print("Lines outside a file's base, and what holds their text:")
    print()
    for name, one in measured.items():
        counts = one["counts"]
        print(f"- `{name}`: {where[name]}")
        print(f"  - {elsewhere.lower()}, {counts[ELSEWHERE]:,} lines: {ranges_of(one['found'], ELSEWHERE) or 'none'}")
        print(f"  - earlier only, {counts[EARLIER]:,} lines, {one['of_first']:,} of them with a token of the file's first version: {ranges_of(one['found'], EARLIER) or 'none'}")
        print(f"  - first commit, in its own first version, {counts[OWN]:,} lines: {ranges_of(one['found'], OWN) or 'none'}")
        print(f"  - first commit, in another named file's first version, {counts[MOVED]:,} lines: {ranges_of(one['found'], MOVED) or 'none'}")
        if name in outside:
            print(f"  - later commits', with text its first commit carried in from another named file, {len(one['carried']):,} lines: {report.ranges(one['carried']) or 'none'}")
        print(f"  - by the upper bound alone, {len(one['bound']):,} lines, which makes it {counts[OWN] + counts[MOVED] + len(one['bound']):,}: {report.ranges(one['bound']) or 'none'}")


if __name__ == "__main__":
    main()
