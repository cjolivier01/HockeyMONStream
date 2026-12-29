#include "src/apps/hstream-cli/amd_sides/LauncherStitcher.h"

#include <cstdio>
#include <exception>
#include <mutex>

#include "hstream/src/libs/program/AmdProgramSettings.h"

namespace hm::application::amd {
namespace {
constexpr char kOutputBuffers[] = "num-output-buffers";
constexpr char kPrivateProperties[] = "private-properties";
// The stitcher's own property for the workspace, in the two spellings it reads.
constexpr const char* kWorkspace[] = {"compact-workspace", "compact_workspace"};

std::mutex kept_mutex;
std::optional<LauncherStitcher> kept;

// A count written as a number or as its text; nothing for anything else.
std::optional<unsigned> Count(const YAML::Node& node) {
  if (!node.IsDefined() || !node.IsScalar())
    return std::nullopt;
  const std::string& text = node.Scalar();
  if (text.empty() || text.size() > 9 || text.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  return static_cast<unsigned>(std::stoul(text));
}

// A switch as the stitcher reads a private one: 1 and `true`, 0 and `false`; nothing for anything else.
std::optional<bool> Switch(const YAML::Node& node) {
  if (!node.IsDefined() || !node.IsScalar())
    return std::nullopt;
  const std::string& text = node.Scalar();
  if (text == "1" || text == "true")
    return true;
  if (text == "0" || text == "false")
    return false;
  return std::nullopt;
}

// " (GPU memory profile: NAME)" where the document says which profile the configurator resolved.
std::string ProfileWords(const YAML::Node& document) {
  if (!document.IsDefined() || !document.IsMap())
    return {};
  const YAML::Node runtime = document["runtime"];
  if (!runtime.IsDefined() || !runtime.IsMap())
    return {};
  const YAML::Node profile = runtime["resolved_gpu_memory_profile"];
  if (!profile.IsDefined() || !profile.IsScalar() || profile.Scalar().empty())
    return {};
  return " (GPU memory profile: " + profile.Scalar() + ")";
}

// One line of the launch's log, written in one call.
void Say(std::vector<std::string>& said, const std::string& line) {
  std::fputs((line + "\n").c_str(), stderr);
  said.push_back(line);
}
} // namespace

absl::StatusOr<LauncherStitcher> ReadLauncherStitcher(const hm::config::ProgramConfiguration& configuration) {
  LauncherStitcher stitcher;
  try {
    // The count, as the launcher's graph reads it where it makes its stitcher.
    const YAML::Node& values = configuration.values;
    const YAML::Node pipeline = values.IsMap() ? values["pipeline"] : YAML::Node(YAML::NodeType::Undefined);
    const YAML::Node section =
        pipeline.IsDefined() && pipeline.IsMap() ? pipeline["hmstitcher"] : YAML::Node(YAML::NodeType::Undefined);
    const YAML::Node buffers =
        section.IsDefined() && section.IsMap() ? section[kOutputBuffers] : YAML::Node(YAML::NodeType::Undefined);
    if (!buffers.IsDefined())
      return absl::InvalidArgumentError("pipeline.hmstitcher.num-output-buffers is missing");
    stitcher.output_buffers = buffers.as<unsigned>();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(
        std::string("pipeline.hmstitcher.num-output-buffers is no count: ") + error.what());
  }
  // The workspace, by the launcher's own resolver of `runtime.amd`.
  const auto settings = hm::program::ResolveAmdProgramSettings(configuration.values);
  if (!settings.ok())
    return settings.status();
  stitcher.compact_workspace = settings->compact_stitch_workspace;
  for (const char* spelling : kWorkspace)
    if (configuration.ranks.count(std::string("pipeline.hmstitcher.") + kPrivateProperties + "." + spelling))
      stitcher.workspace_named = true;
  return stitcher;
}

void KeepLauncherStitcher(const absl::StatusOr<LauncherStitcher>& stitcher) {
  const std::lock_guard<std::mutex> lock(kept_mutex);
  if (stitcher.ok())
    kept = *stitcher;
  else
    kept.reset();
}

std::optional<LauncherStitcher> KeptLauncherStitcher() {
  const std::lock_guard<std::mutex> lock(kept_mutex);
  return kept;
}

std::vector<std::string> GiveStitcherTheLaunchers(
    const YAML::Node& document,
    YAML::Node pipeline,
    const std::optional<LauncherStitcher>& launcher) {
  std::vector<std::string> said;
  if (!launcher || !pipeline.IsDefined() || !pipeline.IsMap())
    return said;
  // Read through a constant view: a key that is asked for and not there is not made.
  const YAML::Node& sections = pipeline;
  if (const YAML::Node section = sections["hmstitcher"]; !section.IsDefined() || !section.IsMap())
    return said;
  YAML::Node stitcher = pipeline["hmstitcher"];
  const YAML::Node& read = stitcher;
  const std::string profile = ProfileWords(document);

  // The output buffers: the launcher's count, where the section holds another or none.
  const std::optional<unsigned> buffers = Count(read[kOutputBuffers]);
  if (!buffers || *buffers != launcher->output_buffers) {
    stitcher[kOutputBuffers] = launcher->output_buffers;
    Say(said,
        "The AMD application gives its stitcher " + std::to_string(launcher->output_buffers) +
            " output buffers, as the AMD launcher does (pipeline.hmstitcher.num-output-buffers), in place of " +
            (buffers ? "the configurator's " + std::to_string(*buffers) : std::string("none")) + profile);
  }

  // The workspace: the launcher's key, where no layer names the stitcher's own property.
  if (launcher->workspace_named)
    return said;
  const YAML::Node properties = read[kPrivateProperties];
  // A section whose private properties are something other than a map is left to the parser.
  if (properties.IsDefined() && !properties.IsNull() && !properties.IsMap())
    return said;
  // What the section says: the property where it is there, and off where it is not, which is the
  // stitcher's own answer without it.
  // The stitcher takes its private properties in the section's order, so of the two spellings the one that
  // stands later is the one that holds.
  bool written = false, compact = false;
  if (properties.IsDefined() && properties.IsMap()) {
    for (const auto& entry : properties) {
      if (!entry.first.IsScalar())
        continue;
      for (const char* spelling : kWorkspace) {
        if (entry.first.Scalar() != spelling)
          continue;
        if (const std::optional<bool> value = Switch(entry.second)) {
          written = true;
          compact = *value;
        }
      }
    }
  }
  if (compact == launcher->compact_workspace && (written || !compact))
    return said;
  if (!properties.IsDefined() || properties.IsNull())
    stitcher[kPrivateProperties] = YAML::Node(YAML::NodeType::Map);
  // Written under the first spelling, where the configurator writes it; the second, which the stitcher
  // reads as well, is taken out so that the one that is written is the one that holds.
  YAML::Node own = stitcher[kPrivateProperties];
  own.remove(kWorkspace[1]);
  own[kWorkspace[0]] = launcher->compact_workspace ? "true" : "false";
  Say(said,
      std::string("The AMD application gives its stitcher ") +
          (launcher->compact_workspace ? "the compact workspace" : "no compact workspace") +
          ", as the AMD launcher does (runtime.amd.compact_stitch_workspace), in place of the configurator's " +
          (compact ? "compact workspace" : "none") + profile);
  return said;
}

} // namespace hm::application::amd
