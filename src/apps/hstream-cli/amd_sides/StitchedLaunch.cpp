// Stitched playback under a window, at the start of a launch (StitchedLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 29b.
#include "src/apps/hstream-cli/amd_sides/StitchedLaunch.h"

#include <algorithm>
#include <cstdlib>
#include <string_view>
#include <vector>

namespace hm::application::amd {
namespace {
constexpr char kStage[] = "stitching-calibration-only";
constexpr char kBenchmark[] = "benchmark-stitching-only";
constexpr char kSinks[] = "enable-sinks";
constexpr char kWindows[] = "ui-preview-windows";
constexpr const char* kArchives[] = {
    "ENCODE_FILE",
    "ENCODE_PROGRAM_4K_FILE",
    "ENCODE_PROGRAM_MOBILE_FILE",
    "ENCODE_STITCHED_FILE"};

// What the line says of its stage, its sinks and the desktop's windows.
struct Line {
  bool stage = false, benchmark = false;
  std::string sinks, windows;
};

// The line's words, as both option tables read them: a flag stands bare, and an option's value stands behind
// its `=` or is the next word, which begins with no dash.
Line Read(int argc, char* argv[]) {
  Line line;
  for (int index = 1; index < argc; ++index) {
    const std::string_view word = argv[index];
    if (word.substr(0, 2) != "--")
      continue;
    const size_t equals = word.find('=');
    const std::string_view name = word.substr(2, equals == std::string_view::npos ? word.npos : equals - 2);
    if (equals == std::string_view::npos) {
      line.stage = line.stage || name == kStage;
      line.benchmark = line.benchmark || name == kBenchmark;
    }
    if (name != kSinks && name != kWindows)
      continue;
    const std::string_view value = equals != std::string_view::npos
        ? word.substr(equals + 1)
        : std::string_view(index + 1 < argc ? argv[index + 1] : "");
    (name == kSinks ? line.sinks : line.windows) = std::string(value);
  }
  return line;
}

std::vector<std::string> Listed(const std::string& list) {
  std::vector<std::string> entries;
  for (size_t begin = 0; begin <= list.size();) {
    const size_t end = std::min(list.find(',', begin), list.size());
    entries.push_back(list.substr(begin, end - begin));
    begin = end + 1;
  }
  return entries;
}
} // namespace

std::optional<std::string> StitchedPreviewLineRefused(
    int argc,
    char* argv[],
    const std::function<const char*(const char*)>& variable) {
  const Line line = Read(argc, argv);
  if (!line.stage && !line.benchmark)
    return std::nullopt;
  const std::vector<std::string> sinks = Listed(line.sinks);
  bool renders = false;
  const char* archive = nullptr;
  for (const std::string& sink : sinks) {
    renders = renders || sink == "RENDER";
    for (const char* written : kArchives)
      if (!archive && sink == written)
        archive = written;
  }
  if (!renders)
    return std::nullopt;
  // The benchmark's stage hands its sinks the panorama as well: it plays into the sink that discards alone.
  if (line.benchmark)
    return std::string("the stitching benchmark into a window (--benchmark-stitching-only with the render sink)");
  if (archive)
    return std::string("a stitched playback into a window with an archive beside it (") + archive +
        " with the render sink and --stitching-calibration-only)";
  // The desktop's windows by their channels: CHANNEL:WINDOW, and Program is no channel of such a launch.
  for (const std::string& entry : Listed(line.windows))
    if (entry.substr(0, entry.find(':')) == "program")
      return std::string(
          "a window for Program on a stitched playback (--ui-preview-windows names program with "
          "--stitching-calibration-only)");
  // A managed run, as the publication reads its name: one that is empty is none.
  const char* manifest = variable ? variable("HSTREAM_JOB_MANIFEST") : std::getenv("HSTREAM_JOB_MANIFEST");
  if (manifest && *manifest)
    return std::string(
        "a stitched playback into a window in a managed run (HSTREAM_JOB_MANIFEST with the render "
        "sink)");
  return std::nullopt;
}

std::optional<std::string> StitchedPreviewNotShown(const ProgramLaunch& launch) {
  // The render sink's own section, by the rule of Program's preview: what an NVIDIA launch's render sink
  // does by a key there the monitor does by another rule, as Program's preview does.
  std::optional<std::string> refused = ProgramPreviewNotShown(launch);
  static const std::string kPrograms = "a Program launch whose settings do not read: ";
  if (refused && refused->rfind(kPrograms, 0) == 0)
    refused = "a stitched playback whose settings do not read: " + refused->substr(kPrograms.size());
  return refused;
}

} // namespace hm::application::amd
