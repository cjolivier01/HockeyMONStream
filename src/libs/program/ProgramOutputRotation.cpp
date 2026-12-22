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
#include "hstream/src/libs/stitching/GameConfig.h"

namespace hm::program {
namespace {
constexpr const char* kRecord = "stitching.generated_field_mask_post_stitch_rotate_degrees";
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

absl::Status ValidateSavedOutputRotation(const YAML::Node& saved_game, double rotation) {
  const auto saved = SavedOutputRotation(saved_game);
  if (!saved || *saved == rotation)
    return absl::OkStatus();
  // The desktop's Save Preset drops the mask when the saved rotation changes. Where the launch's angle is
  // the game's saved setting already, it finds no change, so that way out is not offered.
  const bool own = Angle(saved_game, "stitching.post_stitch_rotate_degrees").value_or(0) == rotation;
  return absl::FailedPreconditionError(
      absl::StrCat(
          "This launch's stitched output is rotated by ",
          Degrees(rotation),
          " degrees, and the game's rink mask was saved for one rotated by ",
          Degrees(*saved),
          ". AMD does not yet make the mask again at such a launch: play it at ",
          Degrees(*saved),
          own ? " degrees, or calibrate the game again with --force-reconfigure (Clean Stitching in the desktop)"
              : " degrees, save the new rotation in the desktop (Save Preset) and play, or calibrate the game "
                "again with --force-reconfigure"));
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

bool NvidiaNamesRotation(double rotation) {
  // `deepstream_dsfieldmask.cpp`: the stitcher bin's `gfloat`, written into the private settings by a stream
  // at its default precision, which the element reads back as a number.
  std::ostringstream text;
  text.imbue(std::locale::classic());
  text << static_cast<float>(rotation);
  double named = 0;
  return absl::SimpleAtod(text.str(), &named) && named == rotation;
}

absl::Status RecordMaskRotation(const std::filesystem::path& game, const std::string& owner, double rotation) {
  try {
    if (game.empty() || owner.empty() || !std::isfinite(rotation))
      return absl::InvalidArgumentError("Recording a mask's rotation requires its game, its calibration and an angle");
    const auto lock = stitching::GameConfigTransactionLock::Acquire(game);
    if (!lock.ok())
      return lock.status();
    const auto path = game_storage::StatePath(game, "config.yaml");
    auto current = YAML::LoadFile(path.string());
    auto status = stitching::validate_stitching_generation_owner(current, owner);
    if (!status.ok())
      return status;
    // The record describes the mask the game now names. A game that names
    // none, or one of another rotation, is left as it is: the record must not
    // run ahead of the mask.
    const auto made = SavedOutputRotation(current);
    if (!made || *made != rotation)
      return absl::OkStatus();
    // Where NVIDIA names this output, its launcher must keep the mask: the record is written if that launcher
    // would find the mask stale. Where it cannot, no record describes this mask. One that says this angle
    // makes that launcher keep a mask it cannot load, and one that says another makes it keep this mask at a
    // launch of that other angle. No NVIDIA launch plays for it: at such an angle NVIDIA makes the mask three
    // times and gives up, with its own game too, and without a record its unrotated launch fails where the
    // game's own setting is unrotated. The header says what each launch does.
    const bool named = NvidiaNamesRotation(rotation);
    if (named ? !MaskRotationRecordIsStale(current, rotation) : !has_node(current, kRecord, true))
      return absl::OkStatus();
    status = stitching::validate_no_pending_live_stitched_output_authorization_file_locked(path);
    if (!status.ok())
      return status;
    if (named)
      current["stitching"]["generated_field_mask_post_stitch_rotate_degrees"] = rotation;
    else
      current["stitching"].remove("generated_field_mask_post_stitch_rotate_degrees");
    return stitching::publish_game_config(game, YAML::Dump(current) + "\n");
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Cannot record the rink mask's rotation: ") + error.what());
  }
}

} // namespace hm::program
