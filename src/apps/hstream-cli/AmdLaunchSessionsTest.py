#!/usr/bin/env python3
"""Every launch a test of this directory starts in a session of its own ends with its test.

A case starts its launch in a session of its own where it reads what the launch left behind, and nothing that
ends the test reaches a process of another session: a test that was killed left its launch. So such a launch
is made by one function, which tells it to the test process's watch (AmdProgramLifecycleTest.py,
launched_apart), and the twins hold that a killed test leaves nothing. This test reads the rule: every Python
file of the directory, for a session that is started any other way. A cases' file that starts its launches
itself fails here until its launch is made by that function.

Usage: AmdLaunchSessionsTest.py [DIRECTORY]
"""
import ast
from pathlib import Path
import sys

# The one file that starts sessions, and the one function of it that does.
HOME, MAKER = "AmdProgramLifecycleTest.py", "launched_apart"
# The cases' files whose launches are sessions of their own: the reader has to find the maker called in each,
# so that a start which shows it fewer files than there are does not pass.
KNOWN = ["AmdCalibrationCases.py", "AmdJobCases.py", "AmdPauseCommandCases.py", "AmdPlayerScanCases.py",
         "AmdProgramLifecycleTest.py", "AmdScoreboardCases.py", "AmdSeekCases.py",
         "AmdWindowCalibrationRecorded.py"]


def sessions(source):
    """Each call of `source` that starts a process in a session of its own, as (line, function): the line of
    the call and the function it stands in, or nothing where it stands in none. A `start_new_session` that is
    not written as False counts, and so does a function the call is handed as `preexec_fn` whose name is
    `setsid`."""
    found = []

    def read(node, function):
        if isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef)):
            function = node.name
        if isinstance(node, ast.Call):
            words = {word.arg: word.value for word in node.keywords if word.arg}
            session = words.get("start_new_session")
            if session is not None and not (isinstance(session, ast.Constant) and not session.value):
                found.append((node.lineno, function))
        if (isinstance(node, ast.Attribute) and node.attr == "setsid") or (
                isinstance(node, ast.Name) and node.id == "setsid"):
            found.append((node.lineno, function))
        for child in ast.iter_child_nodes(node):
            read(child, function)

    read(ast.parse(source), None)
    return sorted(found)


def makers(source):
    """The lines of `source` that call the maker, under whatever name its file is loaded."""
    return sorted(node.lineno for node in ast.walk(ast.parse(source)) if isinstance(node, ast.Call) and (
        (isinstance(node.func, ast.Name) and node.func.id == MAKER)
        or (isinstance(node.func, ast.Attribute) and node.func.attr == MAKER)))


def main(arguments):
    directory = Path(arguments[0]) if arguments else Path(__file__).parent
    failures = []

    def expect(condition, what):
        if not condition:
            failures.append(what)
            print("FAILED: " + what, flush=True)

    # The reader, on texts of its own.
    launch = "import subprocess\ndef play(args):\n    return subprocess.Popen(args, start_new_session=%s)\n"
    expect(sessions(launch % "True") == [(3, "play")], "a session is found, with the function that starts it")
    expect(sessions(launch % "False") == [], "a launch in its test's session is none")
    expect(sessions(launch % "apart") == [(3, "play")], "a session that is one by a variable counts")
    expect(sessions("import os, subprocess\nsubprocess.Popen(args, preexec_fn=os.setsid)\n") == [(2, None)],
           "a session made by the call's name is found")
    expect(makers("process = launched_apart(args)\nother = lifecycle().launched_apart(args, env=env)\n") == [1, 2],
           "the maker is found under its own name and under a loader's")
    expect(makers("process = subprocess.Popen(args)\n") == [], "another call is not the maker")

    # The directory's files.
    files = sorted(directory.glob("*.py")) + sorted((directory / "amd_sides").glob("*.py"))
    own = Path(__file__).name
    made, started = {}, 0
    for path in files:
        source = path.read_text()
        name = str(path.relative_to(directory))
        try:
            made[name], found = makers(source), sessions(source)
        except SyntaxError as error:
            # A file that does not read is a failed expectation of this test, not an error of its own.
            expect(False, "%s does not read as Python, so its launches are not read: %s" % (name, error))
            continue
        if path.name == own:
            continue
        for line, function in found:
            started += 1
            expect(name == HOME and function == MAKER,
                   "%s:%d starts a session itself: a launch in a session of its own is made by %s (%s)" % (
                       name, line, MAKER, HOME))
    for name in KNOWN:
        expect(made.get(name), "the reader finds no launch made by %s in %s, which makes one" % (MAKER, name))
    print("%d files read, %d launches made by %s, %d sessions started, %d failed expectations" % (
        len(files), sum(len(lines) for lines in made.values()), MAKER, started, len(failures)), flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
