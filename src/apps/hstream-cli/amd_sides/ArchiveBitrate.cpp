// The AMD launcher's own key for an archive's bitrate (ArchiveBitrate.h).
// docs/gpu-backend-one-application-plan.md, unit 31b.
#include "src/apps/hstream-cli/amd_sides/ArchiveBitrate.h"

#include <cstdint>
#include <utility>

#include "hstream/src/libs/program/ProgramArchiveConfig.h"
#include "hstream/src/libs/program/ProgramOutputConfig.h"

namespace hm::application::amd {
namespace {
constexpr char kLaunchersWords[] = "a Program launch the AMD launcher refuses: ";

// What the start-up kept for the launch it opened.
LaunchersBitrates kept;

// The launcher's bitrate for the one archive `sink` of a configuration, by its own resolver.
absl::StatusOr<unsigned> Asked(
    const hm::config::ProgramConfiguration& configuration,
    const std::string& sink,
    const hm::program::ProgramOutputConfig& program,
    const std::filesystem::path& directory) {
  const auto archives = hm::program::ResolveProgramArchives(configuration, {sink}, program, directory, std::nullopt);
  if (!archives.ok())
    return archives.status();
  const auto archive = archives->find(sink);
  if (archive == archives->end())
    return absl::InternalError("The launcher's resolver gave no archive for " + sink);
  return archive->second.output.bitrate_kbps;
}
} // namespace

absl::StatusOr<LaunchersBitrates> AskLaunchersBitrates(
    const ProgramLaunch& launch,
    const std::set<std::string>& sinks) {
  LaunchersBitrates decided;
  const auto named = launch.configuration.ranks.find(kLaunchersBitrateKey);
  if (named == launch.configuration.ranks.end() || named->second <= 0)
    return decided;
  const std::pair<const char*, std::optional<unsigned>*> archives[] = {
      {"ENCODE_FILE", &decided.program}, {"ENCODE_PROGRAM_4K_FILE", &decided.copy}};
  bool any = false;
  for (const auto& archive : archives)
    any = any || sinks.count(archive.first) != 0;
  if (!any)
    return decided;
  try {
    const auto program = hm::program::ResolveProgramOutputConfig(launch.configuration);
    if (!program.ok())
      return program.status();
    // The same launch with another number under the key: where an archive's bitrate follows it, the key
    // decides that bitrate. The number the launch names is read only to take another one.
    hm::config::ProgramConfiguration moved = launch.configuration;
    moved.values.reset(YAML::Clone(launch.configuration.values));
    int64_t names = 0;
    try {
      names = launch.configuration.values["runtime"]["amd"]["output"]["bitrate_kbps"].as<int64_t>();
    } catch (const YAML::Exception&) {
      // A number the resolver cannot read is the resolver's to refuse, where it reads it.
    }
    moved.values["runtime"]["amd"]["output"]["bitrate_kbps"] = names == 1 ? 2 : 1;
    for (const auto& [sink, bitrate] : archives) {
      if (!sinks.count(sink))
        continue;
      const auto as_named = Asked(launch.configuration, sink, *program, launch.game);
      if (!as_named.ok())
        return as_named.status();
      const auto as_moved = Asked(moved, sink, *program, launch.game);
      if (!as_moved.ok())
        return as_moved.status();
      if (*as_named != *as_moved)
        *bitrate = *as_named;
    }
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(std::string("Program startup configuration: ") + error.what());
  }
  return decided;
}

std::optional<std::string> LaunchersBitrateNotWritten(const ProgramLaunch& launch, const std::set<std::string>& sinks) {
  kept = {};
  const auto decided = AskLaunchersBitrates(launch, sinks);
  if (!decided.ok())
    return kLaunchersWords + std::string(decided.status().message());
  kept = *decided;
  return std::nullopt;
}

const LaunchersBitrates& LaunchersBitratesKept() {
  return kept;
}

void KeepLaunchersBitrates(const LaunchersBitrates& decided) {
  kept = decided;
}

absl::StatusOr<unsigned> WriteLaunchersBitrates(
    guint count,
    NvDsSinkSubBinConfig* configs,
    guint index,
    const ArchiveEncoders& encoders) {
  // The number the key decides for a sink: nothing for a sink that is not the source's, and for one whose
  // bitrate the key does not decide.
  const auto decided = [&](const NvDsSinkSubBinConfig& sink) -> std::optional<unsigned> {
    if (!sink.enable || sink.source_id != index || sink.link_to_demux)
      return std::nullopt;
    return sink.type == NV_DS_SINK_ENCODE_FILE           ? kept.program
        : sink.type == NV_DS_SINK_ENCODE_PROGRAM_4K_FILE ? kept.copy
                                                         : std::nullopt;
  };
  // Every number first, so that a refusal leaves each sink as it was parsed. The encoder is the one the
  // archive's settings take for the sink's codec (ArchiveSettings.cpp); one the device has not is theirs to
  // refuse.
  for (guint at = 0; configs && at < count && at < MAX_SINK_BINS; ++at) {
    const auto bitrate = decided(configs[at]);
    if (!bitrate)
      continue;
    const auto& encoder = configs[at].encoder_config.codec == NV_DS_ENCODER_H265 ? encoders.hevc : encoders.h264;
    if (encoder && encoder->maximum_bitrate_kbps && *bitrate > encoder->maximum_bitrate_kbps)
      return absl::InvalidArgumentError(kBitrateTheEncoderRefuses);
  }
  unsigned written = 0;
  for (guint at = 0; configs && at < count && at < MAX_SINK_BINS; ++at) {
    NvDsSinkSubBinConfig& sink = configs[at];
    const auto bitrate = decided(sink);
    if (!bitrate)
      continue;
    // Bits a second, as the sink holds them: whole kilobits, held at the most its number takes.
    const int64_t most = (static_cast<int64_t>(G_MAXINT) / 1000) * 1000;
    const int64_t bits = static_cast<int64_t>(*bitrate) * 1000;
    sink.encoder_config.bitrate = static_cast<gint>(bits < most ? bits : most);
    sink.encoder_config.bitrate_per_pixel_numerator = 0;
    sink.encoder_config.bitrate_per_pixel_denominator = 0;
    ++written;
  }
  return written;
}

} // namespace hm::application::amd
