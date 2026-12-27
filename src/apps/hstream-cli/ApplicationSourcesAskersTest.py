#!/usr/bin/env python3
"""The application's files ask the sources seam and read no member of the source bin.

    ApplicationSourcesAskersTest.py PipelineApp.cpp configurator.cpp deepstream_app.cpp

The functions of the three files that the table below names ask ApplicationSources.h about the source bin
their pipeline holds. On NVIDIA a function that read the bin's member again, where it asks the seam, would do
what it did: the seam's side there reads that member. So no launch tells the two apart, and this reads the
sources.

For each of them it holds:

- the bin is only handed on: `multi_src_bin`, and a reference the function makes to it or to such a
  reference, is followed by nothing but the end of an argument or of the declaration, never by a member,
  also not behind a parenthesis that closes around it, and the function makes no copy of the bin;
- each function of the seam is asked the number of times the table below gives for the function, and no
  other is asked there.

No function of the table names a member: create_pipeline() hands the audio builder the bin itself.
configurator.cpp, whose function that listed the recorded cameras left for the seam's side, names no type
of a source and has no such function. deepstream_app.cpp, whose lines about an error a source posted and
about the sources' depayloaders left for the seam's side, names neither type of the source bin and not
the restart of a source.

A function that is not found, or is found twice, fails the test: the table names the functions by what
they are called.

What this reading sees is a member named in these ways and no other: after `multi_src_bin` itself, also
behind parentheses that close around it; after a name the function declares with `&` or `*` and gives, with
`=`, the bin by its path, its address or another such name; and a name declared without `&` or `*` and
given the bin with `=`, which is a copy. A member named any other way passes unseen. Examples: a reference
or a pointer made with braces or parentheses in place of `=`, through a cast, from `*&` or
`std::addressof`, or through a conditional; an index after the parenthesised address; a lambda's capture;
a macro that names the bin or is given it; `offsetof` into the bin's type. The sample's link macro is given
the seam's answer, not the bin.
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
        "PipelineApplication::seek_runtime_impl": {"HasPlaylist": 1, "ExactPair": 1},
        "PipelineApplication::try_complete_runtime_seek": {"InitialOffsetsConfigured": 1, "HasPlaylist": 1},
        "PipelineApplication::seek_runtime_sources": {
            "SeekBegin": 1,
            "SeekFlush": 1,
            "SeekUnlink": 1,
            "SeekRemove": 1,
            "SeekCreate": 1,
            "SeekConfigure": 1,
            "SeekLink": 1,
            "Count": 1,
            "SeekStart": 1,
        },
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
        "stop_sources_for_seek": {"SeekStop": 1},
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
    """What the body reads of the bin: a member after `multi_src_bin` or after a reference to it, and a copy.

    A reference is a name the body declares with `&` or `*` and gives `multi_src_bin`, its address or another
    such name. A member stands after the name, or after parentheses that close around it, as in
    `(&x.multi_src_bin)->m`. A copy is a name declared without `&` or `*` and given the bin or what a
    reference stands for.
    """
    wrong = []
    names = ["multi_src_bin"]
    # What a name can be given so that it stands for the bin: the bin by its path, or its address, in
    # parentheses or not. What a function returns for the bin is not the bin.
    path = r"\(*\s*&?\s*\(*\s*(?:\w+\s*(?:\.|->)\s*)*(?:%s)\s*\)*\s*;"
    # References, and references to references, until no new one is found.
    while True:
        known = "|".join(re.escape(name) for name in names)
        found = [
            alias.group(1)
            for alias in re.finditer(r"[&*]\s*(\w+)\s*=\s*" + path % known, body)
            if alias.group(1) not in names
        ]
        if not found:
            break
        names.extend(dict.fromkeys(found))
    for name in names:
        for match in re.finditer(r"\b" + re.escape(name) + r"\s*(?:\)\s*)*(\.|->)\s*(\w+)", body):
            between = ")" if ")" in match.group(0) else ""
            wrong.append("%s%s%s%s" % (name, between, match.group(1), match.group(2)))
    known = "|".join(re.escape(name) for name in names)
    copied = re.compile(r"(?<![&*\w])(?<![&*]\s)(\w+)\s*=\s*\*?\s*" + path % known)
    for copy in copied.finditer(body):
        if copy.group(1) not in names:
            wrong.append("a copy of the bin, %s" % copy.group(1))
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
