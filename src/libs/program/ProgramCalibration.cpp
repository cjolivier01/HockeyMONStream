#include "hstream/src/libs/program/ProgramCalibration.h"
#include "hstream/src/libs/common/GameStorage.h"

#include <charconv>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/RewrittenTime.h"
#include "hstream/src/libs/stitching/GameConfig.h"

namespace hm::program {
namespace {
// Calibration identity needs exact decimal comparison. The general playback
// parser uses floating point and can differ by a nanosecond across spellings.
int64_t ReferenceNanoseconds(std::string_view text) {
  const bool negative = !text.empty() && text.front() == '-';
  if (negative)
    text.remove_prefix(1);
  const auto invalid = [] { throw std::invalid_argument("Expected signed [HH:]MM:SS or decimal seconds"); };
  constexpr uint64_t billion = 1000000000;
  constexpr auto maximum = uint64_t(std::numeric_limits<int64_t>::max());
  uint64_t seconds = 0, fraction = 0;
  unsigned components = 0;
  for (;;) {
    if (++components > 3 || text.empty())
      invalid();
    const auto colon = text.find(':');
    auto component = text.substr(0, colon);
    if (colon == std::string_view::npos) {
      const auto dot = component.find('.');
      if (dot != std::string_view::npos) {
        auto digits = component.substr(dot + 1);
        if (digits.empty())
          invalid();
        uint64_t place = billion;
        bool exact = true;
        for (const char digit : digits) {
          if (digit < '0' || digit > '9')
            invalid();
          place /= 10;
          if (!place && digit != '0')
            exact = false; // Do not silently admit a different subnanosecond reference.
          fraction += uint64_t(digit - '0') * place;
        }
        component = component.substr(0, dot);
        if (!exact) {
          // Decimal seconds as a YAML 1.1 writer leaves a claim's HH:MM:SS.mmm,
          // which it read as a number: a whole millisecond with float noise is
          // that millisecond, and nothing else with such digits is a reference.
          const auto milliseconds = components == 1 ? hm::NoisyMilliseconds(component, digits) : std::nullopt;
          if (!milliseconds)
            invalid();
          const int64_t result = *milliseconds * int64_t(billion / 1000);
          if (negative && result == 0)
            invalid();
          return negative ? -result : result;
        }
      }
    }
    uint64_t value = 0;
    const auto parsed = std::from_chars(component.data(), component.data() + component.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr != component.data() + component.size() || value > maximum / billion ||
        seconds > (maximum / billion - value) / 60)
      invalid();
    seconds = seconds * 60 + value;
    if (colon == std::string_view::npos)
      break;
    text.remove_prefix(colon + 1);
  }
  if (seconds > (maximum - fraction) / billion)
    invalid();
  const int64_t result = seconds * billion + fraction;
  if (negative && result == 0)
    invalid();
  return negative ? -result : result;
}
} // namespace

absl::Status ValidateProgramCalibrationSelection(const YAML::Node& saved, const ProgramCalibrationRequest& request) {
  try {
    if (request.reference_time) {
      const auto reference = get_node(saved, "stitching.stitch_frame_time");
      const auto bound = stitching::bound_stitch_frame_time(saved);
      const auto requested = ReferenceNanoseconds(*request.reference_time);
      if ((!reference && !bound) ||
          (reference && (!reference->IsScalar() || ReferenceNanoseconds(reference->as<std::string>()) != requested)) ||
          (bound && ReferenceNanoseconds(*bound) != requested))
        return absl::FailedPreconditionError(
            "AMD playback requires --stitch-frame-time to match the saved calibration reference");
    }
    if (request.invalidation_id) {
      const auto owner = get_node(saved, "hstream_ui.stitching_calibration.invalidation_id");
      const auto state = get_node(saved, "hstream_ui.stitching_calibration.status");
      // The status says whether the calibration is complete. `artifacts_invalidated`
      // beside it records a cleanup. The solver sets it when it commits a solve as
      // complete, and the desktop keeps it when it records that solve's finished rink
      // mask, so it does not say that a complete calibration cannot be played. The
      // artifacts themselves are checked against their generation when they are loaded.
      if (request.invalidation_id->empty() || !owner || !owner->IsScalar() ||
          owner->as<std::string>() != *request.invalidation_id || !state || !state->IsScalar() ||
          state->as<std::string>() != "complete")
        return absl::FailedPreconditionError("AMD playback requires the requested calibration revision to be complete");
    }
    if (request.restart) {
      if (request.restart->camera_fingerprint.empty() || request.restart->hugin_generation.empty() ||
          !request.invalidation_id)
        return absl::FailedPreconditionError("Playback restart requires its calibration owner, cameras and artifacts");
      return stitching::ValidateCalibrationCameraFingerprint(saved, request.restart->camera_fingerprint);
    }
    return absl::OkStatus();
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid saved Program calibration selection: ") + error.what());
  }
}

absl::Status ValidateLockedProgramCalibration(
    const std::filesystem::path& game,
    const ProgramCalibrationRequest& request,
    const stitching::HuginProject::ArtifactLock&,
    const std::string& loaded_generation) {
  if (request.restart && request.restart->hugin_generation != loaded_generation)
    return absl::AbortedError("Stitching maps changed before playback could restart");
  if (!request.reference_time && !request.invalidation_id && !request.restart)
    return absl::OkStatus();
  auto saved = stitching::load_game_config_file(hm::game_storage::StateDirectory(game) / "config.yaml");
  if (!saved.ok())
    return saved.status();
  if (!*saved)
    return absl::FailedPreconditionError("Saved Program calibration disappeared before artifact loading");
  return ValidateProgramCalibrationSelection(**saved, request);
}
} // namespace hm::program
