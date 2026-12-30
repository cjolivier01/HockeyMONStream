#!/usr/bin/env python3
"""What the one application's AMD sides say of a player scan in words that are written elsewhere too.

The scan's graph (amd_sides/ScanGraph.cpp) gives the detector's model identity what a launch adds to the
detector's own configuration in the words the AMD launcher's scan gives it (AmdPlayerFrameScan.cpp), reads
each of the mask's two ratios as the builder of the mask's bin reads it (amd_sides/ProgramBins.cpp), and
refuses a detector that was compiled without the model cache in the launcher's sentence
(amd_sides/ScanGraph.h). None of those texts can be included from the file that has it, so this test reads
both and fails when they part: the statements token by token, and the sentence as a string of the launcher's
source.

Arguments: AmdPlayerFrameScan.cpp, amd_sides/ProgramBins.cpp, amd_sides/ScanGraph.cpp, amd_sides/ScanGraph.h.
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


def between(text, first, last):
    """The tokens from the first `first` to the end of the first `last` behind it, or None."""
    start = text.find(first)
    end = text.find(last, start) if start >= 0 else -1
    return tokens(text[start:end + len(last)]) if end >= 0 else None


def literals(text):
    """Every string literal of a source, adjacent ones joined as the compiler joins them."""
    joined = re.sub(r'"\s+"', "", code(text))
    return [re.sub(r"\\(.)", r"\1", found) for found in re.findall(r'"((?:\\.|[^"\\\n])*)"', joined)]


def main(launcher_file, bins_file, graph_file, header_file):
    launcher, bins, graph, header = (open(name, encoding="utf-8").read() for name in (
        launcher_file, bins_file, graph_file, header_file))

    # What a launch adds to the detector's own configuration: the launcher's statements, which read its
    # launch's two-tile settings, and the side's, which are handed them.
    theirs = between(code(launcher), "std::ostringstream detector_settings;", 'detector_settings << "off";')
    expect(theirs is not None, "the launcher's scan writes the detector's settings in statements of its own")
    ours = block(code(graph), "std::string DetectorSettings(const std::optional<hm::detection::TileInferenceSettings>& "
                              "tiling) {")
    expect(ours is not None, "the side has its DetectorSettings")
    if theirs is not None and ours is not None:
        expect(ours[-7:] == tokens("return detector_settings.str();"),
               "the side's function ends with the text it wrote: %s" % " ".join(ours[-7:]))
        handed = " ".join(theirs).replace("launch . tiling", "tiling")
        expect(" ".join(ours[:-7]) == handed,
               "the side's statements are the launcher's:\n  the side: %s\n  launcher: %s" % (
                   " ".join(ours[:-7]), handed))
        expect(len(theirs) > 30 and " ".join(theirs).count("launch . tiling") == 3 and
               "setprecision" in theirs and '"tiling="' in theirs and '",merge-iou:"' in theirs,
               "the launcher's statements are the ones read: %s" % " ".join(theirs))
        expect(code(launcher).count("std::ostringstream detector_settings;") == 1 and
               code(launcher).count("detector_settings.str()") == 1,
               "the launcher writes those settings once, and gives them to its graph once")

    # One of the mask's two ratios, as the builder of the mask's bin reads it.
    opening = "absl::StatusOr<float> Ratio(const hm::gst::PluginProperty& property) {"
    theirs, ours = block(code(bins), opening), block(code(graph), opening)
    expect(theirs is not None and ours is not None, "the builder and the scan's graph each read a ratio")
    if theirs is not None and ours is not None:
        expect(" ".join(ours) == " ".join(theirs),
               "the scan's graph reads a ratio as the builder does:\n  the graph: %s\n   builder: %s" % (
                   " ".join(ours), " ".join(theirs)))
        expect(len(theirs) > 60 and "strtod" in theirs and "isfinite" in theirs,
               "the builder's reading is the one read: %s" % " ".join(theirs))
    # And the two names it is asked for are the builder's.
    for name in ("raise-bbox-center-by-height-ratio", "lower-bbox-bottom-by-height-ratio"):
        expect(name in literals(bins) and name in literals(graph), "both name the ratio %s" % name)

    # A detector compiled without the model cache, in the launcher's sentence.
    said = dict(re.findall(r'inline constexpr char (kScan\w+)\[\] =\s*((?:"(?:\\.|[^"\\\n])*"\s*)+);', code(header)))
    expect(sorted(said) == ["kScanNeedsTheModelCache"], "the sentence the side says in the launcher's words: %s" %
           sorted(said))
    theirs = literals(launcher)
    for name, text in sorted(said.items()):
        sentence = "".join(literals(text))
        expect(theirs.count(sentence) == 1, "%s is a sentence of the launcher's scan, once: %s" % (name, sentence))

    print("%d failed" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    if len(sys.argv) != 5:
        print("usage: ScanTextTest.py AmdPlayerFrameScan.cpp amd_sides/ProgramBins.cpp amd_sides/ScanGraph.cpp "
              "amd_sides/ScanGraph.h")
        sys.exit(2)
    sys.exit(main(*sys.argv[1:]))
