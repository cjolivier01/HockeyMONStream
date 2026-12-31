// What the AMD start-up reads of a view edit, before the application claims its game (ViewEditLaunch.h): the
// saved request as far as it reads, whose it is, what a reframe asks of the launch's settings and which of
// Hugin's tools it runs. Nothing here writes anything, takes a lock or opens a still: the whole validation
// of a request is the stitching library's, under the game's two locks, once the configurator holds the game.
// docs/gpu-backend-one-application-plan.md, unit 30g.
#include "src/apps/hstream-cli/amd_sides/ViewEditLaunch.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <utility>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/HuginProject.h"
#include "hstream/src/libs/stitching/StitchingAlgorithms.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace hm::application::amd {
namespace {

// The saved state of a game's calibration, or a node that is not defined where the game holds none. Read
// through constant nodes, which add nothing to the document they are asked of.
YAML::Node SavedState(const YAML::Node& saved) {
  const YAML::Node none(YAML::NodeType::Undefined);
  if (!saved.IsMap())
    return none;
  const YAML::Node ui = saved["hstream_ui"];
  if (!ui.IsDefined() || !ui.IsMap())
    return none;
  const YAML::Node state = ui["stitching_calibration"];
  return state.IsDefined() && state.IsMap() ? state : none;
}

// A text of the saved state: empty where it is not there or is no text.
std::string Text(const YAML::Node& state, const char* key) {
  if (!state.IsDefined() || !state.IsMap())
    return {};
  const YAML::Node value = state[key];
  return value.IsDefined() && value.IsScalar() ? value.Scalar() : std::string();
}

// A SHA-256 as the library writes one: 64 lowercase hexadecimal digits.
bool IsSha256(const std::string& text) {
  return text.size() == 64 &&
      std::all_of(text.begin(), text.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

} // namespace

ViewEditRecord ReadViewEditRecord(const YAML::Node& saved) {
  ViewEditRecord record;
  if (!hm::stitching::HasStitchingReframeIntent(saved))
    return record;
  record.present = true;
  // The library's words for a record that is no map or of another version, which is also what is said of
  // a value of another kind than the library reads in a field.
  static constexpr char kInvalid[] = "Invalid or unsupported stitching reframe intent";
  try {
    const YAML::Node request = SavedState(saved)["reframe"];
    if (!request.IsDefined() || !request.IsMap() || !request["version"] || request["version"].as<int>() != 1) {
      record.unread = kInvalid;
      return record;
    }
    for (const char* key : {"source_generation", "source_owner", "desired_owner", "source_diagnostics"}) {
      const YAML::Node value = request[key];
      if (!value || !value.IsScalar() || (std::string(key) != "source_diagnostics" && value.Scalar().empty())) {
        record.unread = std::string("Reframe intent has no ") + key;
        return record;
      }
    }
    for (const char* key : {"source_solver", "source_view", "source_backend_generation", "desired_view"}) {
      const YAML::Node value = request[key];
      if (!value || !value.IsMap()) {
        record.unread = std::string("Reframe intent has invalid ") + key;
        return record;
      }
    }
    const YAML::Node images = request["source_image_sha256"];
    if (!images || !images.IsSequence() || images.size() != 2) {
      record.unread = "Reframe intent must identify both representative PNGs";
      return record;
    }
    for (const auto& image : images) {
      if (!image.IsScalar() || !IsSha256(image.Scalar())) {
        record.unread = "Invalid representative PNG hash in reframe intent";
        return record;
      }
    }
    record.desired_owner = request["desired_owner"].Scalar();
    record.source_owner = request["source_owner"].Scalar();
  } catch (const YAML::Exception&) {
    record.unread = kInvalid;
  }
  return record;
}

std::string OwnerAViewEditIsPlayedUnder(
    const std::optional<std::string>& line_owner,
    const std::string& saved_status,
    const std::string& saved_owner) {
  if (line_owner && !line_owner->empty())
    return *line_owner;
  if (saved_status == "pending" && !saved_owner.empty())
    return saved_owner;
  return {};
}

std::optional<std::string> SavedViewEditNotPlayed(
    const YAML::Node& saved,
    const ViewEditLine& line,
    const std::string& name) {
  const ViewEditRecord record = ReadViewEditRecord(saved);
  if (!record.present)
    return std::nullopt;
  const std::string head = "calibrating a game whose view edit is pending: " + name +
      " saves a request to frame its alignment again (hstream_ui.stitching_calibration.reframe), and ";
  if (line.forced)
    return head +
        "a forced line cancels the request first and makes the alignment again (--force-reconfigure); "
        "no launch of the one application has made a calibration of such a game";
  if (line.another_reference)
    return head +
        "the line's reference is another time than the game's (--stitch-frame-time), which asks for "
        "another calibration of the game than the request's";
  if (line.names_the_width)
    return head +
        "the launch's options or overlay name the canvas width (stitching.max_output_width), for "
        "which the configurator would stage the request again: a saved request is played as it was "
        "saved";
  if (!record.unread.empty())
    return head + "the request does not read: " + record.unread;
  try {
    // The saved state has to be pending under the request's owner, as the library's validation asks first.
    if (const auto pending = hm::stitching::validate_pending_stitching_invalidation(saved, record.desired_owner);
        !pending.ok())
      return head + "the saved calibration is not pending under the request's owner: " + std::string(pending.message());
  } catch (const std::exception& error) {
    return head + "the saved calibration's state does not read: " + error.what();
  }
  const YAML::Node state = SavedState(saved);
  if (const std::string stage = Text(state, "stale_from"); !stage.empty() && stage != "canvas")
    return head + "the saved calibration is pending from the stage " + stage +
        ": An input/features invalidation cannot reuse a saved alignment";
  // Whose the launch is: the line's owner, or the pending state's own where the line names none.
  if (OwnerAViewEditIsPlayedUnder(line.owner, Text(state, "status"), Text(state, "invalidation_id")) !=
      record.desired_owner)
    return head + "The pending view edit belongs to a different calibration owner" +
        (line.owner && !line.owner->empty() ? " (the line names another: --clean-expected-invalidation-id)"
                                            : " (the saved state's owner is another)");
  return std::nullopt;
}

ViewEditSettings ReadViewEditSettings(const YAML::Node& document, const YAML::Node& saved) {
  ViewEditSettings settings;
  try {
    // Each with the library's reader for it; the optimizer's switch is a boolean of the resolved settings,
    // which the baseline gives.
    const auto backend =
        hm::stitching::ParseMappingBackend(hm::get_node_value(document, "stitching.mapping_backend", std::string()));
    const auto framing = hm::stitching::read_stitch_projection_framing(document);
    const auto renderer = hm::stitching::read_canvas_renderer(document);
    const auto optimizer = get_node(document, "stitching.run_autooptimizer");
    if (backend.ok() && framing.ok() && renderer.ok() && optimizer && optimizer->IsDefined() && optimizer->IsScalar()) {
      settings.autooptimizer = optimizer->as<bool>();
      settings.nona = *backend == hm::stitching::MappingBackend::kNona;
      settings.auto_canvas = framing->auto_canvas;
      settings.content_crop = framing->auto_crop;
      settings.in_process = *renderer == hm::stitching::CanvasRenderer::kNative;
      settings.read = true;
    }
  } catch (const std::exception&) {
    // Settings that do not read are the reframe's own to refuse.
  }
  try {
    // As the library reads it where a reframe begins: a boolean, and none where it is no boolean.
    const YAML::Node review = SavedState(saved)["review_pending"];
    settings.review_pending = review.IsDefined() && review.IsScalar() && review.as<bool>(false);
  } catch (const YAML::Exception&) {
  }
  return settings;
}

std::optional<std::string> ViewEditNotFramed(const ViewEditSettings& settings) {
  if (!settings.read)
    return std::nullopt;
  if (!settings.nona || !settings.autooptimizer)
    return "Reframing requires an optimized NONA alignment; explicitly recalibrate to change the solver";
  if (!settings.auto_canvas && !settings.review_pending)
    return "Reframing this saved alignment requires projection_framing.auto_canvas=true";
  return std::nullopt;
}

std::optional<std::string> ViewEditToolMissing(const ViewEditSettings& settings) {
  static constexpr char kRefused[] = "framing a saved alignment again without Hugin's tools: ";
  const auto missing = [](const char* variable, const char* tool) -> std::optional<std::string> {
    const auto found = hm::stitching::HuginProject::ResolveExecutable(variable, tool);
    if (found.ok())
      return std::nullopt;
    return kRefused + std::string(found.status().message());
  };
  try {
    if (const auto none = missing("HM_PANO_MODIFY", "pano_modify"))
      return none;
    // Settings that do not read name no renderer: the reframe refuses them before it renders.
    if (!settings.read)
      return std::nullopt;
    if (settings.in_process && !settings.content_crop)
      return missing("HM_PANO_TRAFO", "pano_trafo");
    for (const auto& [variable, tool] : {std::pair{"HM_NONA", "nona"}, std::pair{"HM_ENBLEND", "enblend"}})
      if (const auto none = missing(variable, tool))
        return none;
  } catch (const std::filesystem::filesystem_error& error) {
    return kRefused + std::string("a tool cannot be looked for: ") + error.what();
  }
  return std::nullopt;
}

std::optional<std::string> CompleteCalibrationIsNoSource(const YAML::Node& saved) {
  try {
    const YAML::Node state = SavedState(saved);
    if (const std::string status = Text(state, "status"); status != "complete")
      return "the saved calibration is not complete (status " + (status.empty() ? std::string("none") : status) + ")";
    if (Text(state, "invalidation_id").empty())
      return "The completed calibration has no current generation owner";
    const YAML::Node claim = state["backend_generation"];
    if (!claim.IsDefined() || !claim.IsMap() || Text(claim, "invalidation_id").empty())
      return "The completed calibration has no original backend generation owner";
  } catch (const YAML::Exception&) {
    return "the saved calibration's state does not read (hstream_ui.stitching_calibration)";
  }
  return std::nullopt;
}

std::optional<std::string> SavedViewEditNotOpened(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    bool another_reference,
    bool names_the_width) {
  if (!hm::stitching::HasStitchingReframeIntent(launch.saved))
    return std::nullopt;
  const std::string name = launch.game.filename().string();
  ViewEditLine asked;
  asked.owner = line.owner;
  asked.forced = line.forced;
  asked.another_reference = another_reference;
  asked.names_the_width = names_the_width;
  if (auto refused = SavedViewEditNotPlayed(launch.saved, asked, name))
    return refused;
  const ViewEditSettings settings = ReadViewEditSettings(launch.Restored().values, launch.saved);
  if (const auto unframed = ViewEditNotFramed(settings))
    return "calibrating a game whose view edit is pending: " + name +
        " saves a request the stitching library would not carry out under the launch's settings: " + *unframed;
  return ViewEditToolMissing(settings);
}

} // namespace hm::application::amd
