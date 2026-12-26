#!/usr/bin/env python3
"""application_residue.py counts each line of a file once, as the right one of its five kinds.

The test makes a small tree: a repository, a checkout of an upstream
repository whose pinned commit is tagged and which has moved on since, and
three earlier releases as directories. The repository's master holds a branch
as one commit, as this repository's does. The branch adds a file with text of
its own, edits it, moves it in a way git does not see and renames it; it adds
a file that is a release's and edits it, a file that is another measured
here, one that came in whole, copies of its own files and of one master had
before it, and it removes a file. It removes a file and adds it again with
another text, makes two C sources C++ ones, one with most of its text and one
with little, and keeps a file whose name git quotes. The commit that joins
its two sides adds a file that no other commit adds. After the one commit
master renames a file, and renames it again in a commit that also makes
four: one with text it takes from the renamed file, one that is all text
taken out of it, one as a copy, and one of short lines.

Every statement in them is ten tokens that begin with a name and end with a
number of its own. A run of ten tokens is then one statement, or holds the
end of one and the beginning of the next, so it is found only where that
statement is, or where the two follow each other, and each line of the
measured file is of the kind its statements were put in. Real code is not so
tidy: a line that ends in `;` shares a run with the nine tokens after it,
and is counted with them. The short lines are four tokens each, too few for
a run: the runs know such a line only with its neighbours, and the cases for
the whole line are made of them. Two configuration files are measured by the
line, one of them made as a copy of the other. One file is written as code
is, with strings, comments and statements that end: the runs take nearly all
of it for a release's, and the second list's cases are its lines. The
repositories are made with git, which the test needs.

The test also holds this repository's own list of the files measured
together to the pin's manifest, where it finds the two beside itself.
"""

import os
import pathlib
import shlex
import shutil
import subprocess
import sys
import tempfile

# The report's functions say what the script's row has to be, and one case calls the script's own reader of a
# first version. Bazel runs this file from a directory of links.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import application_residue as measured_by  # noqa: E402
import sdk_provenance_report as report  # noqa: E402
from sync_deepstream_sources import read_manifest  # noqa: E402

SCRIPT = pathlib.Path(__file__).with_name("application_residue.py")
# Git as the test and the script run it: with no configuration of the host's or the user's, an author of
# its own and one date, so that the repositories the test makes have the same commits every time. With one
# date for every commit, git's order by date says nothing: the script has to take a file's commits in the
# order of the history itself.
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


def short(*names):
    """One short statement for each name, each on a line of its own: four tokens, which is too few for a run."""
    return "".join(f"{name} = {NUMBERS.setdefault(name, len(NUMBERS) + 1001)};\n" for name in names)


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
    + lines("moved_one")  # 21: in the first version of another file measured
    + lines("written_one")  # 22: a later commit wrote it; a file that came in whole afterwards has it too
    + lines("gone_one")  # 23: in the file's own first version, though the history's last commit lacks it
    + lines("since_two")  # 24: nowhere but in the file, and in what the pinned commit has that is not a source
    + lines("whole_one")  # 25: in the first version of a file that is not measured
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
    + lines("moved_gone")  # 39: in the first version of another file measured, though the history's last commit lacks it
    + statements("first_five", "whole_one")  # 40: as the first commit's, and not again for what a file that came in whole has of it
    + statements("since_thirteen", "base_three")  # 41: as a later commit's alone: what a first version has of it is its base's text
    + lines("late_one")  # 42: in the first version of a file master made after the history, which gives no file a first version
    + statements("moved_two", "other_one", "other_two")  # 43: as the first commit's, of the other file, though more of it is another file's of the pinned commit
)
# One statement of the pinned commit's, which is too little for a row of the report; and none.
SMALL = lines("base_two", "since_nine", "since_ten")
ALONE = lines("since_eleven", "since_twelve")
# A file of short lines, as its first commit had it: three that its base has together, which make runs, and
# then lines of its own and lines a release has by itself, each too short for a run.
BRIEF_FIRST = short("s_base_a", "s_base_b", "s_base_c", "s_keep_a", "s_keep_b", "s_rel_base", "s_rel_other", "s_rel_early", "s_keep_c", "s_moved", "s_gone")
# As a later commit of the branch leaves it: without its last line, and with one more.
BRIEF_EDITED = BRIEF_FIRST.replace(short("s_gone"), "") + short("s_edit")
# And as it is measured. A later line stands between every two of the first version's, so no run of ten
# tokens is one the first version has, or a release, but for the three lines of the base that stand together.
BRIEF_NOW = (
    short("s_moved")  # 1: a line of the first version, which has moved: not where it was, so the upper bound's
    + short("s_gone")  # 2: the same, and the history's last tree has no such line: the first version's all the same
    + short("s_rel_other")  # 3: a later commit's line that a release has whole: not where the first version had it, so a later commit's
    + short("s_base_a", "s_base_b", "s_base_c")  # 4-6: the base's, by their runs
    + short("s_late_a", "s_keep_a")  # 7, 8: the first version's line where it was, in no release: the first commit's
    + short("s_late_b", "s_keep_b")  # 9, 10: the same
    + short("s_late_c", "s_rel_base")  # 11, 12: where it was, and the base has the line: the base's
    + short("s_late_d", "s_rel_other")  # 13, 14: where it was, and another file of the pinned commit has it
    + short("s_late_e", "s_rel_early")  # 15, 16: where it was, and an earlier release alone has it
    + short("s_late_f", "s_keep_c")  # 17, 18: the first commit's
    + short("s_late_g", "s_whole")  # 19, 20: a later line that is, whole, a line of a file that came in whole: too short for a run, and no bound's
    + short("s_late_h")  # 21
    + short("s_rel_early")  # 22: an earlier release's line where the first version did not have it: a later commit's, and no bound's
)
# A file master makes after the history, of short lines. Two are lines the file above had just before: one
# from its first version and one a later commit wrote there.
BRIEFLATE_FIRST = short("q_own_a", "s_keep_a", "q_own_b", "s_edit")
BRIEFLATE_NOW = (
    short("s_edit")  # 1: a line the first commit carried in, where the first version did not have it: a later commit's, and no bound's
    + short("q_late_a", "q_own_a")  # 2, 3: new with the file, where it was: the first commit's
    + short("q_late_b", "s_keep_a")  # 4, 5: carried in from the file above: that file's text, and here a later commit's
    + short("q_late_c", "q_own_b")  # 6, 7: the first commit's
    + short("q_late_d", "s_edit")  # 8, 9: carried in
)
# The second list's cases: a file whose lines have strings and comments, which the measure empties and leaves
# out. What the pinned commit has: every line of it is one of the file's with another string, another comment or
# another line break, so the runs take the file for the release's from its first line to its last but one.
WORDS_THEIRS = (
    "count = total(first, second) + 2;\n"  # 1
    'element = make_element("queue", "sample_queue");\n'  # 2
    "if (!element) {\n"  # 3
    "  report(\"Failed to create 'sample_queue'\");\n"  # 4
    "}\n"  # 5
    'set_property(element, "name",\n'  # 6
    "    NULL);\n"  # 7
    "value = read_as<gint>(node); /* how the release reads it */\n"  # 8
    "depth = deepest(/* of the two */ first, second) + 3;\n"  # 9
    'caps = new_caps("format", G_TYPE_INT, theirs->width, NULL);\n'  # 10
    "for (first = 0; first < second; first++) show(second, first);\n"  # 11
    "#define SHOW(first, second) show(first, second, first, second, first, \\\n"  # 12
    "    second, first, second, first, second, first, second)\n"  # 13
    "// What the release says of it.\n"  # 14
    "level = lowest(first, second) + 1;\n"  # 15
)
# A file of the pinned commit that comes before that one by name, with a line that is the same with its string
# emptied: a line that differs from the release's only in a string is named with its base's line, not this one.
WORDS_BEFORE = 'report("Something else");\n'
# What two earlier releases have and the pinned commit does not: a line each, the same but for its string.
WORDS_EARLIER = {"1.0.0": 'legacy = old_call("theirs", first, second);\n', "2.0.0": 'legacy = old_call("theirs, later", first, second);\n'}
# The file as its first commit had it, in three parts: what a later commit leaves as it is, a statement it breaks
# over other lines, and a line it makes a comment.
WORDS_HEAD = (
    'element = make_element("queue", "our_queue");\n'  # 1: the release's line 2 with another string
    "if (!element) {\n"  # 2: the release's
    "  report(\"Failed to create 'our_queue'\"); // ours\n"  # 3: the release's line 4 with another string, and a comment
    "}\n"  # 4: the release's
    'set_property(element, "name", NULL);\n'  # 5: the release's statement, which the release breaks over two lines
    "value = read_as<gint>(node); // why we read it\n"  # 6: the release's code, with a comment of its own
    "depth = deepest(first, second) + 3;\n"  # 7: the release's code, in which the release has a comment
)
# The release's line 10 with one name of its own, which the runs give to the first commit with the line it is on.
# The rest of the statement is the release's to the runs, and no release has the statement.
WORDS_CAPS_FIRST = 'caps = new_caps("format",\n    G_TYPE_INT, ours->width,\n    NULL);\n'
# As a later commit breaks its lines: lines 8 to 12. No line of it stands whole in the first version but the last,
# and each but line 11 is, by itself, text a release has.
WORDS_CAPS_NOW = 'caps = new_caps(\n    "format",\n    G_TYPE_INT,\n    ours->width,\n    NULL);\n'
# The release's line 11 with two arguments the other way round, on two lines: lines 13 and 14. The statement has
# a `;` in its parentheses, which does not end it. Its first line is the release's by itself and to the runs, and
# its second the first commit's to the runs.
WORDS_LOOP = "for (first = 0; first < second; first++)\n    show(first, second);\n"
WORDS_TAIL = (
    "#define SHOW(first, second) show(first, second, first, second, first, second, first, second, first, second, first, second)\n"  # 15: the release's, which the release continues on a second line
    "// A declaration we keep out: old_value = read(node);\n"  # 16: a comment no release has
    "// What the release says of it.\n"  # 17: a comment the release has
    "// count = total ( first , second ) + 2 ;\n"  # 18: the release's line 1 as a comment, token for token: a comment no release has
    "level = lowest(first, second) + 1; count = total(first, second) + 2;\n"  # 19: two statements of the release's that no release has one after the other
    'legacy = old_call("ours", first, second);\n'  # 20: two earlier releases' line with another string
)
# Two lines of the first version that no release has, which a later commit makes comments: the first whole, on
# line 21, and the second in two comments that do not follow each other, on lines 22 and 24, which is not that line.
WORDS_DEFINES = '#define OURS_ELEMENT "ours"\n#define SPLIT_ELEMENT "split"\n'
# Two more statements of the first version that no release has. The first is on two lines, with a comment in
# it, and a later commit writes code of its own after it on the second of them, which is a line of the release's
# by itself. The second stands in the first version twice: as code, and as a comment on the line after it.
WORDS_OURS = "ours_call(first, /* then */\n    NULL);\n"
WORDS_KEPT_OUT = "kept_out = read(node);\n// kept_out = read(node);\n"
# Two lines that have code and a comment that holds code of the first version. The first has two statements
# that no release has, and a later commit makes the second a comment where it stands: the line's code is the
# first commit's by its runs. The second is the release's code, with the statement above it as its comment
# from the first version on. A line of the first version stands before the two, which a later commit takes
# out: no run of the first version then reaches from these lines into the ones before them.
WORDS_HELD_NOW = "kept_call(first, second, first, second, first); // dropped_call(second);\nvalue = read_as<gint>(node); // kept_out = read(node);\n"
WORDS_HELD_FIRST = "if (first) { gone_gap(first); }\n" + WORDS_HELD_NOW.replace("; // dropped_call", "; dropped_call")
WORDS_FIRST = WORDS_HEAD + WORDS_CAPS_FIRST + WORDS_LOOP + WORDS_TAIL + WORDS_DEFINES + WORDS_OURS + WORDS_KEPT_OUT + WORDS_HELD_FIRST
# A later commit of the branch breaks the first statement's lines otherwise, makes the last two lines comments,
# and writes two lines: line 23, which is the release's line 2 with yet another string, and line 25, which is the
# release's line 8 without its comment, and so the code of line 6. It also writes code of its own on line 27,
# after the end of a statement of the first version that begins on line 26. Lines 28 and 29 are as they were.
# It takes the line before line 30 out, makes the second of that line's two statements a comment, and leaves
# line 31 as it was.
WORDS_EDITED = (
    WORDS_HEAD
    + WORDS_CAPS_NOW
    + WORDS_LOOP
    + WORDS_TAIL
    + '// #define OURS_ELEMENT "ours"\n// #define SPLIT_ELEMENT\n'
    + 'element = make_element("queue", "later_queue");\n'
    + '// "split"\n'
    + "value = read_as<gint>(node);\n"
    + WORDS_OURS.replace(";\n", "; later_call(node);\n")
    + WORDS_KEPT_OUT
    + WORDS_HELD_NOW
)
# A file master makes after the history, of three such lines: one the file above had in its first version, one a
# later commit wrote there, and one of its own. Then two statements that follow each other in the file above,
# carried in: a later commit's, which is the release's code, and one of that file's first version that no release
# has, without the comment it has there.
WORDSLATE = (
    'element = make_element("queue", "our_queue");\n'  # 1: carried in, and the first commit's of the file it came from
    'element = make_element("queue", "later_queue");\n'  # 2: carried in, and a later commit's there
    'element = make_element("queue", "late_queue");\n'  # 3: new with the file
    "value = read_as<gint>(node);\n"  # 4: carried in, and the release's
    "ours_call(first,\n"  # 5: carried in, and the first commit's of the file it came from
    "    NULL);\n"  # 6: the rest of that statement, and by itself a line of the release's
)
# Another file master makes after the history, of two lines the file above had just before, one after the other.
# The second is a line of that file's first version by its runs. Its comment here holds the statement of the
# first, which that first version has too: a first-commit line of another file whose comment holds such code.
WORDSHELD = (
    "kept_out = read(node);\n"  # 1: carried in, and too short for a run of its own: a later commit's by the runs it is in
    "kept_call(first, second, first, second, first); // kept_out = read(node);\n"  # 2: carried in, and the first commit's of the file it came from
)
# A file of one short line a hundred times, as its first commit had it. As it is measured a later line stands
# before each: the line is paired with the first version's a hundred times, though it is as frequent as a line gets.
REPEAT_FIRST = short("r_same") * 100
REPEAT_NOW = "".join(short(f"r_late_{number}", "r_same") for number in range(100))
# The upstream repository at its pinned commit. The measured file's base has four lines it does not. Its
# configuration files are read as its sources are, wherever they are.
UPSTREAM = {
    "src/apps/sample/sample.c": lines(*BASE, "theirs_one", "theirs_two", "theirs_three", "theirs_four", "base_seven", "base_eight", "base_nine"),
    "src/apps/other/other.c": lines("base_one", "base_two", "theirs_five", "other_one", "other_two", "other_three"),
    "src/apps/third/third.c": lines("other_three", "other_four", "other_five"),
    "src/apps/brief/brief.c": short("s_base_a", "s_base_b", "s_base_c") + lines("theirs_six") + short("s_rel_base") + lines("theirs_seven"),
    "src/apps/brief/also.c": lines("theirs_eight") + short("s_rel_other") + lines("theirs_nine"),
    "src/apps/words/words.c": WORDS_THEIRS,
    "src/apps/before/words.c": WORDS_BEFORE,
    "includes/public.h": lines("header_one"),
    "README.md": lines("since_two"),
    "src/apps/sample/configs/app.yml": "# A comment in the pinned file.\napplication:\n  enable: 1\n  rows: 2\n  columns: 2\nsink:\n  sync: 0\n",
    "src/apps/other/other.txt": "mode=fast\nlevel = 3\n",
    "tools/extra.yaml": "outside: src\n",
}
# What the checkout gains after the tag: nothing of it is the pinned commit's.
LATER = {"src/apps/sample/later.c": lines("first_two", "since_two"), "src/apps/sample/configs/later.yml": "own-first: 1\n"}
RELEASES = {
    "1.0.0": lines("base_one", "earlier_one", "earlier_two", "earlier_four", "earlier_five", "earlier_six", "header_one"),
    "2.0.0": lines("earlier_one", "earlier_two", "earlier_seven") + short("s_rel_early"),
    "3.0.0": lines("earlier_three"),
}
# The configuration file of the first release: one line of it is in no file of the pinned commit.
OLD_CONFIG = "application:\nlegacy: true\n"
# The repository's configuration file as its first commit had it, as a later commit left it, and as it is
# measured: comment lines and blank lines are not counted, and a line is the same however it is spaced.
CONFIG_FIRST = "# Ours, from a sample.\napplication:\n  enable: 1\n  rows: 2\nlegacy: true\nmode=fast\nown-first: 1\ngone-later: 1\n# A comment in the pinned file.\n"
CONFIG_EDITED = CONFIG_FIRST.replace("gone-later: 1\n", "written-later: 1\n")
CONFIG_NOW = (
    "# Ours, from a sample.\n"  # 1
    "application:\n"  # 2: the base's
    "  enable:   1\n"  # 3: the base's, spaced otherwise
    "  rows: 2\n"  # 4: the base's
    "\n"  # 5
    "legacy: true\n"  # 6: in an earlier release alone, and the first version had it
    "mode=fast\n"  # 7: in another configuration file of the pinned commit
    "own-first: 1\n"  # 8: the first commit's; the checkout gained the line after its tag
    "written-later: 1\n"  # 9: a later commit's, which the copy below had when it was made: the upper bound's alone
    "now: 1\n"  # 10: a later commit's
    "outside: src\n"  # 11: in a configuration file the pinned commit has outside src/
    "  # A comment that is indented.\n"  # 12
    "#   A comment in the pinned file.\n"  # 13: a comment the first version had and the pinned commit's file has, spaced otherwise
)
# A second configuration file, which a commit makes as a copy of the first with one line more. A copy begins
# where it was made, so what it took from the first file is its own first version, and it gives the first
# file none.
SECOND_CONFIG = CONFIG_EDITED + "only-second: 1\n"
SECOND_CONFIG_NOW = SECOND_CONFIG + "second-now: 1\n"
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
# Its first two lines are a file that went, respaced, so that git does not take it for that file renamed: 11
# of its 21 runs, which would do for a move. Two files of its name and kind went, so neither is where it was.
TWIN = respaced(lines("twin_a_one", "twin_a_two")) + lines("twin_new")
# A file that goes and comes again under its name, with another text: it begins where it came again.
AGAIN = lines("again_two_a", "again_two_b")
# Two C sources that one commit makes C++ ones. The first keeps four of its six statements, which is 31 of the
# 51 runs of what it becomes: it moved. The second keeps two of its three, which is 11 of its own 21 runs and
# 11 of the 51 of what it becomes: by what the new file holds, a file of the name went and another came.
KEPT_C, KEPT_CPP = lines(*(f"kept_{digit}" for digit in "012345")), respaced(lines(*(f"kept_{digit}" for digit in "0123"))) + lines("kept_new_a", "kept_new_b")
PART_C, PART_CPP = lines(*(f"part_{digit}" for digit in "012")), respaced(lines("part_0", "part_1")) + lines("part_new_a", "part_new_b", "part_new_c", "part_new_d")
# A third, between the two: it keeps two of its three statements, which is 11 of the 31 runs of what it becomes.
# That is more than a quarter and less than half: a file of the name went and another came.
MID_C, MID_CPP = lines(*(f"mid_{digit}" for digit in "012")), respaced(lines("mid_0", "mid_1")) + lines("mid_new_a", "mid_new_b")
# A name git writes in quotes wherever it is not told otherwise.
QUOTED = 'src/app/quo"te.cpp'
BRANCH = [
    (
        "files taken from a release, some with text of their own",
        {
            "src/app/src/first.c": FIRST + lines("gone_one"),
            # Its last statement is one the file with the quoted name has in its own first version too.
            "src/app/second.cpp": SECOND + lines("moved_gone", "quote_two"),
            "src/app/taken.cpp": RELEASES["1.0.0"],
            "src/app/origin.cpp": ORIGIN,
            "src/app/dropped.cpp": lines("dropped_one"),
            "src/app/a/twin.c": lines("twin_a_one", "twin_a_two"),
            "src/app/b/twin.c": lines("twin_b_one", "twin_b_two"),
            "src/app/brief.cpp": BRIEF_FIRST,
            "src/app/again.cpp": lines("again_one_a", "again_one_b"),
            "src/app/src/kept.c": KEPT_C,
            "src/app/src/part.c": PART_C,
            "src/app/src/mid.c": MID_C,
            "src/app/words.cpp": WORDS_FIRST,
            "src/app/repeat.cpp": REPEAT_FIRST,
            QUOTED: lines("quote_one", "quote_two"),
            "configs/app.yaml": CONFIG_FIRST,
        },
    ),
    (
        "three of them edited",
        {
            "src/app/src/first.c": FIRST + lines("written_one", "written_two"),
            "src/app/second.cpp": SECOND,
            "src/app/taken.cpp": RELEASES["1.0.0"] + lines("written_three"),
            "src/app/brief.cpp": BRIEF_EDITED,
            "src/app/words.cpp": WORDS_EDITED,
            "configs/app.yaml": CONFIG_EDITED,
        },
    ),
    ("a C source made a C++ one and reformatted", {"src/app/src/first.c": None, "src/app/first.cpp": respaced(FIRST + lines("written_one", "written_two"))}),
    ("the file renamed", {"src/app/first.cpp": None, "src/app/moved.cpp": respaced(FIRST + lines("written_one", "written_two"))}),
    ("a file that came in whole, and two that went", {"src/app/whole.cpp": lines("written_one", "whole_one") + short("s_whole"), "src/app/dropped.cpp": None, "src/app/again.cpp": None}),
    ("four copies", {"src/app/thick.cpp": THICK, "src/app/thin.cpp": THIN, "src/app/likeold.cpp": LIKEOLD, "configs/second.yaml": SECOND_CONFIG}),
    ("two files of one name and kind go and one comes", {"src/app/a/twin.c": None, "src/app/b/twin.c": None, "src/app/twin.cpp": TWIN}),
    ("a file that went comes again, with another text", {"src/app/again.cpp": AGAIN}),
    (
        "three C sources made C++ ones, one with most of its text, one with little and one between",
        {"src/app/src/kept.c": None, "src/app/src/part.c": None, "src/app/src/mid.c": None, "src/app/kept.cpp": KEPT_CPP, "src/app/part.cpp": PART_CPP, "src/app/mid.cpp": MID_CPP},
    ),
]
# A side of the branch, from its first commit, which the branch then joins: the commit that joins them has
# the side for its first parent. By date alone, and every commit here has one date, git then lists the
# branch's first commit before the later ones of its other side.
SIDE = {"src/app/side.cpp": lines("side_one")}
# A file that the commit joining the two sides adds, and no other commit.
JOINED = lines("joined_one")
# What master does after the one commit, first in one commit. It renames the measured file and takes its last
# statement out. It makes a file of two statements of its own and four the renamed file had just before, under
# its old name: the first of the four runs on from a statement of the file's own, so its tokens are in runs of
# both. It makes a file of the statement it took out, one as a copy of another file, one of short lines, and
# one that two more commits remove and make again with another text. Master then goes on by one commit and
# is joined with a side of it that left after the first of those commits, the side as the first parent: by
# date alone git lists the commit that made the file first before the one that made it again.
LATE = lines("late_one", "late_two", "first_four", "first_five", "written_one", "written_two")
# As it is measured: with a line written since, which ends in a statement the first commit carried in. The line
# is no line of the first version, so only its runs say that it holds carried text.
LATE_NOW = LATE + statements("since_fifteen", "written_two")
SPLIT = lines("written_two")
AFTERCOPY = SECOND + lines("after_one")
# The copy as it is measured: with a line written since, which ends in a statement the copy carried in.
COPY_NOW = AFTERCOPY + statements("since_fourteen", "base_four")
MASTER = {
    "src/app/moving.cpp": None,
    "src/app/measured.cpp": respaced(FIRST + lines("written_one")),
    "src/app/late.cpp": LATE,
    "src/app/split.cpp": SPLIT,
    "src/app/aftercopy.cpp": AFTERCOPY,
    "src/app/brieflate.cpp": BRIEFLATE_FIRST,
    "src/app/wordslate.cpp": WORDSLATE,
    "src/app/wordsheld.cpp": WORDSHELD,
    "src/app/relate.cpp": lines("relate_one"),
}
RELATE = lines("relate_two")
# The files that are measured together, as the repository's list names them, and each as it is measured.
SOURCES = ["measured", "second", "taken", "late", "split", "thick", "thin", "likeold", "aftercopy", "twin", "small", "alone", "brief", "brieflate", "again", "relate", "kept", "part", "mid", "joined", "words", "wordslate", "wordsheld", "repeat"]
FILES = [f"src/app/{name}.cpp" for name in SOURCES] + [QUOTED, "configs/app.yaml", "configs/second.yaml"]
NOW = {
    "src/app/measured.cpp": MEASURED,
    "src/app/late.cpp": LATE_NOW,
    "src/app/aftercopy.cpp": COPY_NOW,
    "src/app/small.cpp": SMALL,
    "src/app/alone.cpp": ALONE,
    "src/app/brief.cpp": BRIEF_NOW,
    "src/app/brieflate.cpp": BRIEFLATE_NOW,
    "src/app/repeat.cpp": REPEAT_NOW,
    "src/app/again.cpp": AGAIN + lines("again_now"),
    "src/app/relate.cpp": RELATE + lines("relate_now"),
    "src/app/joined.cpp": JOINED + lines("joined_now"),
    QUOTED: lines("quote_one", "quote_two", "quote_now"),
    "configs/app.yaml": CONFIG_NOW,
    "configs/second.yaml": SECOND_CONFIG_NOW,
}
LIST = "scripts/application_files.txt"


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

    Returns what the script is told, the pinned release's sources as the report reads them from a directory, the
    pinned commit, the commits of the repository's branch, its last commit, which joins its two sides, the one
    commit that holds them on master, and the three after it.
    """
    checkout = scratch / "checkout"
    write(checkout, UPSTREAM)
    release = report.read_release(checkout)
    # A link at the pinned commit is a file whose text is where it points: the script does not read it as a source.
    (checkout / "src/apps/sample/link.c").symlink_to("sample.c")
    (checkout / "src/apps/sample/configs/link.yml").symlink_to("app.yml")
    pinned = commit(checkout, "the release")
    git(checkout, "tag", "v4.0.0")
    (checkout / "src/apps/sample/link.c").unlink()
    (checkout / "src/apps/sample/configs/link.yml").unlink()
    commit(checkout, "later", LATER)
    earlier = []
    for version, text in RELEASES.items():
        write(scratch / version, {"version": f"Version: {version}\n", "sources/apps/sample.c": text})
        earlier += ["--earlier", str(scratch / version / "sources")]
    for version, text in WORDS_EARLIER.items():
        write(scratch / version, {"sources/apps/legacy.c": text})
    write(scratch / "1.0.0", {"sources/apps/old.yml": OLD_CONFIG})
    root = scratch / "repository"
    fork = commit(root, "where the branch leaves master", {"src/old/ancient.cpp": ANCIENT})
    git(root, "checkout", "--quiet", "-b", "branch")
    branch = [commit(root, message, files) for message, files in BRANCH]
    git(root, "checkout", "--quiet", "-b", "side", branch[0])
    commit(root, "a side of the branch, from its first commit", SIDE)
    git(root, "merge", "--quiet", "--no-ff", "--no-commit", "branch")
    # The commit that joins the two sides adds a file of its own: git shows no commit of the history adding it.
    write(root, {"src/app/joined.cpp": JOINED})
    git(root, "add", ".")
    git(root, "commit", "--quiet", "--message", "the two sides of the branch joined, and a file with them")
    tip = git(root, "rev-parse", "HEAD").strip()
    # Master holds the branch as one commit: its tree, on the commit the branch left.
    squash = git(root, "commit-tree", tip + "^{tree}", "-p", fork, "-m", "the branch as one commit").strip()
    git(root, "checkout", "--quiet", "master")
    git(root, "reset", "--quiet", "--hard", squash)
    # A commit that changes nothing has the same tree: the one that holds the branch is the oldest with it.
    git(root, "commit", "--quiet", "--allow-empty", "--message", "nothing")
    # Master renames the measured file a first time. The commit after it renames the file again and takes text
    # out of it: what that commit carried into a new file is read from this file under the name it has here.
    commit(root, "the file renamed a first time on master", {"src/app/moved.cpp": None, "src/app/moving.cpp": respaced(FIRST + lines("written_one", "written_two"))})
    after = [
        commit(root, "a rename and files after it", MASTER),
        commit(root, "a file master made goes", {"src/app/relate.cpp": None}),
        commit(root, "and comes again, with another text", {"src/app/relate.cpp": RELATE}),
    ]
    onward = commit(root, "master goes on", {"src/app/onward.cpp": lines("onward_one")})
    git(root, "checkout", "--quiet", "-b", "aside", after[0])
    commit(root, "a side of master, from the commit after the one", {"src/app/aside.cpp": lines("aside_one")})
    git(root, "merge", "--quiet", "--no-ff", "--message", "the two sides of master joined", onward)
    git(root, "checkout", "--quiet", "-B", "master")
    manifest = f"repository https://example.invalid/sdk\ntag v4.0.0\ncommit {pinned}\nlicence Apache-2.0\n"
    listed = "# The files measured together.\n\n" + "\n".join(FILES) + "\n"
    write(root, {"third_party/deepstream/MANIFEST": manifest, LIST: listed, "README.md": "Not a source, and no configuration file.\n", **NOW})
    return root, checkout, earlier, release, pinned, branch, tip, squash, after


def run(*arguments, environment=None):
    result = subprocess.run([sys.executable, str(SCRIPT), *arguments], capture_output=True, text=True, env={**os.environ, **(environment or {})})
    return result.returncode, result.stdout + result.stderr


def fake_git(directory):
    """A git that fails where it is told to and is git otherwise, in a directory to put first on a PATH: what to add to the script's environment for it.

    FAKE_GIT_FAIL is a text: a command line that has it, as its words with a
    space between them, ends with status 3 and says `made to fail`.
    FAKE_GIT_ASKED names a file that gets each command line.
    """
    directory.mkdir()
    (directory / "git").write_text(
        "#!/bin/sh\n"
        'if [ -n "${FAKE_GIT_ASKED:-}" ]; then echo "$*" >> "$FAKE_GIT_ASKED"; fi\n'
        'case "$*" in *"${FAKE_GIT_FAIL:-no such words in a command line}"*) echo "made to fail" >&2; exit 3 ;; esac\n'
        f'exec {shlex.quote(shutil.which("git"))} "$@"\n'
    )
    (directory / "git").chmod(0o755)
    return {"PATH": f"{directory}{os.pathsep}{os.environ['PATH']}"}


def stopped_by(call, *arguments, **how):
    """What one of the script's own functions stops the script with, or None where it does not stop."""
    try:
        call(*arguments, **how)
    except SystemExit as stopped:
        return str(stopped)
    return None


def row(name, text, release, counts, base=None):
    """The row the script has to print for a source: the base and the two shares are the report's own."""
    ours = report.runs_of(text)
    shared, _ = report.shared_with(ours, release)
    best = report.closest(shared, ours, release)
    if best is None:
        return f"| `{name}` | {report.line_count(text)} | none | 0% | 0% | {counts} |"
    named = base or f"`{best[0]}`"
    return f"| `{name}` | {report.line_count(text)} | {named} | {best[1] / len(ours):.0%} | {best[1] / len(release['runs'][best[0]]):.0%} | {counts} |"


SECOND_LIST = "The second list: "


def recorded(name, text, release, base, counts, closest=None):
    """The row the script has to print for a source whose base the manifest records: the two shares are of that base, by the report's own count."""
    ours = report.runs_of(text)
    shared = report.shared_with(ours, release)[0]
    count, chosen = shared[base], report.closest(shared, ours, release, lambda other: other == base)
    said = f"`{base}`, which the manifest records" + ("" if chosen and chosen[2] else " and which makes no row of the report") + (f"; the closest file is `{closest}`" if closest else "")
    return f"| `{name}` | {report.line_count(text)} | {said} | {count / len(ours):.0%} | {count / len(release['runs'][base]):.0%} | {counts} |"


def section(output, name, second=False):
    """What the script says of one file under its tables, or in the second list: the line that names it, and its lines below."""
    said, inside = [], False
    lists = output.partition("\n" + SECOND_LIST)
    for line in lists[2 if second else 0].splitlines():
        if line.startswith("- `") or not line:
            inside = line.startswith(f"- `{name}`:")
        if inside:
            said.append(line)
    return said


def main():
    failures = []
    with tempfile.TemporaryDirectory() as scratch:
        scratch = pathlib.Path(scratch)
        root, checkout, earlier, release, pinned, branch, tip, squash, (after, _, back) = make(scratch)
        taken, edited, unseen, renamed, whole, copied, twins, again, moved = branch
        told = ["--root", str(root), "--history", tip, *earlier]
        status, output = run("--upstream", str(checkout), *told)
        # The fixture is what the cases below take it for: one file of the pinned commit is close enough for a
        # row of the report and has runs the measured file lacks, so the two shares differ.
        ours = report.runs_of(MEASURED)
        best = report.closest(report.shared_with(ours, release)[0], ours, release)
        if best[0] != "src/apps/sample/sample.c" or not best[2] or len(ours) == len(release["runs"][best[0]]):
            failures.append(f"the test's own tree is not what its cases take it for: {best}")
        thin = "which makes no row of the report"
        first = "  - first commit, in its own first version,"
        other = "  - first commit, in another measured file's first version,"
        whole_line = "  - counted by the whole line, where the first version had it,"
        carried = "  - later commits', with text its first commit carried in from another measured file,"
        bound = "  - by the upper bound alone,"
        # What is said once, and each file's row.
        expected = [
            f"Against https://example.invalid/sdk at commit {pinned[:12]}, pinned as v4.0.0: 8 source files and 3 configuration files.",
            "Earlier releases: 1.0.0 (2 source files and 1 configuration files); 2.0.0 (2 source files and 0 configuration files); "
            "3.0.0 (1 source files and 0 configuration files).",
            f"History: {tip[:12]}, which {squash[:12]} holds as one commit; its commits added 24 source files and 2 configuration files.",
            f"Measured together: 27 files, the 27 of {LIST}. Printed: 27.",
            # The manifest of the tree holds no file to the pinned commit: every base is the closest file.
            "Bases: the manifest records one for 0 of the 27 files printed, and each of those is measured against it; the others against their closest file.",
            "| File | Lines | Its base at the pinned commit | Of ours | Of theirs | In the base | Elsewhere in 4.0 | Earlier only | First commit | Later commits |",
            "| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
            "Lines outside a file's base, and what holds their text:",
            row("src/app/measured.cpp", MEASURED, release, "6 | 6 | 7 | 11 | 10"),
            row("src/app/second.cpp", SECOND, release, "1 | 0 | 0 | 2 | 0", f"`src/apps/sample/sample.c`, {thin}"),
            row("src/app/taken.cpp", RELEASES["1.0.0"] + lines("written_three"), release, "1 | 1 | 5 | 0 | 1", f"`includes/public.h`, {thin}"),
            row("src/app/late.cpp", LATE_NOW, release, "0 | 0 | 0 | 4 | 3"),
            row("src/app/split.cpp", SPLIT, release, "0 | 0 | 0 | 0 | 1"),
            row("src/app/thick.cpp", THICK, release, "0 | 0 | 0 | 11 | 0"),
            row("src/app/thin.cpp", THIN, release, "0 | 0 | 0 | 11 | 0"),
            row("src/app/likeold.cpp", LIKEOLD, release, "0 | 0 | 0 | 4 | 0"),
            row("src/app/aftercopy.cpp", COPY_NOW, release, "1 | 0 | 0 | 3 | 1", f"`src/apps/sample/sample.c`, {thin}"),
            row("src/app/twin.cpp", TWIN, release, "0 | 0 | 0 | 3 | 0"),
            row("src/app/small.cpp", SMALL, release, "1 | 0 | 0 | 0 | 2", f"`src/apps/other/other.c`, {thin}"),
            row("src/app/alone.cpp", ALONE, release, "0 | 0 | 0 | 0 | 2"),
            row("src/app/brief.cpp", BRIEF_NOW, release, "4 | 1 | 1 | 3 | 13", f"`src/apps/brief/brief.c`, {thin}"),
            row("src/app/brieflate.cpp", BRIEFLATE_NOW, release, "0 | 0 | 0 | 2 | 7"),
            row("src/app/again.cpp", NOW["src/app/again.cpp"], release, "0 | 0 | 0 | 2 | 1"),
            row("src/app/relate.cpp", NOW["src/app/relate.cpp"], release, "0 | 0 | 0 | 1 | 1"),
            row("src/app/kept.cpp", KEPT_CPP, release, "0 | 0 | 0 | 4 | 2"),
            row("src/app/part.cpp", PART_CPP, release, "0 | 0 | 0 | 6 | 0"),
            row("src/app/mid.cpp", MID_CPP, release, "0 | 0 | 0 | 4 | 0"),
            row("src/app/joined.cpp", NOW["src/app/joined.cpp"], release, "0 | 0 | 0 | 1 | 1"),
            # Every code line of these two is a release's to the runs, which read no string: the second list has the rest.
            row("src/app/words.cpp", WORDS_EDITED, release, "17 | 0 | 1 | 5 | 1"),
            row("src/app/wordslate.cpp", WORDSLATE, release, "4 | 0 | 0 | 0 | 2", f"`src/apps/words/words.c`, {thin}"),
            # One run inside its second line's arguments is the release's, and the line's other tokens are another
            # measured file's first commit's: a line with tokens of both is counted as the first commit's.
            row("src/app/wordsheld.cpp", WORDSHELD, release, "0 | 0 | 0 | 1 | 1", f"`src/apps/words/words.c`, {thin}"),
            # The repeated line is the first commit's a hundred times, each by the whole line.
            row("src/app/repeat.cpp", REPEAT_NOW, release, "0 | 0 | 0 | 100 | 100"),
            row(QUOTED, NOW[QUOTED], release, "0 | 0 | 0 | 2 | 1"),
            "| **25 files** | **397** | | | | **35** | **8** | **14** | **180** | **150** |",
            # The configuration files, by the line: the base is the one of the pinned commit that has the most of the
            # file's lines, three of its nine and of the base's six. A comment line and a blank one are not counted.
            "Configuration files, by the line: comment lines and blank lines are left out, and white space is collapsed.",
            "| `configs/app.yaml` | 13 | `src/apps/sample/configs/app.yml` | 33% | 50% | 3 | 2 | 1 | 1 | 2 |",
            "| `configs/second.yaml` | 11 | `src/apps/sample/configs/app.yml` | 33% | 50% | 3 | 1 | 1 | 3 | 1 |",
            "| **2 files** | **24** | | | | **6** | **3** | **2** | **4** | **3** |",
        ]
        if status != 0:
            failures.append(f"the script failed on a tree it should measure:\n{output}")
        failures += [f"the script did not print `{line}`:\n{output}" for line in expected if line not in output.splitlines()]
        # The sources' table has no title, and nothing is printed in its place.
        if "None" in output.splitlines():
            failures.append(f"the script printed a title that the sources' table does not have:\n{output}")
        # What it says of each file under the table, whole: a line more or a line less is a failure too.
        sections = {
            # The measured file: found through two renames on master, the one commit, a rename on the branch and a move git does not see.
            "src/app/measured.cpp": [
                f"- `src/app/measured.cpp`: first committed by {taken[:9]} as `src/app/src/first.c`",
                "  - elsewhere in 4.0, 6 lines: 9-11 (src/apps/other/other.c), 12 (src/apps/third/third.c), 13 (includes/public.h), 32 (src/apps/third/third.c)",
                "  - earlier only, 7 lines, 1 of them with a token of the file's first version: 14-15 (1.0.0, 2.0.0), 16 (3.0.0), 18 (1.0.0), 26 (1.0.0), 29 (1.0.0), 31 (2.0.0)",
                f"{first} 7 lines: 19-20, 23, 27, 30, 34, 40",
                # Line 43 is named for the measured file whose first version has it, not for the file of the pinned
                # commit that holds more of the line.
                f"{other} 4 lines: 21 (src/app/second.cpp), 33 (src/app/second.cpp), 39 (src/app/second.cpp), 43 (src/app/second.cpp)",
                # Every line of it is a statement of ten tokens or two: a run tells each, and none is left to the whole line.
                f"{whole_line} 0 lines: none",
                # The upper bound is the first commit's ten lines, whatever the history's last tree has of them, and the two it alone
                # counts: a later commit's lines with later text that a file added whole has. Line 40 is counted once, and line 41 not.
                f"{bound} 2 lines, which makes it 13: 22, 25",
            ],
            "src/app/second.cpp": [
                f"- `src/app/second.cpp`: first committed by {taken[:9]} as `src/app/second.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 2 lines: 1-2",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 2: none",
            ],
            # A release's file when it was first committed, and edited since: none of it is residue.
            "src/app/taken.cpp": [
                f"- `src/app/taken.cpp`: first committed by {taken[:9]} as `src/app/taken.cpp`, which is the file of DeepStream 1.0.0 byte for byte",
                "  - elsewhere in 4.0, 1 lines: 1 (src/apps/other/other.c)",
                "  - earlier only, 5 lines, 5 of them with a token of the file's first version: 2-3 (1.0.0, 2.0.0), 4-6 (1.0.0)",
                f"{first} 0 lines: none",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 0: none",
            ],
            # Made on master after the one commit: its first version is as that commit has it, less what the commit
            # carried in from another measured file as that file stood just before, under the name it had then. Of
            # the carried lines, 4 is in the measured file's first version, and 5 and 6 a later commit wrote there.
            "src/app/late.cpp": [
                f"- `src/app/late.cpp`: first committed by {after[:9]} as `src/app/late.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 3 lines: 1-3",
                f"{other} 1 lines: 4 (src/app/measured.cpp)",
                f"{whole_line} 0 lines: none",
                # Line 7 was written since, and ends in a statement the first commit carried in.
                f"{carried} 3 lines: 5-7",
                f"{bound} 1 lines, which makes it 5: 5",
            ],
            # All of this one is text the commit took out of the measured file: none of it is the file's own.
            "src/app/split.cpp": [
                f"- `src/app/split.cpp`: first committed by {after[:9]} as `src/app/split.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 0 lines: none",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{carried} 1 lines: 1",
                f"{bound} 0 lines, which makes it 0: none",
            ],
            # A copy begins where it was made, however much of it is the file it was copied from, and the script says of what.
            "src/app/thick.cpp": [
                f"- `src/app/thick.cpp`: first committed by {copied[:9]} as `src/app/thick.cpp`, as a copy of `src/app/origin.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 11 lines: 1-11",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 11: none",
            ],
            "src/app/thin.cpp": [
                f"- `src/app/thin.cpp`: first committed by {copied[:9]} as `src/app/thin.cpp`, as a copy of `src/app/origin.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 11 lines: 1-11",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 11: none",
            ],
            # A copy of a file master had before the branch came with the branch: the one commit holds it, and it began there.
            "src/app/likeold.cpp": [
                f"- `src/app/likeold.cpp`: first committed by {copied[:9]} as `src/app/likeold.cpp`, as a copy of `src/old/ancient.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 4 lines: 1-4",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 4: none",
            ],
            # A copy master made after the one commit began there, though the file it was copied from did not: what
            # it copied is that file's text, and the line it added is its own. The line written since is a later
            # commit's, and not one of carried text for the statement of its base's that it ends in.
            "src/app/aftercopy.cpp": [
                f"- `src/app/aftercopy.cpp`: first committed by {after[:9]} as `src/app/aftercopy.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 1 lines: 4",
                f"{other} 2 lines: 1-2 (src/app/second.cpp)",
                f"{whole_line} 0 lines: none",
                f"{carried} 0 lines: none",
                f"{bound} 0 lines, which makes it 3: none",
            ],
            # Two files of the name went: neither is where this one was, though it holds one of them whole.
            "src/app/twin.cpp": [
                f"- `src/app/twin.cpp`: first committed by {twins[:9]} as `src/app/twin.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 3 lines: 1-3",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 3: none",
            ],
            "src/app/small.cpp": [
                "- `src/app/small.cpp`: not in HEAD's history: it has no first version of its own",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 0 lines: none",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 0: none",
            ],
            "src/app/alone.cpp": [
                "- `src/app/alone.cpp`: not in HEAD's history: it has no first version of its own",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 0 lines: none",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 0: none",
            ],
            # Short lines, each between two a later commit wrote: no run tells them. Where the first version had
            # them they are counted whole, each as what has that line: the base, another file of the pinned commit,
            # an earlier release, or none of them. Lines 3 and 22 are a release's lines where the first version
            # had none, and stay a later commit's. Lines 1 and 2 are the first version's own, in no release, and
            # have moved: the upper bound counts the two. Line 20 is a line of another file that came in whole,
            # and a line so short is not counted for that.
            "src/app/brief.cpp": [
                f"- `src/app/brief.cpp`: first committed by {taken[:9]} as `src/app/brief.cpp`",
                "  - elsewhere in 4.0, 1 lines: 14 (src/apps/brief/also.c)",
                "  - earlier only, 1 lines, 1 of them with a token of the file's first version: 16 (2.0.0)",
                f"{first} 3 lines: 8, 10, 18",
                f"{other} 0 lines: none",
                f"{whole_line} 6 lines: 8 (first commit), 10 (first commit), 12 (in the base), 14 (elsewhere in 4.0), 16 (earlier only), 18 (first commit)",
                f"{bound} 2 lines, which makes it 5: 1-2",
            ],
            # Short lines of a file master made after the history. Lines 3 and 7 were new with it. Lines 5 and 9
            # are lines another measured file had just before: the first commit carried them in, and they stay a
            # later commit's. Line 1 is such a line where the first version did not have it: no bound counts it.
            "src/app/brieflate.cpp": [
                f"- `src/app/brieflate.cpp`: first committed by {after[:9]} as `src/app/brieflate.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 2 lines: 3, 7",
                f"{other} 0 lines: none",
                f"{whole_line} 2 lines: 3 (first commit), 7 (first commit)",
                f"{carried} 2 lines: 5, 9",
                f"{bound} 0 lines, which makes it 2: none",
            ],
            # A file that went and came again begins where it came again: its first life is another file's.
            "src/app/again.cpp": [
                f"- `src/app/again.cpp`: first committed by {again[:9]} as `src/app/again.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 2 lines: 1-2",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 2: none",
            ],
            # The same after the one commit: master made the file, removed it and made it again, and it begins there.
            "src/app/relate.cpp": [
                f"- `src/app/relate.cpp`: first committed by {back[:9]} as `src/app/relate.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 1 lines: 1",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{carried} 0 lines: none",
                f"{bound} 0 lines, which makes it 1: none",
            ],
            # A C source made a C++ one with six tenths of its runs kept: it moved, and began as the C source.
            "src/app/kept.cpp": [
                f"- `src/app/kept.cpp`: first committed by {taken[:9]} as `src/app/src/kept.c`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 4 lines: 1-4",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 4: none",
            ],
            # One with two tenths kept: a file of the name went and another came, which begins where it came.
            "src/app/part.cpp": [
                f"- `src/app/part.cpp`: first committed by {moved[:9]} as `src/app/part.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 6 lines: 1-6",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 6: none",
            ],
            # One with a third kept, which is less than the half a move needs: the same. Were it a move, lines 3
            # and 4 would be a later commit's.
            "src/app/mid.cpp": [
                f"- `src/app/mid.cpp`: first committed by {moved[:9]} as `src/app/mid.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 4 lines: 1-4",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 4: none",
            ],
            # A file the runs take for a release's, line by line, but for two lines with a token of their own: what
            # else it has of its own is in strings and comments, or is a release's tokens in a statement of its own.
            # Its last lines have two statements that no release has and that a later commit wrote code between:
            # no run of theirs is the first version's, and their lines are, where that version had them. Line 30
            # is the first commit's by its runs, and its comment holds a statement of the first version: it is
            # marked here, where it is listed for its code, and the second list does not list it again.
            "src/app/words.cpp": [
                f"- `src/app/words.cpp`: first committed by {taken[:9]} as `src/app/words.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 1 lines, 1 of them with a token of the file's first version: 20 (1.0.0, 2.0.0)",
                f"{first} 5 lines: 11, 14, 26, 28, 30 (its comment holds code of the first version)",
                f"{other} 0 lines: none",
                f"{whole_line} 2 lines: 26 (first commit), 28 (first commit)",
                f"{bound} 0 lines, which makes it 5: none",
            ],
            # Its last two lines are a statement the file above had just before, after the statement of line 4:
            # that file's first version has it after another line, so the runs make it a later commit's there.
            "src/app/wordslate.cpp": [
                f"- `src/app/wordslate.cpp`: first committed by {after[:9]} as `src/app/wordslate.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 0 lines: none",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{carried} 2 lines: 5-6",
                f"{bound} 0 lines, which makes it 0: none",
            ],
            # Line 2 is the first commit's of the file above, whose first version has its code, and its comment
            # holds a statement of the first version: the line is marked where it is listed, beside the file that
            # holds its code. Line 1 was carried in with it and is a later commit's by its runs.
            "src/app/wordsheld.cpp": [
                f"- `src/app/wordsheld.cpp`: first committed by {after[:9]} as `src/app/wordsheld.cpp`, outside the history",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 0 lines: none",
                f"{other} 1 lines: 2 (src/app/words.cpp; its comment holds code of the first version)",
                f"{whole_line} 0 lines: none",
                f"{carried} 1 lines: 1",
                f"{bound} 0 lines, which makes it 1: none",
            ],
            # The file that only the commit joining the branch's sides adds: the history's commits say nothing of
            # it, so it is as the one commit has it, and all of that is its first version.
            "src/app/joined.cpp": [
                f"- `src/app/joined.cpp`: first committed by {squash[:9]} as `src/app/joined.cpp`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 1 lines: 1",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 1: none",
            ],
            # A name git puts in quotes: read as it is, with its first version. Its second line is in another
            # measured file's first version as well as in its own, and is its own.
            QUOTED: [
                f"- `{QUOTED}`: first committed by {taken[:9]} as `{QUOTED}`",
                "  - elsewhere in 4.0, 0 lines: none",
                "  - earlier only, 0 lines, 0 of them with a token of the file's first version: none",
                f"{first} 2 lines: 1-2",
                f"{other} 0 lines: none",
                f"{whole_line} 0 lines: none",
                f"{bound} 0 lines, which makes it 2: none",
            ],
            # A configuration file. Line 9 is a later commit's: the copy below had it when it was made, and a copy
            # gives no other file a first version, so it is the upper bound's and not the first commit's.
            "configs/app.yaml": [
                f"- `configs/app.yaml`: first committed by {taken[:9]} as `configs/app.yaml`",
                "  - elsewhere in 4.0, 2 lines: 7 (src/apps/other/other.txt), 11 (tools/extra.yaml)",
                "  - earlier only, 1 lines, 1 of them with a token of the file's first version: 6 (1.0.0)",
                f"{first} 1 lines: 8",
                f"{other} 0 lines: none",
                f"{bound} 1 lines, which makes it 2: 9",
            ],
            # The copy: what it took from the first file is its own first version, with the line that was new in it.
            "configs/second.yaml": [
                f"- `configs/second.yaml`: first committed by {copied[:9]} as `configs/second.yaml`, as a copy of `configs/app.yaml`",
                "  - elsewhere in 4.0, 1 lines: 6 (src/apps/other/other.txt)",
                "  - earlier only, 1 lines, 1 of them with a token of the file's first version: 5 (1.0.0)",
                f"{first} 3 lines: 7-8, 10",
                f"{other} 0 lines: none",
                f"{bound} 0 lines, which makes it 3: none",
            ],
        }
        for name, wanted in sections.items():
            said = section(output, name)
            if said != wanted:
                failures.append(f"of `{name}` the script did not say what it should:\n" + "\n".join(said) + "\nand not:\n" + "\n".join(wanted))
        # The second list: what the lists above cannot hold, whole, file by file.
        counted_base, in_string = "counted in the base", "only a string differs from"
        seconds = {
            # Short lines of the first version, in no release, that stand where that version did not have them:
            # a later commit's to the runs and to the whole line, and here as text of the first version.
            "src/app/brief.cpp": [
                "- `src/app/brief.cpp`: 2 code lines and 0 comment lines",
                f"  - 1, counted as a later commit's; other: `{short('s_moved').strip()}`",
                f"  - 2, counted as a later commit's; other: `{short('s_gone').strip()}`",
            ],
            # Made on master after the history. Line 5 was carried in from the file above, whose first version has
            # it: that file's first commit's. Lines 1 and 9 were carried in too, and a later commit wrote them there.
            "src/app/brieflate.cpp": [
                "- `src/app/brieflate.cpp`: 1 code lines and 0 comment lines",
                f"  - 5, counted as a later commit's, in the first version of `src/app/brief.cpp`; other: `{short('s_keep_a').strip()}`",
            ],
            # Every class. Lines 1 and 3 are the release's with another string, and line 3 has a comment besides:
            # each is named with its base's line, though a file that comes first by name has line 3's too. Line
            # 20 is two earlier releases' line with another string, named in the newer. Line 6 is the release's
            # code with a comment of its own. Lines 8 to 12 are a statement of the first version that no release
            # has, with its lines broken otherwise since: each line but the eleventh is, by itself, text the
            # release has, the twelfth a whole line of it, and is listed for the statement; the eleventh is the
            # first commit's above. Line 13 is listed for its statement too, which goes on past the `;` in its
            # parentheses to line 14, the first commit's. Line 19 is two statements of the release's that no
            # release has one after the other. Line 21 is a comment that holds a line of the first version's
            # code. So is line 29, which was a comment in the first version already and holds the statement of
            # line 28: it is listed once, with the comments that hold code. Lines 16 and 18 are comments, the
            # second the release's own code token for token. Not listed: lines 2 and 4, which are the release's;
            # line 5, the release's statement with its line break gone; line 7, the release's code, in which the
            # release has a comment; line 15, which the release continues on a second line; line 17, a comment
            # the release has; lines 22 and 24, two comments apart that hold a line of the first version's code
            # between them; line 23, the release's with another string, which a later commit wrote; line 25, a
            # later commit's, which is the release's code and the code of line 6, whose comment it lacks; lines
            # 26 and 28, the first commit's above; and line 27, which ends the statement of line 26, that no
            # release has, and goes on with a later commit's code: not all of its code is of such a statement.
            # Two lines have code and a comment that holds code of the first version, and each is listed once.
            # Line 30 is the first commit's above and is marked there: not listed here. Line 31 is the
            # release's code with a comment of its own, listed for that and marked: not with the comments.
            "src/app/words.cpp": [
                "- `src/app/words.cpp`: 11 code lines and 2 comment lines, and 2 comment lines that hold code of the first version",
                f'  - 1, {counted_base}; {in_string} `src/apps/words/words.c:2` of the pinned commit: `element = make_element("queue", "our_queue");`',
                f"  - 3, {counted_base}; {in_string} `src/apps/words/words.c:4` of the pinned commit: `report(\"Failed to create 'our_queue'\"); // ours`",
                f"  - 6, {counted_base}; its code is a release's and its comment is not: `value = read_as<gint>(node); // why we read it`",
                f"  - 8, {counted_base}; of a statement that no release has: `caps = new_caps(`",
                f'  - 9, {counted_base}; of a statement that no release has: `"format",`',
                f"  - 10, {counted_base}; of a statement that no release has: `G_TYPE_INT,`",
                f"  - 12, {counted_base}; of a statement that no release has: `NULL);`",
                f"  - 13, {counted_base}; of a statement that no release has: `for (first = 0; first < second; first++)`",
                f"  - 19, {counted_base}; other: `level = lowest(first, second) + 1; count = total(first, second) + 2;`",
                f'  - 20, counted earlier only; {in_string} `apps/legacy.c:1` of DeepStream 2.0.0: `legacy = old_call("ours", first, second);`',
                f"  - 31, {counted_base}; its code is a release's and its comment is not, and its comment holds code of the first version: `value = read_as<gint>(node); // kept_out = read(node);`",
                "  - comment lines that hold code of the first version, 2: 21, 29",
                "  - comment lines, 2: 16, 18",
            ],
            # Made on master after the history. Its first three lines are the release's with another string. Line 1
            # was carried in and is the first commit's of the file it came from. Line 2 was carried in and is a
            # later commit's there: not listed, by its line or by its statement. Line 3 is new with the file. Line 4
            # was carried in and is the release's. Lines 5 and 6 are a statement that the file above has in its
            # first version, with a comment in it that this file lacks, and that no release has: a statement is
            # whose its code is. Line 5 stands in that first version by itself. Line 6 is a line of the
            # release's by itself, and is listed for the statement.
            "src/app/wordslate.cpp": [
                "- `src/app/wordslate.cpp`: 4 code lines and 0 comment lines",
                f'  - 1, {counted_base}, in the first version of `src/app/words.cpp`; {in_string} `src/apps/words/words.c:2` of the pinned commit: `element = make_element("queue", "our_queue");`',
                f'  - 3, {counted_base}; {in_string} `src/apps/words/words.c:2` of the pinned commit: `element = make_element("queue", "late_queue");`',
                "  - 5, counted as a later commit's, in the first version of `src/app/words.cpp`; other: `ours_call(first,`",
                "  - 6, counted as a later commit's, in the first version of `src/app/words.cpp`; of a statement that no release has: `NULL);`",
            ],
            # Made on master after the history. Line 1 was carried in and stands in the first version of the file
            # above, which no release has. Line 2 is that file's first commit's above, and marked there for its
            # comment: not listed here, by its code or with the comments that hold code.
            "src/app/wordsheld.cpp": [
                "- `src/app/wordsheld.cpp`: 1 code lines and 0 comment lines",
                "  - 1, counted as a later commit's, in the first version of `src/app/words.cpp`; other: `kept_out = read(node);`",
            ],
            # A configuration file's comment lines are not measured: line 1 came with the first version and no
            # release has it. Line 12 is a later commit's comment, and line 13 one the pinned commit's file has.
            "configs/app.yaml": ["- `configs/app.yaml`: 0 code lines and 1 comment lines", "  - comment lines, 1: 1"],
            "configs/second.yaml": ["- `configs/second.yaml`: 0 code lines and 1 comment lines", "  - comment lines, 1: 1"],
        }
        for name in FILES:
            said = section(output, name, second=True)
            if said != seconds.get(name, []):
                failures.append(f"of `{name}` the second list did not say what it should:\n" + "\n".join(said) + "\nand not:\n" + "\n".join(seconds.get(name, [])))
        tally = (
            "Second list, 27 files printed: 5 code lines in 2 files differ from a release's only in a string, 2 in 1 have a release's code and a comment "
            "that is not one's, 6 in 5 are other, 6 in 2 are listed for their statement alone; 13 of those code lines are counted above as a release's. "
            "4 comment lines in 3 files, and 2 in 1 that hold code of a first version. "
            "3 lines more hold such code in their comment and are listed for their code, 1 here and 2 among the first commit's lines above, each marked."
        )
        if tally not in output.splitlines():
            failures.append(f"the second list's counts are not `{tally}`:\n{output}")
        full = output
        # The releases are told apart by the versions they state, in whatever order they are named.
        status, again_output = run("--upstream", str(checkout), "--root", str(root), "--history", tip, *earlier[4:], *earlier[:4])
        if status != 0 or again_output != full:
            failures.append(f"the earlier releases named in another order gave another answer:\n{again_output}")
        # With no history named the script takes the tag that keeps this repository's, and says how to get it
        # where the tag is not there.
        status, again_output = run("--upstream", str(checkout), "--root", str(root), *earlier)
        hint = "`git fetch origin tag history/pre-squash-pull-2` brings the history the default names"
        if status == 0 or "does not show commit history/pre-squash-pull-2: `git " not in again_output or "ended with status 128: fatal:" not in again_output or hint not in again_output:
            failures.append(f"a repository without the tag: not refused with the tag's name and how to fetch it:\n{again_output}")
        git(root, "tag", "history/pre-squash-pull-2", tip)
        status, again_output = run("--upstream", str(checkout), "--root", str(root), *earlier)
        if status != 0 or again_output != full:
            failures.append(f"with no history named, the tag was not taken for it:\n{again_output}")
        # The files named are the ones printed, and they are measured with every file of the list all the same:
        # each row and each file's lines are what they were with all of them printed.
        named = ["src/app/measured.cpp", "src/app/brief.cpp", "configs/app.yaml"]
        status, output = run("--upstream", str(checkout), *told, *named)
        if status != 0 or f"Measured together: 27 files, the 27 of {LIST}. Printed: 3." not in output.splitlines():
            failures.append(f"three files named: not measured with the files of the list, or not said to be:\n{output}")
        for name in named:
            for wanted in [line for line in full.splitlines() if line.startswith(f"| `{name}` |")] + sections[name]:
                if wanted not in output.splitlines():
                    failures.append(f"three files named: measured with the list, `{name}` did not give `{wanted}` again:\n{output}")
        if any(line.startswith("| `src/app/second.cpp` |") for line in output.splitlines()) or "| **25 files** |" in output:
            failures.append(f"three files named: more than those three were printed:\n{output}")
        # A file the list does not name is measured beside its files, and the script says so.
        write(root, {"src/app/extra.cpp": lines("moved_one", "extra_one")})
        status, output = run("--upstream", str(checkout), *told, "src/app/extra.cpp")
        wanted = [
            f"Measured together: 28 files, the 27 of {LIST} and 1 named beside them. Printed: 1.",
            row("src/app/extra.cpp", lines("moved_one", "extra_one"), release, "0 | 0 | 0 | 1 | 1"),
            f"{other} 1 lines: 1 (src/app/second.cpp)",
        ]
        failures += [f"a file the list does not name: the script did not print `{line}`:\n{output}" for line in wanted if status != 0 or line not in output.splitlines()]
        # Another list in place of the repository's: a file's first-commit lines can be another file's only if
        # that file is measured with it.
        write(scratch, {"alone.txt": "./src/app//measured.cpp\n"})
        status, output = run("--upstream", str(checkout), *told, "--together", str(scratch / "alone.txt"))
        expected = [
            f"Measured together: 1 files, the 1 of {scratch / 'alone.txt'}. Printed: 1.",
            row("src/app/measured.cpp", MEASURED, release, "6 | 6 | 7 | 7 | 14"),
            f"{other} 0 lines: none",
            f"{bound} 5 lines, which makes it 12: 21-22, 25, 33, 43",
        ]
        failures += [f"measured by itself, the measured file did not give `{line}`:\n{output}" for line in expected if status != 0 or line not in output.splitlines()]
        # A name is one file however it is spelled: the list above spells it otherwise than the script prints it,
        # and so may the command line, which then names a file of the list and none beside it.
        status, output = run("--upstream", str(checkout), *told, "./src/app/measured.cpp", "src/app//measured.cpp")
        wanted = [f"Measured together: 27 files, the 27 of {LIST}. Printed: 1.", row("src/app/measured.cpp", MEASURED, release, "6 | 6 | 7 | 11 | 10")]
        failures += [f"a file of the list named twice on the command line, spelled two ways: the script did not print `{line}`:\n{output}" for line in wanted if status != 0 or line not in output.splitlines()]
        # One source and no configuration file: no row of totals, and no table for a kind of which nothing is printed.
        if "| **1 files** |" in output or "Configuration files, by the line" in output:
            failures.append(f"measured by itself, the measured file got a row of totals, or a table of configuration files:\n{output}")
        # In place of the pinned commit, sources in a directory: the pinned commit's src/ alone, as an
        # installed SDK has it. The line that only a header outside src/ has is then in an earlier release only,
        # and the configuration file's line that only a file outside src/ has is a later commit's.
        write(scratch / "installed", {"version": "Version: 4.0.0\n", **{"sources/" + name[4:]: text for name, text in UPSTREAM.items() if name.startswith("src/")}})
        status, output = run("--sdk-sources", str(scratch / "installed/sources"), *told)
        wanted = "| `src/app/measured.cpp` | 43 | `apps/sample/sample.c` |"
        said = f"Against the sources of DeepStream 4.0.0 under {scratch / 'installed/sources'}, which are not the pin's: 7 source files and 2 configuration files."
        if status != 0 or not any(line.startswith(wanted) and line.endswith("| 6 | 5 | 8 | 11 | 10 |") for line in output.splitlines()) or "13-15 (1.0.0, 2.0.0)" in output or "13 (1.0.0)" not in output:
            failures.append(f"sources in a directory were not measured against in place of the pinned commit:\n{output}")
        if said not in output.splitlines():
            failures.append(f"sources in a directory: the script did not say `{said}`:\n{output}")
        if "| `configs/app.yaml` | 13 | `apps/sample/configs/app.yml` | 33% | 50% | 3 | 1 | 1 | 1 | 3 |" not in output.splitlines():
            failures.append(f"configuration files in a directory were not measured against in place of the pinned commit's:\n{output}")
        # A configuration file that has no line of any configuration file of the pinned commit has no base.
        try:
            based = measured_by.closest_config({})
        except ValueError as error:
            based = error
        if based is not None:
            failures.append(f"a configuration file that shares no line with the pinned commit's: given a base, or not measured: {based}")
        # A first version that git cannot give stops the script, where the caller did not say what to take in
        # its place: read as empty it would make every line of the file a later commit's.
        history = measured_by.History(root, tip)
        try:
            history.text(taken, "src/app/no-such-file.cpp")
            failures.append("a first version that git cannot give: read as empty")
        except SystemExit as stopped:
            if "cannot read `src/app/no-such-file.cpp` as commit" not in str(stopped):
                failures.append(f"a first version that git cannot give: stopped without saying which: {stopped}")
        if history.text(taken, "src/app/no-such-file.cpp", missing=b"") != b"" or history.text(taken, "src/app/second.cpp") != (SECOND + lines("moved_gone", "quote_two")).encode():
            failures.append("a file as a commit has it: not read, or not empty where the caller takes a file that is not there for empty")
        # The pin is the commit, and a tag can be moved. A checkout whose tag names a later commit, which has
        # other files, is measured against as the first was, and so is one that does not have the tag: every
        # line of the output is the same.
        elsewhere = scratch / "moved"
        subprocess.run(["git", "clone", "--quiet", str(checkout), str(elsewhere)], check=True, capture_output=True)
        git(elsewhere, "tag", "--force", "v4.0.0", "HEAD")
        untagged = scratch / "untagged"
        subprocess.run(["git", "clone", "--quiet", str(checkout), str(untagged)], check=True, capture_output=True)
        git(untagged, "tag", "--delete", "v4.0.0")
        for name, other in (("whose tag was moved to a later commit", elsewhere), ("that does not have the tag", untagged)):
            status, output = run("--upstream", str(other), *told)
            if status != 0 or output != full:
                failures.append(f"a checkout {name}: not measured against at the pinned commit:\n{output}")
        # A checkout that does not have the commit: another repository.
        stranger = scratch / "stranger"
        commit(stranger, "not the repository the manifest names", {"src/a.c": lines("stranger_one")})
        # What can stand in for a repository's own objects is not followed, in the checkout or in this repository,
        # and the repositories read are the ones named: every line of the output is the same. A replace ref puts
        # another file in the place of one of the pinned commit's. Another, and then a grafts file, gives the one
        # commit that holds the history that history's last commit for a parent, as a graft made for `git blame`
        # does: followed, it puts every file's first commit inside the history. And GIT_DIR names another
        # repository to git.
        replaced = scratch / "replaced"
        subprocess.run(["git", "clone", "--quiet", str(checkout), str(replaced)], check=True, capture_output=True)
        write(scratch, {"other-bytes": lines("stranger_one")})
        git(replaced, "replace", git(replaced, "rev-parse", f"{pinned}:src/apps/sample/sample.c").strip(), git(replaced, "hash-object", "-w", str(scratch / "other-bytes")).strip())
        if "stranger_one" not in git(replaced, "show", f"{pinned}:src/apps/sample/sample.c"):
            failures.append("the test's own checkout does not show the file put in the place of another")
        status, output = run("--upstream", str(replaced), *told)
        if status != 0 or output != full:
            failures.append(f"a checkout with a replace ref on a file of the pinned commit: the ref was followed:\n{output}")
        status, output = run("--upstream", str(checkout), *told, environment={"GIT_DIR": str(stranger / ".git")})
        if status != 0 or output != full:
            failures.append(f"with GIT_DIR naming another repository: the repositories named were not the ones read:\n{output}")
        git(root, "replace", "--graft", squash, tip)
        if git(root, "rev-parse", squash + "^").strip() != tip:
            failures.append("the test's own repository does not show the graft")
        status, output = run("--upstream", str(checkout), *told)
        if status != 0 or output != full:
            failures.append(f"a repository with a graft of its history made by a replace ref: the graft was followed:\n{output}")
        git(root, "replace", "--delete", squash)
        write(root, {".git/info/grafts": f"{squash} {tip}\n"})
        status, output = run("--upstream", str(checkout), *told)
        if status != 0 or output != full:
            failures.append(f"a repository with a graft of its history in a grafts file: the graft was followed:\n{output}")
        (root / ".git/info/grafts").unlink()
        # The manifest records the base of a file it holds to the pinned commit, and such a file is measured
        # against that base, whichever file is the closest: here the closest of the measured file is another, the
        # second file's is the recorded one, the third shares no run with its base, and the configuration file's
        # closest is another. A file without a line is measured against its closest file, as before. With the
        # other file for its base, the measured file's lines 4 to 7 are text elsewhere in the pinned commit, and
        # its lines 9 to 11 are its base's; the configuration file's lines 2 to 4 are text elsewhere, and line 7
        # its base's. The manifest spells one name otherwise than the list does.
        manifest = root / "third_party/deepstream/MANIFEST"
        plain = manifest.read_text()
        held = ["rebuilt -  src/app/measured.cpp  src/apps/other/other.c", "replaces -  src/./app//small.cpp  src/apps/other/other.c"]
        held += ["rebuilt -  src/app/alone.cpp  src/apps/third/third.c", "rebuilt -  configs/app.yaml  src/apps/other/other.txt"]
        manifest.write_text(plain + "\n" + "\n".join(held) + "\n")
        named = ["src/app/measured.cpp", "src/app/small.cpp", "src/app/alone.cpp", "src/app/second.cpp", "configs/app.yaml"]
        status, output = run("--upstream", str(checkout), *told, *named)
        wanted = [
            "Bases: the manifest records one for 4 of the 5 files printed, and each of those is measured against it; the others against their closest file.",
            recorded("src/app/measured.cpp", MEASURED, release, "src/apps/other/other.c", "5 | 7 | 7 | 11 | 10", "src/apps/sample/sample.c"),
            recorded("src/app/small.cpp", SMALL, release, "src/apps/other/other.c", "1 | 0 | 0 | 0 | 2"),
            recorded("src/app/alone.cpp", ALONE, release, "src/apps/third/third.c", "0 | 0 | 0 | 0 | 2"),
            row("src/app/second.cpp", SECOND, release, "1 | 0 | 0 | 2 | 0", f"`src/apps/sample/sample.c`, {thin}"),
            "| `configs/app.yaml` | 13 | `src/apps/other/other.txt`, which the manifest records; the closest file is `src/apps/sample/configs/app.yml` | 11% | 50% | 1 | 4 | 1 | 1 | 2 |",
            "  - elsewhere in 4.0, 7 lines: 4-7 (src/apps/sample/sample.c), 12 (src/apps/third/third.c), 13 (includes/public.h), 32 (src/apps/third/third.c)",
            "  - elsewhere in 4.0, 4 lines: 2-4 (src/apps/sample/configs/app.yml), 11 (tools/extra.yaml)",
        ]
        failures += [f"files whose base the manifest records: the script did not print `{line}`:\n{output}" for line in wanted if status != 0 or line not in output.splitlines()]
        # The recorded base is a path of the pinned commit. Against sources in a directory, which are other files
        # under other names, every file is measured against its closest file, and the script says so.
        status, output = run("--sdk-sources", str(scratch / "installed/sources"), *told, "src/app/measured.cpp")
        wanted = "Bases: every file is measured against its closest file. The manifest records a base by its path in the pinned commit, and these are sources in a directory."
        if status != 0 or wanted not in output.splitlines() or not any(line.startswith("| `src/app/measured.cpp` | 43 | `apps/sample/sample.c` |") for line in output.splitlines()):
            failures.append(f"sources in a directory, with bases in the manifest: not measured against the closest file, or not said:\n{output}")
        # What the manifest can say that stops the script: a commit that is not one's full id, which a checkout
        # could resolve to another commit; a base that is no source of the pinned commit; and a line for a file
        # that the repository's list lacks, since the list names every file the manifest holds.
        spoiled = [
            ("a manifest whose commit is the tag's name", plain.replace(f"commit {pinned}", "commit v4.0.0"), "`commit` is `v4.0.0`, which is not a commit's full id of forty hex digits"),
            ("a manifest that records a base the pinned commit has no source for", plain + "\nrebuilt -  src/app/second.cpp  README.md\n", "The manifest records `README.md` as the base of src/app/second.cpp, and the pinned commit has no source of that name"),
            ("a manifest that holds a file the list lacks", plain + "\nrebuilt -  src/app/extra.cpp  src/apps/third/third.c\n", f"{LIST} lacks src/app/extra.cpp"),
        ]
        for name, written, message in spoiled:
            manifest.write_text(written)
            status, output = run("--upstream", str(checkout), *told, "src/app/second.cpp")
            if status == 0 or message not in output:
                failures.append(f"{name}: not refused with `{message}`:\n{output}")
        # It is the list that has to name the file. One that the manifest holds and the command line names beside
        # the list is measured with the listed files, and the list still lacks it.
        manifest.write_text(plain + "\nrebuilt -  src/app/origin.cpp  src/apps/third/third.c\n")
        status, output = run("--upstream", str(checkout), *told, "src/app/origin.cpp")
        if status == 0 or f"{LIST} lacks src/app/origin.cpp" not in output:
            failures.append(f"a manifest that holds a file the list lacks and the command line names: not refused:\n{output}")
        manifest.write_text(plain)
        # Every git command the script runs, made to fail one at a time by a git that stands first on the PATH and
        # is git otherwise: the script stops and names the command, its status and git's own words. No failure
        # is read as an empty answer, and none is told as a cause git did not give.
        fake, asked = fake_git(scratch / "fake-git"), scratch / "fake-git.asked"
        commands = (
            "rev-parse --show-toplevel",
            "rev-parse --is-shallow-repository",
            "rev-parse --verify",
            "^{tree}",
            "cat-file -e",
            "cat-file --batch",
            "cat-file blob",
            "ls-tree",
            "log --format=%H %T",
            "log --reverse",
            "log -z",
            "show -z",
            "merge-base --is-ancestor",
        )
        status, output = run("--upstream", str(checkout), *told, environment={**fake, "FAKE_GIT_ASKED": str(asked)})
        unknown = sorted({line for line in asked.read_text().splitlines() if not any(command in line for command in commands)}) if asked.exists() else ["nothing was asked of git"]
        never = [command for command in commands if asked.exists() and command not in asked.read_text()]
        if status != 0 or output != full or unknown or never:
            failures.append(f"the script through a git that writes down what it is asked: another answer, a git command this test does not make fail ({unknown}), or one it names that the script does not run ({never}):\n{output}")
        for command in commands:
            status, output = run("--upstream", str(checkout), *told, environment={**fake, "FAKE_GIT_FAIL": command})
            if status != 1 or f" {command}" not in output.replace("^{tree}", " ^{tree}") or "` ended with status 3: made to fail" not in output or "Traceback" in output:
                failures.append(f"with `git {command}` made to fail: the script did not stop with the command, its status and git's own words:\n{output}")
            if ("git fetch" in output or "fetch origin" in output) and "If the checkout lacks the commit" not in output and "if the commit is missing" not in output:
                failures.append(f"with `git {command}` made to fail: the script says that a commit is missing, which git did not say:\n{output}")
        # A git that cannot be started, because the PATH has none or because the one it has cannot be run, a file
        # without its execute bit: the script stops with one line, the whole command it could not start and why,
        # and no traceback.
        nowhere, barred = scratch / "no-git-here", scratch / "git-not-to-run"
        nowhere.mkdir()
        barred.mkdir()
        (barred / "git").write_text("#!/bin/sh\nexit 0\n")
        (barred / "git").chmod(0o644)
        for name, where, why in (("no git on the PATH", nowhere, "No such file or directory"), ("a git on the PATH that cannot be run", barred, "Permission denied")):
            status, output = run("--upstream", str(checkout), *told, environment={"PATH": str(where)})
            wanted = f"`git --no-replace-objects -C {checkout} rev-parse --show-toplevel` could not be started: {why}. A checkout is read through git, which has to be on PATH"
            if status != 1 or output.strip() != wanted:
                failures.append(f"with {name}: the script did not stop with the one line `{wanted}`:\n{output}")
        # The list of this repository names every file its manifest holds: the two real files, where the test
        # finds them beside itself. And the function says which file a list lacks, however the manifest spells it.
        real = pathlib.Path(__file__).parent
        if (real / "application_files.txt").is_file() and (real.parent / "third_party/deepstream/MANIFEST").is_file():
            lacking = measured_by.unlisted(read_manifest(real.parent / "third_party/deepstream/MANIFEST")[4], measured_by.listed(real / "application_files.txt"))
            if lacking:
                failures.append(f"scripts/application_files.txt lacks files that third_party/deepstream/MANIFEST holds to the pinned commit: {lacking}")
        else:
            failures.append(f"the test was not given this repository's list and manifest, to hold the one to the other: nothing at {real / 'application_files.txt'} or at {real.parent / 'third_party/deepstream/MANIFEST'}")
        lacking = measured_by.unlisted({"replaces": [("a/./kept.h", "-", "x/kept.h")], "rebuilt": [("a/built.cpp", "-", "x/built.c"), ("a//more.cpp", "-", "x/more.c")]}, ["a/built.cpp", "b/other.cpp"])
        if lacking != ["a/kept.h", "a/more.cpp"]:
            failures.append(f"a list that lacks two files a manifest holds: the script named {lacking}")
        # A git command that fails stops the script and is named, where it used to be read as an empty answer.
        # In a copy of the repository the object of a file's first version cannot be read: the commit has a file
        # there, so it is not taken for a file that is not there, which the caller would take for an empty one.
        damaged = scratch / "damaged"
        shutil.copytree(root, damaged, symlinks=True)
        stored = git(damaged, "rev-parse", f"{taken}:src/app/second.cpp").strip()
        stored = damaged / ".git/objects" / stored[:2] / stored[2:]
        stored.chmod(0o644)
        stored.write_bytes(b"not an object\n")
        said = stopped_by(measured_by.History(damaged, tip).text, taken, "src/app/second.cpp", missing=b"")
        if said is None or "has a file `src/app/second.cpp` in commit" not in said or "and git could not read it there: `git " not in said or "cat-file blob" not in said or "ended with status 128" not in said:
            failures.append(f"a file of a commit whose object git cannot read: read as a file that is not there, or stopped without naming the command: {said}")
        # Whether one commit holds another is a question git answers with 0 or 1: any other end is a failure.
        said = stopped_by(measured_by.History(root, tip).path_at, "src/app/measured.cpp", "1" * 40)
        if said is None or "merge-base --is-ancestor" not in said or "ended with status" not in said:
            failures.append(f"a git command that fails where it is asked whether a commit holds a rename: taken for an answer: {said}")
        # The history is read from the repository's root: a directory below it is refused, as a checkout's is.
        said = stopped_by(measured_by.History, root / "src", tip)
        if said is None or f"{root / 'src'} is not the top of a checkout's work tree" not in said:
            failures.append(f"a repository named by a directory below its root: not refused: {said}")
        # A shallow clone has the history cut short, and git shows every file as added where it is cut.
        shallow = scratch / "shallow"
        subprocess.run(["git", "clone", "--quiet", "--depth", "1", f"file://{root}", str(shallow)], check=True, capture_output=True)
        said = stopped_by(measured_by.History, shallow, "HEAD")
        if said is None or f"{shallow} is a shallow clone" not in said:
            failures.append(f"a shallow clone of the repository: not refused: {said}")
        outside = ["--root", str(root), *earlier]
        write(scratch, {"twice.txt": "src/app/measured.cpp\nsrc/app/second.cpp\nsrc/app/measured.cpp\n", "other-kind.txt": "src/app/measured.cpp\nREADME.md\n"})
        write(scratch, {"twice-spelled.txt": "src/app/measured.cpp\nsrc/app/second.cpp\n./src/app//measured.cpp\n", "outside.txt": "src/app/measured.cpp\n../outside.cpp\n"})
        write(scratch, {"absolute.txt": f"src/app/second.cpp\n{root / 'src/app/measured.cpp'}\n"})
        refused = [
            ("a checkout that does not have the commit", ["--upstream", str(stranger), *told, FILES[0]], f"does not show commit {pinned}, which is the pin"),
            ("a file that is not there", ["--upstream", str(checkout), *told, "src/app/missing.cpp"], "No file src/app/missing.cpp under"),
            ("a file that is neither a source nor a configuration file", ["--upstream", str(checkout), *told, "README.md"], "README.md: not measured. The script measures a source"),
            ("a list that names a file of another kind", ["--upstream", str(checkout), *told, "--together", str(scratch / "other-kind.txt")], "README.md: not measured. The script measures a source"),
            ("a list that names a file twice", ["--upstream", str(checkout), *told, "--together", str(scratch / "twice.txt")], "lists src/app/measured.cpp more than once"),
            ("a list that names a file twice, spelled two ways", ["--upstream", str(checkout), *told, "--together", str(scratch / "twice-spelled.txt")], "lists src/app/measured.cpp more than once"),
            ("a list that names a file outside the repository", ["--upstream", str(checkout), *told, "--together", str(scratch / "outside.txt")], f"{scratch / 'outside.txt'} names `../outside.cpp`, which is not a path from the repository's root"),
            ("a file named on the command line by a path that leaves the repository", ["--upstream", str(checkout), *told, "src/../../outside.cpp"], "The command line names `src/../../outside.cpp`, which is not a path from the repository's root"),
            ("a list that names a file by its absolute path", ["--upstream", str(checkout), *told, "--together", str(scratch / "absolute.txt")], f"{scratch / 'absolute.txt'} names `{root / 'src/app/measured.cpp'}`, which is not a path from the repository's root"),
            ("a file named on the command line by its absolute path", ["--upstream", str(checkout), *told, str(root / "src/app/second.cpp")], f"The command line names `{root / 'src/app/second.cpp'}`, which is not a path from the repository's root"),
            ("a checkout named by a directory below its top", ["--upstream", str(checkout / "src"), *told, FILES[0]], f"{checkout / 'src'} is not the top of a checkout's work tree"),
            ("a checkout that is no repository", ["--upstream", str(scratch / "installed"), *told, FILES[0]], f"Git does not say that {scratch / 'installed'} is the top of a checkout's work tree: `git "),
            ("a list that is not there", ["--upstream", str(checkout), *told, "--together", str(scratch / "no-list.txt")], "No list of the files measured together at"),
            ("a history the repository does not have", ["--upstream", str(checkout), "--history", "1" * 40, *outside, FILES[0]], f"does not show commit {'1' * 40}: `git "),
            (
                "a history whose last tree master does not hold as one commit",
                ["--upstream", str(checkout), "--history", copied, *outside, FILES[0]],
                f"No commit that HEAD reaches has the tree of {copied}",
            ),
            (
                "an earlier release that is the pinned one",
                ["--upstream", str(checkout), *told, "--earlier", str(scratch / "installed/sources"), FILES[0]],
                "Each release --earlier names has to be earlier than the one the report is against",
            ),
            ("neither a checkout nor sources", [*told, FILES[0]], "one of the arguments --upstream --sdk-sources is required"),
        ]
        for name, arguments, message in refused:
            status, output = run(*arguments)
            if status == 0 or message not in output:
                failures.append(f"{name}: not refused with `{message}`:\n{output}")
        # The repository's own list is the default: without it, and without another, nothing is measured.
        (root / LIST).unlink()
        status, output = run("--upstream", str(checkout), *told, FILES[0])
        if status == 0 or f"No list of the files measured together at {root / LIST}" not in output:
            failures.append(f"a repository without its list: not refused:\n{output}")
    # Each failure begins a line with `FAILED: ` and the case's own words; what a script said for it follows.
    for failure in failures:
        print(f"FAILED: {failure}", file=sys.stderr)
    if failures:
        sys.exit(1)
    print(
        f"{len(SOURCES) + 1} sources' lines are counted once each, as their base's text, text elsewhere in the pinned commit, earlier only, the "
        "first commit's or a later one's, against a pinned commit, three earlier releases and a branch that master holds as one commit; "
        "each base and its shares are the report's, or those of the base the manifest records; short lines are counted whole where the "
        "first version had them; two configuration files are measured by the line; the second list has each kind of line the measure "
        "cannot hold; the files of a list are measured together whichever are printed, each named once however it is spelled; a graft "
        f"of the history and a replace ref in the checkout are not followed; {len(refused) + len(spoiled) + 7} requests are refused"
    )


if __name__ == "__main__":
    main()
