// What the AMD start-up reads of a view edit, before the application claims its game (ViewEditLaunch.h): the
// saved request as far as it reads, whose it is, what a reframe asks of the launch's settings and which of
// Hugin's tools it runs. Nothing here writes anything, takes a lock or opens a still: the whole validation
// of a request is the stitching library's, under the game's two locks, once the configurator holds the game.
// docs/gpu-backend-one-application-plan.md, unit 30g.
#include "src/apps/hstream-cli/amd_sides/ViewEditLaunch.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <exception>
#include <filesystem>
#include <sstream>
#include <utility>
#include <vector>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/utils.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ControlPointMatcher.h"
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

// A positive whole number of the saved state, as the library reads the solve's two numbers.
bool PositiveNumber(const YAML::Node& state, const char* key) {
  const std::string text = Text(state, key);
  size_t value = 0;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value);
  return !text.empty() && parsed.ec == std::errc() && parsed.ptr == text.data() + text.size() && value > 0;
}

// The choices of a calibration as one document gives them, each with the library's reader for it.
struct Choices {
  bool read = false;
  std::string matcher, mapping, selection, resolution, provider, projection;
  bool optimizer = false;
  hm::stitching::ControlPointFiltering filtering;
  std::vector<double> parameters;
  hm::stitching::StitchProjectionFraming framing;
};

// `saved` is the game's own file where the document is the layers below the line: the configurator reads
// the control points' selection of those layers from the saved calibration (its claim, where the settings
// name none), and the launch's from the launch's settings.
Choices ReadChoices(const YAML::Node& document, const YAML::Node* saved) {
  Choices choices;
  try {
    const auto matcher = hm::stitching::ParseControlPointMatcher(
        hm::get_node_value(document, "stitching.control_point_matcher", std::string()));
    const auto mapping =
        hm::stitching::ParseMappingBackend(hm::get_node_value(document, "stitching.mapping_backend", std::string()));
    const auto projection =
        hm::stitching::ParseStitchProjection(hm::get_node_value(document, "stitching.projection", std::string()));
    const auto optimizer = get_node(document, "stitching.run_autooptimizer");
    const auto selection = saved ? hm::stitching::read_saved_control_point_selection(*saved)
                                 : hm::stitching::read_control_point_selection(document);
    const auto resolution = hm::stitching::read_control_point_resolution(document);
    const auto filtering = hm::stitching::read_control_point_filtering(document);
    const auto provider = hm::stitching::read_control_point_execution_provider(document);
    const auto framing = hm::stitching::read_stitch_projection_framing(document);
    if (!matcher.ok() || !mapping.ok() || !projection.ok() || !optimizer || !optimizer->IsDefined() ||
        !optimizer->IsScalar() || !selection.ok() || !resolution.ok() || !filtering.ok() || !provider.ok() ||
        !framing.ok())
      return choices;
    const auto parameters = hm::stitching::read_stitch_projection_parameters(document, *projection);
    if (!parameters.ok())
      return choices;
    choices.matcher = hm::stitching::ControlPointMatcherName(*matcher);
    choices.mapping = hm::stitching::MappingBackendName(*mapping);
    choices.projection = hm::stitching::StitchProjectionName(*projection);
    choices.optimizer = optimizer->as<bool>();
    choices.selection = hm::stitching::ControlPointSelectionName(*selection);
    choices.resolution = hm::stitching::ControlPointResolutionName(*resolution);
    choices.filtering = *filtering;
    choices.provider = hm::onnx::ExecutionProviderName(*provider);
    choices.parameters = *parameters;
    choices.framing = *framing;
    choices.read = true;
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
  }
  return choices;
}

std::string Shown(const hm::stitching::ControlPointFiltering& filtering) {
  return std::string("{epipolar-ransac=") + (filtering.epipolar_ransac ? "true" : "false") +
      ", homography-consistency=" + (filtering.homography_consistency ? "true" : "false") + "}";
}

std::string Shown(const std::vector<double>& numbers) {
  std::ostringstream text;
  text << '[';
  for (size_t index = 0; index < numbers.size(); ++index)
    text << (index ? ", " : "") << numbers[index];
  text << ']';
  return text.str();
}

std::string Shown(const hm::stitching::StitchProjectionFraming& framing) {
  std::ostringstream text;
  text << "{auto-fov=" << (framing.auto_fov ? "true" : "false") << ", fov=" << framing.horizontal_fov
       << ", auto-canvas=" << (framing.auto_canvas ? "true" : "false")
       << ", auto-crop=" << (framing.auto_crop ? "true" : "false")
       << ", rotation=" << Shown(std::vector<double>(framing.rotation_degrees.begin(), framing.rotation_degrees.end()))
       << ", crop=" << Shown(std::vector<double>(framing.crop.begin(), framing.crop.end())) << '}';
  return text.str();
}

std::string Differs(const char* choice, const std::string& launch, const std::string& layers) {
  return std::string(choice) + ": the launch's " + launch + ", the layers' " + layers;
}

// A width limit as a whole number: nought where the node is not there or null, which is no limit; nothing
// where it is no whole number that is not negative.
std::optional<unsigned long long> WholeNumber(const YAML::Node& node) {
  if (!node.IsDefined() || node.IsNull())
    return 0;
  if (!node.IsScalar())
    return std::nullopt;
  const std::string text = node.Scalar();
  if (text.empty() || !std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c); }))
    return std::nullopt;
  try {
    return std::stoull(text);
  } catch (const std::exception&) {
    return std::nullopt;
  }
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
    record.desired_width = WholeNumber(request["desired_view"]["max_output_width"]);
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
  // A forced line cancels the request first and makes the alignment again whole: nothing of the request is
  // played, so nothing is asked of it; the launch is a forced solve's.
  if (line.forced)
    return std::nullopt;
  if (line.another_reference)
    return head +
        "the line's reference is another time than the game's (--stitch-frame-time), which asks for "
        "another calibration of the game than the request's";
  if (!record.unread.empty())
    return head + "the request does not read: " + record.unread;
  // A line that names the width the request asks for is the request's own line: the configurator keeps the
  // request. Another width binds it again.
  if ((line.width || line.width_unread) &&
      (line.width_unread || !record.desired_width || *line.width != *record.desired_width))
    return head +
        "the launch's options or overlay name another canvas width than the request's "
        "(stitching.max_output_width" +
        (line.width ? ": " + std::to_string(*line.width) : std::string()) +
        (record.desired_width ? ", the request's " + std::to_string(*record.desired_width) : std::string()) +
        "), for which the configurator would stage the request again: a saved request is played as it was saved";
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

ViewEditSettings ReadViewEditSettings(const YAML::Node& document) {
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
  return settings;
}

std::optional<std::string> ViewEditNotFramed(const ViewEditSettings& settings) {
  if (!settings.read)
    return std::nullopt;
  if (!settings.nona || !settings.autooptimizer)
    return "Reframing requires an optimized NONA alignment; explicitly recalibrate to change the solver";
  if (!settings.auto_canvas)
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
    if (!PositiveNumber(state, "control_points") || !PositiveNumber(state, "frame_count"))
      return "Reframe requires the saved positive control-point budget and frame count";
  } catch (const YAML::Exception&) {
    return "the saved calibration's state does not read (hstream_ui.stitching_calibration)";
  }
  return std::nullopt;
}

LaunchAgainstItsLayers CompareLaunchWithItsLayers(const ProgramLaunch& launch) {
  LaunchAgainstItsLayers compared;
  try {
    const Choices asked = ReadChoices(launch.Restored().values, nullptr);
    const Choices own = ReadChoices(launch.BelowTheLine().values, &launch.saved);
    const auto width = hm::program::ResolveCalibrationMaxWidth(launch.configuration);
    const auto own_width = hm::program::ResolveCalibrationMaxWidth(launch.BelowTheLine());
    if (!asked.read || !own.read || !width.ok() || !own_width.ok())
      return compared;
    compared.read = true;
    compared.width = *width;
    compared.own_width = *own_width;
    // The limits the saved maps' record names, compared as the library compares them where the view is the
    // layers' own (StitchingReframe.cpp, the published limits): number by number. Read without a lock, as
    // everything the start-up reads.
    const auto record =
        hm::stitching::HuginProject::ReadCanvasProvenanceAtDirectory(hm::game_storage::StateDirectory(launch.game));
    if (record.ok() && record->has_value())
      compared.other_limits = (**record).max_output_width != static_cast<size_t>(*width) ||
          (**record).max_canvas_dimension != hm::stitching::live_stitch_max_canvas_dimension().value_or(0);
    const auto word = [](bool on) { return std::string(on ? "on" : "off"); };
    if (asked.matcher != own.matcher)
      compared.other_solve = Differs("the matcher", asked.matcher, own.matcher);
    else if (asked.mapping != own.mapping)
      compared.other_solve = Differs("the mapping", asked.mapping, own.mapping);
    else if (asked.optimizer != own.optimizer)
      compared.other_solve = Differs("the optimizer's switch", word(asked.optimizer), word(own.optimizer));
    else if (asked.selection != own.selection)
      compared.other_solve = Differs("the control points' selection", asked.selection, own.selection);
    else if (asked.resolution != own.resolution)
      compared.other_solve = Differs("the control points' resolution", asked.resolution, own.resolution);
    else if (asked.filtering != own.filtering)
      compared.other_solve = Differs("the control points' filtering", Shown(asked.filtering), Shown(own.filtering));
    else if (asked.provider != own.provider)
      compared.other_solve = Differs("the control points' provider", asked.provider, own.provider);
    if (asked.projection != own.projection)
      compared.other_view = Differs("the projection", asked.projection, own.projection);
    else if (asked.parameters != own.parameters)
      compared.other_view = Differs("the projection's parameters", Shown(asked.parameters), Shown(own.parameters));
    else if (asked.framing != own.framing)
      compared.other_view = Differs("the projection's framing", Shown(asked.framing), Shown(own.framing));
  } catch (const std::exception&) {
    // Settings that do not read are another question's to refuse.
    compared = LaunchAgainstItsLayers();
  }
  return compared;
}

ViewOfALaunch ViewTheConfiguratorMakes(const LaunchAgainstItsLayers& compared, bool other_canvas) {
  if (compared.other_solve)
    return other_canvas ? ViewOfALaunch::kSolvedAgain : ViewOfALaunch::kOtherSolveSameMaps;
  if (compared.other_view || compared.width != compared.own_width || compared.other_limits)
    return ViewOfALaunch::kFramedAgain;
  return ViewOfALaunch::kPlayed;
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
  if (names_the_width) {
    try {
      if (const auto named = get_node(launch.configuration.values, "stitching.max_output_width"))
        asked.width = WholeNumber(*named);
    } catch (const std::exception&) {
    }
    asked.width_unread = !asked.width;
  }
  if (auto refused = SavedViewEditNotPlayed(launch.saved, asked, name))
    return refused;
  // A forced line plays no request: a solve's own settings and tools are another question's.
  if (line.forced)
    return std::nullopt;
  const ViewEditSettings settings = ReadViewEditSettings(launch.Restored().values);
  if (const auto unframed = ViewEditNotFramed(settings))
    return "calibrating a game whose view edit is pending: " + name +
        " saves a request the stitching library would not carry out under the launch's settings: " + *unframed;
  return ViewEditToolMissing(settings);
}

} // namespace hm::application::amd
