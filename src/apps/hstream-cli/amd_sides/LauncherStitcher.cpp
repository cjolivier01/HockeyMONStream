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
// The AMD launcher's key for the workspace.
constexpr char kWorkspaceKey[] = "runtime.amd.compact_stitch_workspace";

std::mutex kept_mutex;
std::optional<LauncherStitcher> kept;

// The child of `node` under `key` where `node` is a map that has one; else a node that is not defined.
// A walk made of these does not throw: yaml-cpp throws where a scalar is looked into, and where a node
// that is not there is asked what it is.
YAML::Node Child(const YAML::Node& node, const char* key) {
  if (node.IsDefined() && node.IsMap())
    if (const YAML::Node child = node[key]; child.IsDefined())
      return child;
  return YAML::Node(YAML::NodeType::Undefined);
}

// A count written as a number or as its text; nothing for anything else, a node that is not there
// included.
std::optional<unsigned> Count(const YAML::Node& node) {
  const std::string& text = node.Scalar();
  if (text.empty() || text.size() > 9 || text.find_first_not_of("0123456789") != std::string::npos)
    return std::nullopt;
  return static_cast<unsigned>(std::stoul(text));
}

// " (GPU memory profile: NAME)" where the document says which profile the configurator resolved.
std::string ProfileWords(const YAML::Node& document) {
  const std::string profile = Child(Child(document, "runtime"), "resolved_gpu_memory_profile").Scalar();
  return profile.empty() ? std::string() : " (GPU memory profile: " + profile + ")";
}

// One line of the launch's log, written in one call.
void Say(std::vector<std::string>& said, const std::string& line) {
  std::fputs((line + "\n").c_str(), stderr);
  said.push_back(line);
}
} // namespace

absl::StatusOr<LauncherStitcher> ReadLauncherStitcher(const hm::config::ProgramConfiguration& configuration) {
  LauncherStitcher stitcher;
  const YAML::Node buffers = Child(Child(Child(configuration.values, "pipeline"), "hmstitcher"), kOutputBuffers);
  if (!buffers.IsDefined())
    return absl::InvalidArgumentError("pipeline.hmstitcher.num-output-buffers is missing");
  try {
    // The count, as the launcher's graph reads it where it makes its stitcher.
    stitcher.output_buffers = buffers.as<unsigned>();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(
        std::string("pipeline.hmstitcher.num-output-buffers is no count: ") + error.what());
  }
  // The workspace's key, by the launcher's own resolver of `runtime.amd`.
  const auto settings = hm::program::ResolveAmdProgramSettings(configuration.values);
  if (!settings.ok())
    return settings.status();
  stitcher.compact_workspace = settings->compact_stitch_workspace;
  // What a layer above the baseline names: the loader records those leaves, and no leaf of the baseline
  // or of the structural file.
  for (const char* spelling : kWorkspace)
    if (configuration.ranks.count(std::string("pipeline.hmstitcher.") + kPrivateProperties + "." + spelling))
      stitcher.workspace_named = true;
  stitcher.key_named = configuration.ranks.count(kWorkspaceKey) != 0;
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
  // The section itself: what is written into it is written into the pipeline.
  YAML::Node stitcher = Child(pipeline, "hmstitcher");
  if (!launcher || !stitcher.IsMap())
    return said;
  const std::string profile = ProfileWords(document);

  // The output buffers: the launcher's count, where the section holds another or none.
  if (const std::optional<unsigned> buffers = Count(Child(stitcher, kOutputBuffers));
      buffers != launcher->output_buffers) {
    stitcher[kOutputBuffers] = launcher->output_buffers;
    Say(said,
        "The AMD application gives its stitcher " + std::to_string(launcher->output_buffers) +
            " output buffers, as the AMD launcher does (pipeline.hmstitcher.num-output-buffers), in place of " +
            (buffers ? "the configurator's " + std::to_string(*buffers) : std::string("none")) + profile);
  }

  // The workspace: the launcher's key where a layer names it and no layer names the stitcher's own
  // property; else the section stands, a layer's property or the configurator's answer.
  if (launcher->workspace_named || !launcher->key_named)
    return said;
  const YAML::Node properties = Child(stitcher, kPrivateProperties);
  // A section whose private properties are something other than a map is left to the parser.
  const bool none = !properties.IsDefined() || properties.IsNull();
  if (!none && !properties.IsMap())
    return said;
  // What the section says: the compact workspace where the property says so, and none where it says
  // anything else or is not there, which is the stitcher's own answer without it. The stitcher takes its
  // private properties in the section's order, so of the two spellings the one that stands later holds.
  bool compact = false;
  for (const auto& entry : properties)
    for (const char* spelling : kWorkspace)
      if (entry.first.Scalar() == spelling)
        compact = entry.second.Scalar() == "1" || entry.second.Scalar() == "true";
  if (compact == launcher->compact_workspace)
    return said;
  // Written under the first spelling, where the configurator writes it; the second, which the stitcher
  // reads as well, is taken out so that the one that is written is the one that holds. Private properties
  // that were not there, or were null, become a map with the property.
  YAML::Node own = stitcher[kPrivateProperties];
  own.remove(kWorkspace[1]);
  own[kWorkspace[0]] = launcher->compact_workspace ? "true" : "false";
  Say(said,
      std::string("The AMD application gives its stitcher ") +
          (launcher->compact_workspace ? "the compact workspace" : "no compact workspace") + ", as the launch's " +
          kWorkspaceKey + " says, in place of the configurator's " + (compact ? "compact workspace" : "none") +
          profile);
  return said;
}

} // namespace hm::application::amd
