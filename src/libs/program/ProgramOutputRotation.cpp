#include "hstream/src/libs/program/ProgramOutputRotation.h"

#include <charconv>
#include <cmath>
#include <limits>
#include <locale>
#include <sstream>
#include <string_view>

#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/LiveStitchingGeneration.h"
#include "hstream/src/libs/stitching/StitchingReframe.h"

namespace hm::program {
namespace {
constexpr const char* kRecord = "stitching.generated_field_mask_post_stitch_rotate_degrees";
constexpr const char* kState = "hstream_ui.stitching_calibration.status";
constexpr const char* kOwner = "hstream_ui.stitching_calibration.invalidation_id";
// The NVIDIA launcher's tolerance for two angles being one.
constexpr double kSameAngle = 1e-6;

// A saved angle, or nothing where the key is absent, null or no finite number.
std::optional<double> Angle(const YAML::Node& saved_game, const char* path) {
  const auto node = get_node(saved_game, path);
  if (!node || !node->IsScalar())
    return std::nullopt;
  double angle = 0;
  if (!absl::SimpleAtod(node->Scalar(), &angle) || !std::isfinite(angle))
    return std::nullopt;
  return angle;
}

// A saved scalar's text, or nothing where the key is absent or no scalar.
std::string Text(const YAML::Node& saved_game, const char* path) {
  const auto node = get_node(saved_game, path);
  return node && node->IsScalar() ? node->Scalar() : std::string();
}

// The shortest text that reads back as this angle, so that two angles that differ never print alike.
std::string Degrees(double angle) {
  char text[32];
  const auto end = std::to_chars(text, text + sizeof(text), angle);
  return std::string(text, end.ptr);
}
} // namespace

std::optional<double> SavedOutputRotation(const YAML::Node& saved_game) {
  const auto node = get_node(saved_game, "rink.stitched_output_generation");
  if (!node || !node->IsScalar())
    return std::nullopt;
  // `stitched_output_generation_id` writes a header, the Hugin generation by
  // its length, and the rotation on a line of its own. The Hugin generation is
  // stepped over by that length, never searched: its text is not ours.
  const std::string& id = node->Scalar();
  constexpr std::string_view header = "hstream-stitched-output-v1\nhugin-bytes:";
  constexpr std::string_view field = "post-stitch-rotate-degrees:";
  if (id.compare(0, header.size(), header) != 0)
    return std::nullopt;
  size_t at = header.size(), length = 0;
  const size_t digits = at;
  for (; at < id.size() && id[at] >= '0' && id[at] <= '9'; ++at) {
    const size_t digit = static_cast<size_t>(id[at] - '0');
    if (length > (std::numeric_limits<size_t>::max() - digit) / 10)
      return std::nullopt;
    length = length * 10 + digit;
  }
  if (at == digits || at >= id.size() || id[at] != '\n' || length > id.size() - (at + 1))
    return std::nullopt;
  at += 1 + length;
  if (id.compare(at, field.size(), field) != 0)
    return std::nullopt;
  at += field.size();
  const auto end = id.find('\n', at);
  double rotation = 0;
  if (end == std::string::npos || end == at || !absl::SimpleAtod(id.substr(at, end - at), &rotation) ||
      !std::isfinite(rotation))
    return std::nullopt;
  return rotation;
}

bool SavedOutputIsOfAnotherRotation(const YAML::Node& saved_game, double rotation) {
  const auto saved = SavedOutputRotation(saved_game);
  return saved && *saved != rotation;
}

absl::Status ValidateMaskOfAnotherRotation(const YAML::Node& saved_game, double rotation) {
  const auto saved = SavedOutputRotation(saved_game);
  if (!saved || *saved == rotation)
    return absl::OkStatus();
  // The mask that would be made must be one NVIDIA can play too.
  if (const auto nameable = ValidateMaskRotation(rotation); !nameable.ok())
    return nameable;
  // The calibration resumes a completed calibration it can name, and then
  // makes only the mask. Any other game it would solve again.
  if (Text(saved_game, kState) == "complete" && !Text(saved_game, kOwner).empty())
    return absl::OkStatus();
  return absl::FailedPreconditionError(
      absl::StrCat(
          "This launch's stitched output is rotated by ",
          Degrees(rotation),
          " degrees, and the game's rink mask was saved for one rotated by ",
          Degrees(*saved),
          ". The mask is made again only for a game that records its completed calibration: play this one at ",
          Degrees(*saved),
          " degrees, or calibrate it again with --force-reconfigure (Clean Stitching in the desktop)"));
}

absl::StatusOr<bool> DropOutputOfAnotherRotation(
    const std::filesystem::path& game,
    YAML::Node& saved_game,
    double rotation,
    const std::string& reserved_owner) {
  constexpr const char* kOutput = "rink.stitched_output_generation";
  try {
    if (game.empty() || reserved_owner.empty() || !std::isfinite(rotation))
      return absl::InvalidArgumentError(
          "Dropping a saved output requires its game, the reserved calibration and the launch's angle");
    const auto saved = SavedOutputRotation(saved_game);
    if (!saved || *saved == rotation)
      return false;
    // The mask that would be made must be one NVIDIA can play too.
    const auto nameable = ValidateMaskRotation(rotation);
    if (!nameable.ok())
      return nameable;
    // The launch has reserved this calibration, complete or pending, and its
    // passes replace the output whatever is done here.
    const auto state = Text(saved_game, kState);
    const auto owner = Text(saved_game, kOwner);
    if (owner != reserved_owner || (state != "complete" && state != "pending"))
      return absl::AbortedError("The calibration this launch reserved is no longer the game's");
    // A saved view edit is carried out by the calibration's first pass from
    // the game as the edit found it, and its commit drops the output itself.
    if (stitching::HasStitchingReframeIntent(saved_game))
      return false;
    const auto artifacts = stitching::lock_canvas_constraint_artifacts(game);
    if (!artifacts.ok())
      return artifacts.status();
    const auto lock = stitching::GameConfigTransactionLock::Acquire(game);
    if (!lock.ok())
      return lock.status();
    // The file is what is changed, so a setting saved since the launch read
    // the game is kept. The calibration and the output must be the ones read.
    auto current = YAML::LoadFile(game_storage::StatePath(game, "config.yaml").string());
    if (Text(current, kState) != state || Text(current, kOwner) != owner ||
        Text(current, kOutput) != Text(saved_game, kOutput) ||
        stitching::HasStitchingReframeIntent(current) != stitching::HasStitchingReframeIntent(saved_game))
      return absl::AbortedError(
          "The game's calibration or its saved output changed before the launch could drop the mask of another "
          "rotation");
    // A rotation in progress in a running Play owns the output and its mask.
    const auto live = stitching::live_stitched_output_authorization_is_active(current);
    if (!live.ok())
      return live.status();
    if (*live)
      return absl::AbortedError("A live rotation of this game's stitched output is in progress");
    stitching::invalidate_rotation_dependent_artifacts(current);
    current["hstream_ui"]["stitching_calibration"]["rink_mask_status"] = "pending";
    // The NVIDIA launcher writes the rotation of the mask it is about to make
    // with the edit that drops the old one. Written here, before the pass, a
    // launch stopped at any point leaves either no mask and this record or the
    // mask and its record, never a mask the record does not describe.
    current["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = rotation;
    const std::string contents = YAML::Dump(current) + "\n";
    const auto removed = stitching::publish_game_config_without_rink_masks(game, contents, true);
    if (!removed.ok())
      return removed.status();
    // As the file reads: an edited document can print otherwise than it reads back.
    saved_game.reset(YAML::Load(contents));
    return true;
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot drop the mask of another rotation: ") + error.what());
  }
}

bool MaskRotationRecordIsStale(const YAML::Node& saved_game, double rotation) {
  // `Configurator::invalidate_rotation_dependent_cache_if_needed`. A record,
  // once there, is what the launch is compared with. Without one, a rotated
  // launch always finds its state stale, and an unrotated one does where the
  // game's own setting is a rotation.
  if (const auto recorded = Angle(saved_game, kRecord))
    return std::abs(rotation - *recorded) > kSameAngle;
  if (std::abs(rotation) > kSameAngle)
    return true;
  const auto own = Angle(saved_game, "stitching.post_stitch_rotate_degrees");
  return own && std::abs(*own) > kSameAngle;
}

namespace {
// `deepstream_dsfieldmask.cpp`: the stitcher bin's `gfloat`, written into the private settings by a stream at
// its default precision, which the element reads back as a number.
std::string NvidiaText(double rotation) {
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << static_cast<float>(rotation);
  return text.str();
}
} // namespace

bool NvidiaNamesRotation(double rotation) {
  double named = 0;
  return absl::SimpleAtod(NvidiaText(rotation), &named) && named == rotation;
}

absl::Status ValidateMaskRotation(double rotation) {
  if (NvidiaNamesRotation(rotation))
    return absl::OkStatus();
  return absl::FailedPreconditionError(
      absl::StrCat(
          "A rink mask is not made for a stitched output rotated by ",
          Degrees(rotation),
          " degrees: the NVIDIA application gives its stitcher an angle of six significant digits, ",
          NvidiaText(rotation),
          " for this one, and plays no other with any game. Set the rotation to ",
          NvidiaText(rotation),
          " degrees or another angle of six digits. Stitched playback without an ice mask plays this one"));
}

absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation) {
  try {
    if (game.empty() || owner.empty() || !std::isfinite(rotation))
      return absl::InvalidArgumentError("Recording a mask's rotation requires its game, its calibration and an angle");
    auto status = ValidateMaskRotation(rotation);
    if (!status.ok())
      return status;
    const auto lock = stitching::GameConfigTransactionLock::Acquire(game);
    if (!lock.ok())
      return lock.status();
    const auto path = game_storage::StatePath(game, "config.yaml");
    auto current = YAML::LoadFile(path.string());
    status = stitching::validate_stitching_generation_owner(current, owner);
    if (!status.ok())
      return status;
    // A record ahead of its mask is harmful only beside a mask of another
    // rotation: the NVIDIA launcher would keep that mask at a launch of the
    // record's angle. The one calibration that reaches its first pass in that
    // state is a saved view edit's, and its record is a later call's. A saved
    // output whose name does not read may be of another rotation too: only a
    // game that names none has no mask to stand beside.
    const auto made = SavedOutputRotation(current);
    const auto named = get_node(current, "rink.stitched_output_generation");
    if (made ? *made != rotation : named && !named->IsNull())
      return absl::OkStatus();
    if (!MaskRotationRecordIsStale(current, rotation))
      return absl::OkStatus();
    status = stitching::validate_no_pending_live_stitched_output_authorization_file_locked(path);
    if (!status.ok())
      return status;
    current["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = rotation;
    return stitching::publish_game_config(game, YAML::Dump(current) + "\n");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot record the rink mask's rotation: ") + error.what());
  }
}

absl::StatusOr<bool> ReconcileAbandonedLiveRotation(const std::filesystem::path& game, const YAML::Node& saved_game) {
  if (Text(saved_game, "rink.stitched_output_pending_generation").empty() &&
      Text(saved_game, "rink.stitched_output_pending_authorization_id").empty())
    return false;
  return stitching::reconcile_inactive_live_stitched_output_authorization(game.string());
}

} // namespace hm::program
