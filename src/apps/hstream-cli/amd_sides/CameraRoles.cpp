// Whether the application keeps the camera roles a game saves (CameraRoles.h): the stitching library's own
// question, asked as the gathering of a launch's cameras asks it, and the words for the lines that read
// saved cameras.
// docs/gpu-backend-one-application-plan.md, unit 31h.
#include "src/apps/hstream-cli/amd_sides/CameraRoles.h"

#include <cstdlib>
#include <exception>
#include <filesystem>
#include <regex>
#include <system_error>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/stitching/CalibrationModels.h"
#include "hstream/src/libs/stitching/CalibrationPlaylists.h"
#include "hstream/src/libs/stitching/SourceIdentity.h"
#include "hstream/src/libs/stitching/VideoDiscovery.h"

namespace hm::application::amd::cameras {
namespace {
namespace fs = std::filesystem;

// Whether the rink model is named by hand, which the gathering gives no name a record can hold.
bool ModelNamedByHand() {
  const char* named = std::getenv("HM_RINK_ONNX_MODEL");
  return named && *named;
}

// Whether the game's directory holds a camera's own directory as the discovery of its recordings reads one
// (VideoDiscovery.cpp, discover_videos): a directory that is no link, named `cam` and a number.
bool HasACamerasDirectory(const fs::path& game) {
  static const std::regex camera(R"(cam[0-9]+)", std::regex::icase);
  std::error_code failed;
  for (fs::directory_iterator entry(game, failed), end; !failed && entry != end; entry.increment(failed)) {
    std::error_code ignored;
    if (entry->is_symlink(ignored) || !entry->is_directory(ignored))
      continue;
    if (std::regex_match(entry->path().filename().string(), camera))
      return true;
  }
  return false;
}

// Why the record does not keep the roles, by the first of what it holds that is not the launch's.
std::string Why(const YAML::Node& effective, const std::string& model, bool by_hand) {
  if (by_hand)
    return "the rink model is named by hand (HM_RINK_ONNX_MODEL), and a record of the cameras holds the name the "
           "models' store gives it";
  if (model.empty()) {
    const auto path = hm::stitching::rink_model_path();
    return "the rink model the record of the cameras names is not on this host (" +
        std::string(path.ok() ? "it has no name" : path.status().message()) + ")";
  }
  const auto record = hm::stitching::ParseSourceIdentity(
      hm::get_node(effective, "game.stitching.source_identity").value_or(YAML::Node()));
  if (!record)
    return "the game holds no record of what its cameras' roles were inferred from (game.stitching.source_identity)";
  const auto method = hm::get_node(effective, "stitching.sync_method");
  if (method && method->IsScalar() && method->Scalar() != record->sync_method)
    return "the game's record of its cameras names the synchronization method " + record->sync_method +
        ", and the launch's settings resolve " + method->Scalar() + " (stitching.sync_method)";
  if (record->rink_model != model)
    return "the game's record of its cameras names the rink model " + record->rink_model + ", and this host's is " +
        model;
  return "the game's record of its cameras (game.stitching.source_identity) no longer describes its recordings, "
         "their starts and flips, or the offsets the game saves";
}

} // namespace

std::string RecordedRinkModel() {
  if (ModelNamedByHand())
    return {};
  const auto file = hm::stitching::rink_model_path();
  return file.ok() ? file->filename().string() : std::string();
}

absl::StatusOr<SavedRoles> SeeSavedRoles(const ProgramLaunch& launch, bool forced) {
  SavedRoles seen;
  try {
    // The launch as the configurator resolves it, which is what the gathering is given.
    const YAML::Node& effective = launch.Restored().values;
    const auto selection = hm::stitching::select_explicit_stitching_videos(effective, forced);
    // Roles that do not read are the application's to refuse. Roles the desktop chose are never inferred,
    // and neither are roles that no layer saves: the gathering's question answers no for both before it
    // looks at a recording (refresh_generated_camera_roles).
    if (!selection.error.empty() || selection.ui_roles_are_authoritative ||
        (!selection.left_is_explicit && !selection.right_is_explicit))
      return seen;
    // And for a game of any other layout whose calibration is not stale from its input, whatever its
    // directory holds: the recordings are listed only where the roles can expire.
    const bool stale_input =
        hm::get_node_value<std::string>(effective, "hstream_ui.stitching_calibration.stale_from", "") == "input";
    if (!HasACamerasDirectory(launch.game) && !stale_input)
      return seen;
    const auto recordings = hm::stitching::get_available_videos(launch.game.string(), false, &effective);
    if (!recordings.ok())
      return recordings.status();
    const std::string model = RecordedRinkModel();
    if (!hm::stitching::generated_camera_roles_expired(effective, selection, *recordings, launch.game, model))
      return seen;
    seen.found_again = true;
    seen.model_named_by_hand = ModelNamedByHand();
    seen.why = Why(effective, model, seen.model_named_by_hand);
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
    return SavedRoles{};
  }
  return seen;
}

std::optional<forms::NotTaken> ReadsCamerasFoundAgain(const SavedRoles& roles, const std::string& game, Reader reader) {
  if (!roles.found_again)
    return std::nullopt;
  const char* const line = reader == Reader::kDetectionBenchmark ? "a detection benchmark"
      : reader == Reader::kPlayerScan                            ? "a player scan"
                                                                 : "a materialization";
  return forms::NotTaken{
      std::string(line) + " of a game whose cameras the application would find again first (" + game + ": " +
          roles.why + ")",
      roles.model_named_by_hand
          ? std::string("unset HM_RINK_ONNX_MODEL: a model that is named by hand has no name a record can hold")
          : "play " + game +
              " once on the panorama's line or into the sink that discards: the application then infers the "
              "roles, synchronizes the cameras and records what it found"};
}

} // namespace hm::application::amd::cameras
