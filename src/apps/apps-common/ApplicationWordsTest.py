#!/usr/bin/env python3
"""The four files both backends compile say nothing in a string that only NVIDIA's build means.

    ApplicationWordsTest.py PipelineApp.cpp configurator.cpp deepstream_app.cpp deepstream_dsfieldmask.cpp

A compiler does not read a string. The application's own files once named, in strings, a record with the
backend's name in it, two properties of NVIDIA's inference element, four of its mask element, a variable only
its sink bin reads, and words a user reads. Each is behind a seam now (ModelPreparation.h, deepstream_sinks.h,
BackendIdentity.h, deepstream_dsfieldmask.h), and on NVIDIA no launch can tell whether a file asks the seam
or says the words again itself, because they are the same words. So this reads the sources: none of the four
holds one of those words outside a comment, and PipelineApp.cpp asks the seams where the words stood.

Comments are left out: a comment may say what a line is for.
"""
import re
import sys

TOKEN = re.compile(
    r"""
    (?P<comment>//[^\n]*|/\*.*?\*/)
  | (?P<string>"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*')
  | (?P<other>.)
    """,
    re.S | re.X,
)

# What no shared file says, and the seam that says it.
WORDS = (
    ("HSTREAM_DETECTION_BENCHMARK", "the detection benchmark's record (ModelPreparation.h)"),
    ("backend=nvidia", "the backend's name in a record (ModelPreparation.h, ApplicationStartup.h)"),
    ("engine=", "an engine in a record (ModelPreparation.h)"),
    ("input-tensor-meta", "a property of NVIDIA's inference element (ModelPreparation.h)"),
    ("unique-id", "a property of NVIDIA's mask element (deepstream_dsfieldmask.h)"),
    # The configurator writes a key of that name into the pipeline document's mask section, which the
    # application's parser reads on both backends: a key of the configuration, not a property set on an element.
    ("detection-mask", "a property of NVIDIA's mask element (deepstream_dsfieldmask.h)", ("configurator.cpp",)),
    ("require-existing-mask", "a property of NVIDIA's mask element (deepstream_dsfieldmask.h)"),
    ("HM_RENDER_SINK", "the variable NVIDIA's sink bin reads (deepstream_sinks.h)"),
    ("ximagesink", "a sink of NVIDIA's sink bin (deepstream_sinks.h)"),
    ("Nvidia DeepStream Demo", "what --help says the program is (BackendIdentity.h)"),
    ("Preparing TensorRT", "the start-up stage's first line (ModelPreparation.h)"),
)

failures = 0


def expect(condition, message):
    global failures
    if not condition:
        failures += 1
        print("FAILED: " + message)


def code(text):
    """The text with its comments blanked, line structure kept."""
    out = []
    for match in TOKEN.finditer(text):
        token = match.group(0)
        out.append(re.sub(r"[^\n]", " ", token) if match.lastgroup == "comment" else token)
    return "".join(out)


def function(text, opening):
    """The body of the function whose definition holds `opening` on its first line, comments blanked."""
    start = text.find(opening)
    if start < 0:
        return ""
    brace = text.find("{", start)
    depth = 0
    for index in range(brace, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return text[brace:index + 1]
    return ""


def main():
    paths = sys.argv[1:]
    if len(paths) != 4:
        print(__doc__, file=sys.stderr)
        return 2
    sources = {}
    for path in paths:
        with open(path, encoding="utf-8") as handle:
            sources[path.rsplit("/", 1)[-1]] = code(handle.read())
    expect(
        sorted(sources) == ["PipelineApp.cpp", "configurator.cpp", "deepstream_app.cpp", "deepstream_dsfieldmask.cpp"],
        "the four shared files are read, and were given: %s" % sorted(sources))

    for name, text in sorted(sources.items()):
        for word, what, *left_out in WORDS:
            if left_out and name in left_out[0]:
                continue
            lines = [number for number, line in enumerate(text.split("\n"), 1) if word in line]
            expect(not lines, "%s says %r at line %s: %s is the seam's to say" % (name, word, lines, what))

    application = sources.get("PipelineApp.cpp", "")
    # The benchmark's two questions stand on either side of the preparation, each for a benchmark alone.
    configure = function(application, "PipelineApplication::configureInstances(")
    selected = configure.find("hm::application::SelectedBenchmarkDetector(")
    prepared = configure.find("hm::application::PrepareModels(")
    reported = configure.find("hm::application::ReportDetectionBenchmark(")
    expect(
        0 <= selected < prepared < reported,
        "configureInstances asks what the benchmark measures, prepares the models and then reports, in that order "
        "(at %d, %d, %d of its text)" % (selected, prepared, reported))
    for name, at in (("SelectedBenchmarkDetector", selected), ("ReportDetectionBenchmark", reported)):
        before = configure[:at].rstrip().split("\n")
        guard = [line.strip() for line in before[-4:]]
        expect(
            "if (benchmark_detection_) {" in guard,
            "%s is asked for a detection benchmark alone: the lines before it are %r" % (name, guard))
    # Both are handed the detector's section of the pipeline document and the configuration's directory, and
    # the second what the first answered.
    flat = re.sub(r"\s+", " ", configure)
    arguments = 'config["pipeline"]["primary-gie"], fs::path(app_ctx->app_config_file()).parent_path()'
    asked = "HM_ASSIGN_OR_RETURN( benchmark_detector, hm::application::SelectedBenchmarkDetector( %s));" % arguments
    expect(
        asked in flat,
        "what the benchmark measures is asked with the detector's section and the configuration's directory")
    expect(
        "HM_RETURN_IF_ERROR( hm::application::ReportDetectionBenchmark( %s, benchmark_detector));" % arguments in flat,
        "the record is asked for with the same two and with what the first question answered")
    expect(
        configure.count("hm::application::SelectedBenchmarkDetector(") == 1
        and configure.count("hm::application::ReportDetectionBenchmark(") == 1
        and application.count("SelectedBenchmarkDetector(") == 1
        and application.count("ReportDetectionBenchmark(") == 1,
        "each of the two is asked once, in configureInstances")

    # An inference section's file is read by the header's function, which NVIDIA's side of the benchmark reads
    # the detector's by too.
    expect(
        re.sub(r"\s+", " ", application).count(
            'hm::pipeline_internal::resolve_asset_config_path(section["config-file"].as<std::string>(), '
            "config_directory)") == 1
        and application.count("resolve_asset_config_path(") == 1,
        "the application reads an inference section's file by AssetConfigPath.h's function, at one place")

    # The detector's device is asked for each context, with the application's own set, before the windows open.
    main_loop = function(application, "PipelineApplication::createMainLoop(")
    checked = main_loop.find("hm::application::CheckDetectorDevice(*app, checked_detector_gpus_)")
    windows = main_loop.find("preview_->OpenWindows(app_contexts)")
    expect(0 <= checked < windows, "createMainLoop checks each detector's device before the windows are opened")
    # The text before the call ends inside the call's own line; the line before that one is the loop's.
    before = [line.strip() for line in main_loop[:checked].split("\n")[-2:-1]]
    expect(
        before == ["for (const auto& app : app_contexts)"],
        "for every context of the stage: the line before the check's is %r" % before)
    expect(application.count("CheckDetectorDevice(") == 1, "and it is asked at that one place")
    expect("g_object_get(detector" not in application, "the shared file reads no property of a detector")

    # The window's id goes to the sinks seam as the launch gave it, and the summary comes from the identity's.
    run = function(application, "absl::Status PipelineApplication::run(")
    expect(
        run.count("prefer_render_sink_for_window(render_window_id_);") == 1
        and application.count("prefer_render_sink_for_window(") == 1,
        "run hands the launch's window to the sinks seam, once and whatever its value")
    preferred = run.find("prefer_render_sink_for_window(render_window_id_);")
    expect(
        run[:preferred].rstrip().endswith("}") and "if (" not in run[:preferred].rstrip().split("\n")[-1],
        "and under no condition of its own")
    expect(
        run.count("g_option_context_new(hm::application::OptionsSummary())") == 1
        and application.count("g_option_context_new(") == 1,
        "the option table is introduced with the identity seam's words")

    if failures:
        print("%d checks failed" % failures)
        return 1
    print("the four shared files say none of %d words, and PipelineApp.cpp asks the seams instead" % len(WORDS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
