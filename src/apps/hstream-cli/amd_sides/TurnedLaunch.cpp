// What the AMD start-up reads of a launch's rotation of the stitched output (TurnedLaunch.h).
// docs/gpu-backend-one-application-plan.md, unit 30c.
#include "src/apps/hstream-cli/amd_sides/TurnedLaunch.h"

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <system_error>

#include "hstream/src/apps/apps-common/HmStitcherRotation.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/CalibrationGraphSettings.h"
#include "hstream/src/libs/program/ProgramScoreboardConfig.h"
#include "hstream/src/libs/recording/TelemetryReplay.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace hm::application::amd::turned {
namespace {

// The configurator's note of the rotation its last mask was made for, and its tolerance for two angles
// being one (Configurator::invalidate_rotation_dependent_cache_if_needed).
constexpr char kRecord[] = "stitching.generated_field_mask_post_stitch_rotate_degrees";
constexpr char kOwnRotation[] = "stitching.post_stitch_rotate_degrees";
constexpr double kRotationEpsilon = 1e-6;

// The two keys of an authorization, and the corners it retired.
constexpr char kPendingGeneration[] = "stitched_output_pending_generation";
constexpr char kPendingAuthorization[] = "stitched_output_pending_authorization_id";

bool IsDigit(char character) {
  return character >= '0' && character <= '9';
}

// A saved angle as the configurator's get_optional_double reads it: none where the key is absent or null,
// and a number for anything else, or the read fails.
absl::StatusOr<std::optional<double>> OptionalDouble(const YAML::Node& saved, const char* key) {
  const auto value = get_node(saved, key);
  if (!value || !value->IsDefined() || value->IsNull())
    return std::optional<double>();
  try {
    return std::optional<double>(value->as<double>());
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("The saved ") + key + " is no number: " + error.what());
  }
}

// The rotation of the output a game's saved mask is of, as the configurator's saved_mask_output_rotation
// reads it. None where the game names no output, or one that does not read.
std::optional<double> SavedOutputRotation(const YAML::Node& saved) {
  const auto node = get_node(saved, "rink.stitched_output_generation");
  if (!node || !node->IsScalar())
    return std::nullopt;
  return RotationOfOutput(node->Scalar());
}

std::string Game(const ProgramLaunch& launch) {
  return launch.game.filename().string();
}

} // namespace

std::optional<double> RotationOfOutput(const std::string& name) {
  constexpr std::string_view header = "hstream-stitched-output-v1\nhugin-bytes:";
  if (name.compare(0, header.size(), header) != 0)
    return std::nullopt;
  const char* const end = name.data() + name.size();
  size_t length = 0;
  const auto digits = std::from_chars(name.data() + header.size(), end, length);
  if (digits.ec != std::errc() || digits.ptr == end || *digits.ptr != '\n')
    return std::nullopt;
  const size_t start = static_cast<size_t>(digits.ptr - name.data()) + 1;
  const auto rotation = hm::stitching::stitched_output_generation_rotation(name, name.substr(start, length));
  return rotation.ok() ? std::optional<double>(*rotation) : std::nullopt;
}

std::string Degrees(double angle) {
  char text[32];
  const auto end = std::to_chars(text, text + sizeof(text), angle);
  return std::string(text, end.ptr);
}

std::optional<RotationOption> ReadRotationOption(std::string_view text) {
  constexpr size_t kLongest = 32;
  if (text.empty() || text.size() > kLongest)
    return std::nullopt;
  size_t at = text[0] == '-' ? 1 : 0;
  const size_t whole = at;
  while (at < text.size() && IsDigit(text[at]))
    ++at;
  if (at == whole)
    return std::nullopt;
  if (at < text.size()) {
    if (text[at] != '.')
      return std::nullopt;
    const size_t fraction = ++at;
    while (at < text.size() && IsDigit(text[at]))
      ++at;
    if (at == fraction || at != text.size())
      return std::nullopt;
  }
  // Both tables' reading of the number, and what both then print into the two settings.
  const std::string value(text);
  errno = 0;
  char* end = nullptr;
  const double read = std::strtod(value.c_str(), &end);
  if (end != value.c_str() + value.size() || errno == ERANGE || !std::isfinite(read))
    return std::nullopt;
  RotationOption option;
  option.read = read;
  option.setting = std::to_string(read);
  // The settings' value is that text, read as both programs read a setting's number.
  try {
    option.degrees = YAML::Node(option.setting).as<double>();
  } catch (const std::exception&) {
    return std::nullopt;
  }
  if (option.degrees == 0.0)
    option.degrees = 0.0;
  return option;
}

absl::StatusOr<Angle> AngleOf(const ProgramLaunch& launch) {
  try {
    const auto rotation = hm::program::ResolveCalibrationRotation(launch.configuration);
    if (!rotation.ok())
      return rotation.status();
    Angle angle;
    angle.configured = *rotation;
    angle.given = hm::gst::HmStitcherRotationGiven(*rotation);
    return angle;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}

std::optional<std::string> RotationOptionIsNoNumber(const ProgramLaunch& launch) {
  // The stitcher's own key before the canonical one. Where an option names it, the application's mapping
  // leaves the canonical key as it is, a stitcher's key winning over its canonical one in a layer, and the
  // application's reader converts the stitcher's alone: the first of the two an option names decides.
  for (const char* key : {kRotationOptionSettings[1], kRotationOptionSettings[0]}) {
    if (!launch.option_keys.count(key))
      continue;
    // An option's value is text in the launch's layers as in the application's. The launcher's resolver
    // takes `null` and `~` there for a rotation that is cleared (program/CalibrationGraphSettings.cpp) and
    // refuses any other text that is no number itself; the application's reader converts the text, and says
    // so where it cannot. It converts a copy of the option's node, as its layers are merged, and the
    // conversion's words name where in a document such a copy stands: the text is converted as a copy here.
    try {
      const auto value = hm::get_node(launch.configuration.values, key);
      if (value && value->IsDefined() && value->IsScalar())
        (void)YAML::Clone(YAML::Node(value->Scalar())).as<double>();
    } catch (const YAML::Exception& error) {
      return "Invalid " + std::string(key) + ": " + error.what();
    } catch (const std::exception&) {
      // A document that does not let the key be read is the resolver's to refuse, which AngleOf asks.
    }
    return std::nullopt;
  }
  return std::nullopt;
}

std::optional<std::string> AngleNotNamed(const Angle& angle) {
  if (angle.Named())
    return std::nullopt;
  return "turning the stitched output by an angle of more than six digits: the launch's rotation is " +
      Degrees(angle.configured) + " degrees, and the application's stitcher is given an angle of six significant " +
      "digits, " + Degrees(angle.given) + " for this one, as NVIDIA's is: set the rotation to " + Degrees(angle.given) +
      " degrees or another angle of six digits";
}

absl::StatusOr<Seen> SeeTurn(const ProgramLaunch& launch) {
  Seen seen;
  const auto angle = AngleOf(launch);
  if (!angle.ok())
    return angle.status();
  seen.angle = *angle;
  const double desired = seen.angle.configured;
  try {
    const auto record = OptionalDouble(launch.saved, kRecord);
    if (!record.ok())
      return record.status();
    seen.record = *record;
    // The record's half. A record, once there, is what the launch is compared with. Without one a rotated
    // launch finds the game stale, and an unrotated one does where the game's own setting is a rotation.
    bool drops = std::abs(desired) > kRotationEpsilon;
    if (seen.record) {
      drops = std::abs(desired - *seen.record) > kRotationEpsilon;
    } else if (std::abs(desired) <= kRotationEpsilon) {
      const auto own = OptionalDouble(launch.saved, kOwnRotation);
      if (!own.ok())
        return own.status();
      drops = own->has_value() && std::abs(**own) > kRotationEpsilon;
    }
    seen.saved = SavedOutputRotation(launch.saved);
    if (drops) {
      seen.turn = Turn::kDropsByRecord;
      return seen;
    }
    // The name's half: a saved output of either of the launch's two angles is the launch's, each compared
    // exactly, and a rotation in progress owns its output: an authorization whose process runs. What nobody
    // holds, a pending generation with no authorization among it, the configurator's load has settled by
    // the time its rule asks.
    if (seen.saved && *seen.saved != desired && *seen.saved != seen.angle.given) {
      const auto held = SeeAuthorization(launch);
      if (!held.ok())
        return held.status();
      if (held->state == Authorization::kLive)
        seen.kept_for_a_rotation_in_progress = true;
      else
        seen.turn = Turn::kDropsByName;
    }
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("The saved game's settings do not read: ") + error.what());
  }
  return seen;
}

absl::StatusOr<SeenAuthorization> SeeAuthorization(const ProgramLaunch& launch) {
  SeenAuthorization seen;
  try {
    if (!launch.saved.IsMap())
      return absl::InvalidArgumentError("Game config must be a map");
    const YAML::Node rink = launch.saved["rink"];
    if (!rink.IsDefined() || rink.IsNull())
      return seen;
    if (!rink.IsMap())
      return absl::InvalidArgumentError("Rink config must be a map");
    const YAML::Node generation = rink[kPendingGeneration];
    const YAML::Node authorization = rink[kPendingAuthorization];
    const bool has_generation = generation.IsDefined(), has_authorization = authorization.IsDefined();
    if (!has_generation && !has_authorization)
      return seen;
    if (!has_generation || !generation.IsScalar() || generation.Scalar().empty())
      return absl::InvalidArgumentError("Pending stitched-output generation must be a nonempty scalar");
    seen.key = std::string("rink.") + kPendingGeneration;
    if (has_authorization && (!authorization.IsScalar() || authorization.Scalar().empty()))
      return absl::InvalidArgumentError("Pending stitched-output authorization ID must be a nonempty scalar");
    // A generation without an authorization is nobody's: the settling asks about a process only where the
    // settings name an authorization.
    bool active = false;
    if (has_authorization) {
      const auto live = hm::stitching::live_stitched_output_authorization_is_active(launch.saved);
      if (!live.ok())
        return live.status();
      active = *live;
    }
    seen.state = active ? Authorization::kLive : Authorization::kLeft;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(
        std::string("Unable to reconcile inactive live stitched-output authorization: ") + error.what());
  }
  return seen;
}

std::optional<std::string> RotationInProgress(
    const ProgramLaunch& launch,
    const SeenAuthorization& authorization,
    bool writes) {
  if (authorization.state != Authorization::kLive || !writes)
    return std::nullopt;
  return "a rotation of the stitched output that is in progress: the saved settings of " + Game(launch) + " hold " +
      authorization.key + ", an authorization whose process runs, and this launch would replace the output it is of";
}

absl::StatusOr<std::optional<std::string>> TurnBeforeAReplay(const ProgramLaunch& launch, const Seen& seen) {
  if (!seen.Drops())
    return std::optional<std::string>();
  try {
    const auto replay = hm::recording::ReadReplaySelection(launch.configuration.values);
    if (!replay.ok())
      return replay.status();
    if (replay->mode == hm::recording::ReplayMode::kOff)
      return std::optional<std::string>();
    return std::optional<std::string>(
        "turning the stitched output before a recording's replay: the launch's rotation is " +
        Degrees(seen.angle.configured) + " degrees, the saved output of " + Game(launch) +
        " would be dropped for it, and a recording's " +
        (replay->mode == hm::recording::ReplayMode::kTracks ? "tracks" : "detections") +
        " are of the output the recording was made on");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
}

absl::StatusOr<bool> BoardNeedsCorners(const ProgramLaunch& launch) {
  try {
    // The launch with its corners taken out: the canonical polygon null, and none under the cropper's own
    // keys, in either spelling and in either of its maps. On a copy of the document of its own: an assignment
    // to the copied handle would give the launch's own document the copy's content, and the corners taken
    // out below would be gone from the launch.
    hm::config::ProgramConfiguration retired = launch.configuration;
    retired.values.reset(YAML::Clone(launch.configuration.values));
    retired.values["rink"]["scoreboard"]["perspective_polygon"] = YAML::Node(YAML::NodeType::Null);
    if (YAML::Node cropper = retired.values["pipeline"]["hmplaycropper"]; cropper.IsMap()) {
      for (const char* spelling : {"scoreboard-perspective-polygon", "scoreboard_perspective_polygon"}) {
        cropper.remove(spelling);
        for (const char* bag : {"properties", "private-properties"})
          if (YAML::Node entries = cropper[bag]; entries.IsMap())
            entries.remove(spelling);
      }
    }
    return hm::program::ProgramScoreboardUnselected(retired);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid Program scoreboard configuration: ") + error.what());
  }
}

absl::StatusOr<std::optional<std::string>> TurnRetiresCornersInUse(const ProgramLaunch& launch, const Seen& seen) {
  if (!seen.Drops())
    return std::optional<std::string>();
  const auto needs = BoardNeedsCorners(launch);
  if (!needs.ok())
    return needs.status();
  if (!*needs)
    return std::optional<std::string>();
  return std::optional<std::string>(
      "selecting the scoreboard's corners behind a turn: the launch's rotation is " + Degrees(seen.angle.configured) +
      " degrees, the scoreboard corners of " + Game(launch) +
      " would be retired with the saved output, and the launch draws or reads a scoreboard and would ask for them "
      "again at its first picture");
}

} // namespace hm::application::amd::turned
