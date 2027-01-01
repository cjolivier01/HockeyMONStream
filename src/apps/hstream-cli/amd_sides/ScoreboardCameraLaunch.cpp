// What the AMD start-up reads of the scoreboard's own camera before the game is claimed
// (ScoreboardCameraLaunch.h). docs/gpu-backend-one-application-plan.md, unit 31i.
#include "src/apps/hstream-cli/amd_sides/ScoreboardCameraLaunch.h"

#include <exception>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/scoreboard/CameraConfig.h"
#include "hstream/src/libs/scoreboard/Reading.h"
#include "hstream/src/libs/scoreboard/ScoreboardPlan.h"

namespace hm::application::amd {
namespace {

constexpr char kLaunchers[] = "a Program launch the AMD launcher refuses: ";
constexpr char kApplications[] = "a launch the application refuses once the game is claimed: ";
// The variable of the layout's editor (scoreboard/PausedLayoutFrame.cpp).
constexpr char kLayoutFrameVariable[] = "HSTREAM_SCOREBOARD_LAYOUT_FRAME_DIR";

// The camera's settings of a resolved document; nothing where the document has none.
std::optional<YAML::Node> CameraOf(const hm::config::ProgramConfiguration& configuration) {
  return get_node(configuration.values, "rink.scoreboard.camera");
}

// A length in seconds, to the millisecond.
std::string Seconds(int64_t nanoseconds) {
  const bool negative = nanoseconds < 0;
  const uint64_t magnitude = negative ? uint64_t(0) - uint64_t(nanoseconds) : uint64_t(nanoseconds);
  const uint64_t milliseconds = magnitude / 1000000;
  std::string text = std::to_string(milliseconds / 1000) + ".";
  const std::string fraction = std::to_string(milliseconds % 1000);
  text += std::string(3 - fraction.size(), '0') + fraction + " s";
  return negative ? "-" + text : text;
}

} // namespace

bool HasScoreboardCamera(const hm::config::ProgramConfiguration& configuration) {
  try {
    const auto camera = CameraOf(configuration);
    return camera && (*camera)["enabled"].as<bool>();
  } catch (const std::exception&) {
    return false;
  }
}

std::optional<std::string> LiveCameraNotPlayed(const ProgramLaunch& launch) {
  try {
    const auto camera = CameraOf(launch.configuration);
    if (!camera || !camera->IsMap())
      return std::nullopt;
    const YAML::Node uri = (*camera)["uri"];
    if (!uri.IsDefined() || uri.IsNull())
      return std::nullopt;
  } catch (const std::exception&) {
    // A map that does not read is the camera's reader's to refuse.
    return std::nullopt;
  }
  return std::string(
      "what the one application does not play yet: a live scoreboard camera (rink.scoreboard.camera.uri); the "
      "application's game is a recorded one");
}

absl::StatusOr<ScoreboardCamera> ReadScoreboardCamera(const ProgramLaunch& launch) {
  try {
    const auto camera = CameraOf(launch.configuration);
    if (!camera)
      return absl::InvalidArgumentError("Effective baseline is missing rink.scoreboard.camera.enabled");
    // The reader the AMD launcher asks before it opens its cameras and the cropper when it starts. The
    // device and its render node are the launch's, which is decided behind the claim: nothing read here
    // depends on either.
    const auto resolved = hm::scoreboard::ResolveCameraConfig(
        *camera, launch.game, hm::scoreboard::CameraDecodeBackend::kVa, 0, {});
    if (!resolved.ok())
      return resolved.status();
    if (!*resolved)
      return absl::FailedPreconditionError("The launch has no scoreboard camera in use");
    ScoreboardCamera read;
    for (const auto& chapter : (*resolved)->chapters)
      read.length_ns += chapter.duration_ns;
    // The reader keeps the offset as what the game's time is ahead of the recording's.
    read.start_offset_ns = -(*resolved)->offset_ns;
    return read;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid scoreboard camera configuration: ") + error.what());
  }
}

std::optional<std::string> CropperRefusesTheCamera(const ProgramLaunch& launch) {
  // The document the configurator hands the cropper (Configurator::apply_scoreboard_perspective), written
  // out and read again as the cropper reads it (PlayCropperPriv::ConfigureScoreboardCamera).
  try {
    const YAML::Node& values = launch.Restored().values;
    const auto camera = get_node(values, "rink.scoreboard.camera");
    if (!camera)
      return std::nullopt;
    YAML::Node prepared;
    prepared["camera"] = YAML::Clone(*camera);
    const auto filter = get_node(values, "rink.scoreboard.resize_filter");
    const auto sharpen = get_node(values, "rink.scoreboard.sharpen_amount");
    prepared["resize_filter"] = filter ? *filter : YAML::Node();
    prepared["sharpen_amount"] = sharpen ? *sharpen : YAML::Node();
    prepared["game_directory"] = launch.game.string();
    const YAML::Node value = YAML::Load(YAML::Dump(prepared));
    if (value["resize_filter"].as<std::string>() != "bilinear" || value["sharpen_amount"].as<double>() != 0)
      return std::string("Independent scoreboard requires bilinear sampling without sharpening");
  } catch (const std::exception& error) {
    return std::string("Invalid scoreboard camera configuration: ") + error.what();
  }
  return std::nullopt;
}

bool BoardIsDrawnOrRead(const ProgramLaunch& launch) {
  try {
    const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
    const auto size = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!readings.ok() || !size.ok())
      return true;
    // The launcher's resolver gives no board where the launch neither draws the board itself (the overlay's
    // switch on, and a display that shows the board) nor reads it with a layout: the cropper's own two tests
    // of which picture asks the camera.
    const auto board = hm::program::ResolveProgramScoreboardConfig(
        launch.configuration, size->width, size->height, hm::program::ScoreboardSizes::kSharedCropper, &*readings);
    return !board.ok() || *board;
  } catch (const std::exception&) {
    return true;
  }
}

std::optional<std::string> RecordingEndedBeforeTheStart(
    const ScoreboardCamera& camera,
    uint64_t start_ns,
    CameraAsked asked) {
  if (asked == CameraAsked::kByNothing)
    return std::nullopt;
  // The first picture's time is at or after the start, and the recording is sampled at the game's time
  // plus the offset: at or past the recording's length no frame covers it.
  if (start_ns > uint64_t(INT64_MAX))
    return std::nullopt;
  const int64_t start = int64_t(start_ns);
  if (camera.start_offset_ns > 0 && start > INT64_MAX - camera.start_offset_ns)
    return std::nullopt;
  const int64_t sampled = start + camera.start_offset_ns;
  if (sampled < camera.length_ns)
    return std::nullopt;
  const std::string where = "the scoreboard camera's recording is " + Seconds(camera.length_ns) +
      " long, and the launch starts " + Seconds(sampled) + " into it";
  // A board that is drawn or read: the cropper's picture asks the camera, and the run ends there.
  if (asked == CameraAsked::kByTheBoard)
    return "a launch that would end at its first picture: " + where +
        " (No scoreboard frame covers the requested output time)";
  // The layout's editor alone, of a board neither drawn nor read: the cropper marks the camera failed and
  // plays on without it (PlayCropperPriv::GenerateOutput), which is a reading of its code: no launch has
  // played it.
  return std::string("the picture a paused run keeps for the scoreboard's layout (") + kLayoutFrameVariable +
      ") from a scoreboard camera whose recording has ended: " + where +
      "; the board is neither drawn nor read, so by the cropper's code the camera would be marked failed at the "
      "first picture (No scoreboard frame covers the requested output time) and the run would play on with no "
      "picture for the editor, and no launch of the one application has played that";
}

std::optional<std::string> CameraPlanNotMade(const ProgramLaunch& launch) {
  try {
    const auto camera = CameraOf(launch.configuration);
    if (!camera)
      return std::nullopt;
    const auto readings = hm::scoreboard::ResolveReadingSettings(launch.configuration.values);
    const auto size = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!readings.ok() || !size.ok())
      return std::nullopt;
    // The board's two sizes, its place and its flips as the launcher's resolver gives them for the shared
    // cropper, which scales a camera's size first and drops the fraction after, as the cropper does.
    const auto board = hm::program::ResolveProgramScoreboardConfig(
        launch.configuration, size->width, size->height, hm::program::ScoreboardSizes::kSharedCropper, &*readings);
    if (!board.ok() || !*board || !(*board)->show_real)
      return std::nullopt;
    // The region the cropper's decoder is given: the camera's reader's.
    const auto resolved =
        hm::scoreboard::ResolveCameraConfig(*camera, launch.game, hm::scoreboard::CameraDecodeBackend::kVa, 0, {});
    if (!resolved.ok() || !*resolved)
      return std::nullopt;
    const auto& region = (*resolved)->decoder.region;
    const bool both = readings->display == hm::scoreboard::DisplayMode::kBoth;
    auto plan = hm::scoreboard::MakePlan(
        region.polygon,
        region.width,
        region.height,
        size->width,
        size->height,
        (*board)->requested_width,
        (*board)->requested_height,
        (*board)->position,
        (*board)->flip,
        both);
    if (!plan.ok())
      return std::string(plan.status().message());
    if (both && (*board)->graphic_teams)
      if (const auto fitted = hm::program::FitCombinedScoreboardPlan(
              *plan, (*board)->position, (*board)->scale, *(*board)->graphic_teams);
          !fitted.ok())
        return std::string(fitted.message());
  } catch (const std::exception&) {
    // Settings that do not read are the readers' to refuse, in their words.
  }
  return std::nullopt;
}

std::optional<std::string> ScoreboardCameraNotOpened(const ProgramLaunch& launch, const CameraLine& line) {
  if (!HasScoreboardCamera(launch.configuration))
    return std::nullopt;
  // Behind a view framed again no launch has played a camera: the start-up sees such a launch calibrate too,
  // and this is said first, on every set of sinks.
  if (line.reframes)
    return std::string(
        "a scoreboard from its own camera behind a view framed again (rink.scoreboard.camera.enabled): no launch "
        "of the one application has played a scoreboard's camera behind a view edit");
  // Behind a calibration no launch has played a camera either: the graph that plays behind one is positioned
  // with the camera's clock as a pipeline made again is. Refused by name; under an archive or a preview in
  // the sentence of a calibration under outputs.
  if (line.calibrates && line.outputs)
    return std::string(
        "a scoreboard from its own camera behind a calibration, with an archive or a preview on the launch "
        "(rink.scoreboard.camera.enabled)");
  if (line.calibrates)
    return std::string(
        "a scoreboard from its own camera behind a calibration (rink.scoreboard.camera.enabled): no launch of "
        "the one application has played a scoreboard's camera behind a calibration");
  if (const auto live = LiveCameraNotPlayed(launch))
    return *live;
  const auto camera = ReadScoreboardCamera(launch);
  if (!camera.ok())
    return kLaunchers + std::string(camera.status().message());
  if (const auto refused = CropperRefusesTheCamera(launch))
    return kApplications + *refused;
  if (const auto plan = CameraPlanNotMade(launch))
    return "a launch that would end at its first picture: the scoreboard camera's board cannot be placed in "
           "Program's picture (" +
        *plan + ")";
  // A recording that has ended before the start, wherever something asks the camera for a frame: the board,
  // which is drawn or read, or the layout's editor alone.
  CameraAsked asked = CameraAsked::kByNothing;
  if (BoardIsDrawnOrRead(launch))
    asked = CameraAsked::kByTheBoard;
  else if (line.editor)
    asked = CameraAsked::kByTheEditorAlone;
  else
    return std::nullopt;
  uint64_t start_ns = 0;
  if (line.start_ns) {
    start_ns = *line.start_ns;
  } else {
    const auto output = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!output.ok())
      return kLaunchers + std::string(output.status().message());
    start_ns = output->start_ns;
  }
  return RecordingEndedBeforeTheStart(*camera, start_ns, asked);
}

} // namespace hm::application::amd
