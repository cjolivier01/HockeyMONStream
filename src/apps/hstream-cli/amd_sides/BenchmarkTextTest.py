#!/usr/bin/env python3
"""What the one application's AMD start-up says and does in the AMD launcher's words for a benchmark.

The start-up finishes the decode benchmark itself (amd_sides/BenchmarkLaunch.cpp, FinishDecodeBenchmark) with
the statements the launcher's main finishes it with (AmdPipelineApp.cpp), and refuses a detection benchmark
the launcher's own would refuse in the launcher's sentences (amd_sides/BenchmarkLaunch.h). Neither text can
be included from the launcher's file, so this test reads both and fails when they part: the statements token
by token, the selected VA plugin's file under the launcher's name for it, and each sentence as a string of the
launcher's source.

Arguments: AmdPipelineApp.cpp, amd_sides/BenchmarkLaunch.cpp, amd_sides/BenchmarkLaunch.h.
"""
import re
import sys

failures = []


def expect(condition, what):
    if not condition:
        failures.append(what)
        print("FAILED:", what)


def code(text):
    """C++ source without its comments; string and character literals are kept whole."""
    pattern = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
    return pattern.sub(lambda found: found[0] if found[0][0] in "\"'" else " ", text)


def tokens(text):
    return re.findall(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'|[A-Za-z_][A-Za-z_0-9]*|[0-9]+|\S', text)


def block(text, opening):
    """The tokens between the braces of the first block that `opening` opens, or None."""
    start = text.find(opening)
    if start < 0:
        return None
    depth, at = 0, text.index("{", start + len(opening) - 1)
    for index in range(at, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if depth == 0:
                return tokens(text[at + 1:index])
    return None


def literals(text):
    """Every string literal of a source, adjacent ones joined as the compiler joins them."""
    joined = re.sub(r'"\s+"', "", code(text))
    return [re.sub(r"\\(.)", r"\1", found) for found in re.findall(r'"((?:\\.|[^"\\\n])*)"', joined)]


def main(launcher_file, finish_file, benchmark_file):
    launcher, finish, benchmark = (open(name, encoding="utf-8").read() for name in (
        launcher_file, finish_file, benchmark_file))

    # The decode benchmark: the launcher's statements, and the start-up's from gst_init on.
    theirs = block(code(launcher), "if (decode_benchmark) {")
    expect(theirs is not None, "the launcher's main finishes the decode benchmark in a block of its own")
    ours = block(code(finish), "int FinishDecodeBenchmark(int argc, char* argv[], "
                               "const std::filesystem::path& selected_va_plugin) {")
    expect(ours is not None, "the side has its FinishDecodeBenchmark, with the plugin's file by the launcher's name")
    if theirs is not None and ours is not None:
        expect("gst_init" in ours, "the side's function starts GStreamer")
        if "gst_init" in ours:
            ours = ours[ours.index("gst_init"):]
        expect(" ".join(ours) == " ".join(theirs),
               "the side's statements are the launcher's:\n  the side: %s\n  launcher: %s" % (
                   " ".join(ours), " ".join(theirs)))
        expect(len(theirs) > 40 and theirs[:2] == ["gst_init", "("] and theirs[-3:] == ["return", "code", ";"],
               "the launcher's block is the one read: %s" % " ".join(theirs))
        expect(" ".join(theirs).count("selected_va_plugin") == 1 and " ".join(ours).count("selected_va_plugin") == 1,
               "the selected plugin's file is named once in each")

    # The detection benchmark's refusals in the launcher's words.
    said = dict(re.findall(r'inline constexpr char (kBenchmark\w+)\[\] =\s*((?:"(?:\\.|[^"\\\n])*"\s*)+);',
                           code(benchmark)))
    expect(sorted(said) == ["kBenchmarkIsStitched", "kBenchmarkIsUnrotated", "kBenchmarkNeedsADetector"],
           "the three sentences the side says in the launcher's words: %s" % sorted(said))
    theirs = literals(launcher)
    for name, text in sorted(said.items()):
        sentence = "".join(literals(text))
        expect(len(sentence) > 30, "%s is a sentence: %r" % (name, sentence))
        expect(theirs.count(sentence) == 1, "%s is one string of the launcher's source: %r" % (name, sentence))

    print("%d failed" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    if len(sys.argv) != 4:
        print("usage: BenchmarkTextTest.py AmdPipelineApp.cpp amd_sides/BenchmarkLaunch.cpp "
              "amd_sides/BenchmarkLaunch.h")
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
