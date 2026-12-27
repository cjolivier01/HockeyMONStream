#!/usr/bin/env python3
"""The application's files ask the sources seam and read no member of the source bin.

    ApplicationSourcesAskersTest.py PipelineApp.cpp configurator.cpp deepstream_app.cpp

The functions of the three files that the table below names ask ApplicationSources.h about the source bin
their pipeline holds. On NVIDIA a function that read the bin's member again, where it asks the seam, would do
what it did: the seam's side there reads that member. So no launch tells the two apart, and this reads the
sources.

For each of them it holds:

- the bin is only handed on: `multi_src_bin`, and a reference the function makes to it, is followed by
  nothing but the end of an argument or of the declaration, never by a member;
- each function of the seam is asked the number of times the table below gives for the function, and no
  other is asked there.

The one member a function of the table still names is the sub-bins create_pipeline() hands to
create_hmaudio_bin(), which is the audio builder's argument and not a question of the application's: at
most once, in that call. configurator.cpp, whose function that listed the recorded cameras left for the
seam's side, names no type of a source and has no such function. deepstream_app.cpp, whose lines about an
error a source posted and about the sources' depayloaders left for the seam's side, names neither type of
the source bin and not the restart of a source.

A function that is not found, or is found twice, fails the test: the table names the functions by what
they are called.
"""
import re
import sys

COMMENT = re.compile(r"/\*.*?\*/|//(?:\\\n|[^\n])*", re.S)
STRING = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])\'')

# The questions each function asks, and how often it is written there.
ASKED = {
    "PipelineApp.cpp": {
        "PipelineApplication::createPipelines": {"ExactPair": 2, "InitialOffsetsConfigured": 1},
        "PipelineApplication::bound_playback_frames": {"PairFrameRate": 1, "ExactPair": 1},
        "PipelineApplication::playback_horizon_ns": {"ExactPair": 1},
        "PipelineApplication::collect_progress_metrics": {"HasPlaylist": 1},
        "PipelineApplication::position_initial_sources_if_ready": {"InitialSeekPending": 1},
        "PipelineApplication::observe_processed_output": {"HasPlaylist": 1},
        "pause_pipeline_for_model_initialization": {"InitialOffsetsConfigured": 1},
        "PipelineApplication::playPipelines": {"Mux": 1},
        "PipelineApplication::recreate_pipeline_impl": {"InitialOffsetsConfigured": 1},
    },
    "configurator.cpp": {
        "prepare_scoreboard_timeline": {"Live": 1, "RecordedCameras": 1},
        "Configurator::prepare_initial_pipeline_position": {"ExactPair": 1, "AllPlaylists": 1},
        "Configurator::post_config_pipeline": {
            "ExactPair": 1,
            "InitialOffsetsConfigured": 1,
            "Live": 1,
            "RecordedCameras": 1,
        },
    },
    "deepstream_app.cpp": {
        "pipeline_bus_sync_handler": {"ExactPair": 1},
        "bus_callback": {"ExactPair": 1, "RecoverFromError": 1},
        "destroy_pipeline": {"TearDown": 1},
        "create_common_elements": {"MuxIsLossless": 1},
        "create_pipeline": {"ForgetMux": 1, "Element": 2, "Mux": 1, "Count": 1},
    },
}


def code(text):
    """The text without its comments and with its strings emptied, line for line."""

    def blank(match):
        return " " + "\n" * match.group(0).count("\n")

    return STRING.sub('""', COMMENT.sub(blank, text))


def bodies(text, name):
    """The bodies of the definitions of NAME that start a line: from the brace that opens one to its match."""
    found = []
    head = re.compile(r"^[A-Za-z_][^\n;{}]*?(?<![\w:])" + re.escape(name) + r"\s*\(", re.M)
    for match in head.finditer(text):
        position = match.end()
        depth = 1
        while depth and position < len(text):
            depth += {"(": 1, ")": -1}.get(text[position], 0)
            position += 1
        rest = re.match(r"\s*(?:const\s*)?\{", text[position:])
        if not rest:
            continue  # a declaration
        start = position + rest.end()
        depth, position = 1, start
        while depth and position < len(text):
            depth += {"{": 1, "}": -1}.get(text[position], 0)
            position += 1
        found.append(text[start : position - 1])
    return found


def members(body):
    """What stands after `multi_src_bin`, or after a reference the body makes to it, that is a member."""
    wrong = []
    for match in re.finditer(r"\bmulti_src_bin\s*(\.|->)\s*(\w+)", body):
        wrong.append("multi_src_bin%s%s" % (match.group(1), match.group(2)))
    for alias in re.finditer(r"[&*]\s*(\w+)\s*=\s*[^;=]*\bmulti_src_bin\s*;", body):
        name = alias.group(1)
        for match in re.finditer(r"\b" + re.escape(name) + r"\s*(\.|->)\s*(\w+)", body):
            wrong.append("%s%s%s" % (name, match.group(1), match.group(2)))
    return wrong


def check(path):
    """What is wrong with the file at PATH, as lines."""
    wrong = []
    base = path.rsplit("/", 1)[-1]
    if base not in ASKED:
        return ["%s is not one of the three files" % path]
    with open(path, encoding="utf-8") as source:
        text = code(source.read())
    for function, expected in ASKED[base].items():
        found = bodies(text, function)
        if len(found) != 1:
            wrong.append("%s: %d definitions of %s, where one is expected" % (base, len(found), function))
            continue
        body = found[0]
        named = members(body)
        if function == "create_pipeline":
            # The audio builder's argument, until that builder is asked otherwise.
            handed = re.findall(r"create_hmaudio_bin\s*\([^;]*?\bmulti_src_bin\s*\.\s*sub_bins\s*,[^;]*;", body)
            if len(handed) <= 1 and named.count("multi_src_bin.sub_bins") == len(handed):
                named = [name for name in named if name != "multi_src_bin.sub_bins"]
        for name in named:
            wrong.append("%s: %s reads %s where it is to ask the seam" % (base, function, name))
        asked = {}
        for match in re.finditer(r"\bhm::sources::(\w+)\s*\(", body):
            asked[match.group(1)] = asked.get(match.group(1), 0) + 1
        if asked != expected:
            wrong.append(
                "%s: %s asks %s, where %s is expected"
                % (base, function, dict(sorted(asked.items())), dict(sorted(expected.items())))
            )
    if base == "configurator.cpp":
        if re.search(r"\bNvDsSrcBin\b", text):
            wrong.append("configurator.cpp names NvDsSrcBin, the type of a source")
        if re.search(r"\brecorded_camera_bins\b", text):
            wrong.append("configurator.cpp has recorded_camera_bins, which the seam's side holds")
    if base == "deepstream_app.cpp":
        for name, what in (
            ("NvDsSrcParentBin", "the type of the source bin"),
            ("NvDsSrcBin", "the type of a source"),
            ("reset_source_pipeline", "the restart of a source, which the seam's side hands to the main loop"),
        ):
            if re.search(r"\b%s\b" % name, text):
                wrong.append("deepstream_app.cpp names %s, %s" % (name, what))
    return wrong


def main():
    paths = sys.argv[1:]
    if sorted(path.rsplit("/", 1)[-1] for path in paths) != sorted(ASKED):
        print(
            "usage: ApplicationSourcesAskersTest.py PipelineApp.cpp configurator.cpp deepstream_app.cpp",
            file=sys.stderr,
        )
        return 2
    failed = False
    for path in paths:
        try:
            wrong = check(path)
        except OSError as error:
            wrong = ["%s cannot be read: %s" % (path, error)]
        for line in wrong:
            print("FAILED: " + line, file=sys.stderr)
        failed = failed or bool(wrong)
    if not failed:
        functions = sum(len(table) for table in ASKED.values())
        questions = sum(sum(counts.values()) for table in ASKED.values() for counts in table.values())
        print(
            "%d functions of %d files ask the seam at %d places and read no member of the source bin"
            % (functions, len(ASKED), questions)
        )
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
