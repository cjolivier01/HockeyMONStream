#include "hstream/src/libs/program/ProgramTelemetryConfig.h"

#include <algorithm>
#include <string_view>

#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/UserConfig.h"

namespace hm::program {
namespace {
// A switch, spelled 0 or 1 as readily as false or true.
absl::StatusOr<bool> Switch(const YAML::Node& value, const char* key) {
  try {
    if (value.IsScalar() && (value.Scalar() == "0" || value.Scalar() == "1"))
      return value.Scalar() == "1";
    return value.as<bool>();
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid boolean config value for ") + key + ": " + error.what());
  }
}
// The play tracker reads its private settings as `key=value` between
// semicolons, from a C string.
absl::Status Plain(const std::string& value, const char* what) {
  if (value.find_first_of(std::string_view(";=\0", 3)) != std::string::npos)
    return absl::InvalidArgumentError(
        std::string("The telemetry ") + what + " cannot contain ';', '=' or a NUL: " + value.c_str());
  return absl::OkStatus();
}
} // namespace

absl::StatusOr<ProgramTelemetryConfig> ResolveProgramTelemetryConfig(
    const config::ProgramConfiguration& config,
    const std::filesystem::path& game,
    const std::string& game_id,
    TelemetryLaunch launch,
    const std::filesystem::path& managed_work) {
  try {
    if (launch == TelemetryLaunch::Desktop) {
      // Play without any selected output has no manifest. An old directory
      // in the game must still yield to the checkbox from this launch.
      if (const auto job = get_node(config.layers.back(), "hstream_ui.job.capture_telemetry")) {
        const auto capture = Switch(*job, "hstream_ui.job.capture_telemetry");
        if (!capture.ok())
          return capture.status();
        if (!*capture)
          return ProgramTelemetryConfig{};
      }
    }
    // Both spellings name one directory. The later entry of the map wins.
    ProgramTelemetryConfig result;
    std::string directory;
    const auto properties = get_node(config.values, "pipeline.ds-playtracker.private-properties");
    if (properties && properties->IsMap())
      for (const auto& entry : *properties) {
        auto key = entry.first.as<std::string>();
        std::replace(key.begin(), key.end(), '_', '-');
        // Only these three are read here. Any other private setting keeps
        // whatever shape it has.
        const bool names_directory = key == "telemetry-db-dir" || key == "telemetry-csv-dir";
        if (!names_directory && key != "telemetry-game-id")
          continue;
        const auto value = entry.second.IsNull() ? std::string() : entry.second.as<std::string>();
        (names_directory ? directory : result.game_id) = value;
      }
    if (launch == TelemetryLaunch::Managed) {
      const auto enabled = get_node(config.values, "telemetry.enabled");
      if (!enabled || enabled->IsNull())
        return absl::InvalidArgumentError("Effective baseline requires telemetry.enabled");
      auto capture = Switch(*enabled, "telemetry.enabled");
      if (!capture.ok())
        return capture.status();
      // The desktop and exported jobs state their choice with this key. One
      // that is there must be a boolean: an empty choice is not consent.
      if (const auto job = get_node(config.values, "hstream_ui.job.capture_telemetry")) {
        capture = Switch(*job, "hstream_ui.job.capture_telemetry");
        if (!capture.ok())
          return capture.status();
      }
      if (!*capture)
        return ProgramTelemetryConfig{};
      if (directory.empty()) {
        if (managed_work.empty()) {
          const auto root = user_config::output_root(config.values);
          if (!root.ok())
            return root.status();
          directory = (*root / game_id).string();
        } else {
          directory = managed_work.string();
        }
      }
      // The filesystem would read a path only up to a NUL, so the directory
      // is checked as it was given and again as it comes back.
      if (const auto status = Plain(directory, "directory"); !status.ok())
        return status;
      const auto confined = game_storage::ConfineWorkDirectory(game, directory);
      if (!confined.ok())
        return confined.status();
      directory = confined->string();
      result.game_id = game_id;
    } else if (directory.empty()) {
      return ProgramTelemetryConfig{};
    }
    if (const auto status = Plain(directory, "directory"); !status.ok())
      return status;
    if (const auto status = Plain(result.game_id, "game name"); !status.ok())
      return status;
    result.directory = directory;
    return result;
  } catch (const YAML::Exception& error) {
    return absl::InvalidArgumentError(std::string("Invalid telemetry configuration: ") + error.what());
  }
}
} // namespace hm::program
