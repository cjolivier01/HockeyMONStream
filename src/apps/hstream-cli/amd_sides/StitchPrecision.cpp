// The precision a launch stitches at and what the AMD start-up does with it before the game is claimed
// (StitchPrecision.h): the mode over all the launch's layers, the cameras' own depth for `auto`, the
// stitched archive at eight bits, and the frame a rink mask keeps. Nothing here writes anything. A mask of
// a selected time has its kept frame's manifest read, and `auto` the saved chapters' headers where the
// stitched archive or such a frame depends on them; nothing else opens a file.
// docs/gpu-backend-one-application-plan.md, unit 30k.
#include "src/apps/hstream-cli/amd_sides/StitchPrecision.h"

#include <algorithm>
#include <filesystem>
#include <utility>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/ImuSynchronization.h"
#include "hstream/src/libs/stitching/Synchronization.h"
#include "src/apps/hstream-cli/amd_sides/KeptFrameFormat.h"

namespace hm::application::amd {
namespace {

// The sink of the stitched archive, by the name the line's option takes.
constexpr char kStitchedArchive[] = "ENCODE_STITCHED_FILE";

// The rank of the leaves a launch names itself, by its options and its overlay (hm::config::RecordLeafRanks).
constexpr int kLaunchRank = 3;

// The key the configurator takes the mode from and its value: of the stitcher's key and the controls' key,
// each where it holds a value, the one of the higher rank, and the stitcher's own where the ranks are equal
// (Configurator::configure_source_bit_depth; WindowLine.h, ResolveStitchPrecisionMode). Nothing where
// neither holds one.
std::optional<std::pair<std::string, YAML::Node>> Chosen(const hm::config::ProgramConfiguration& resolved) {
  std::optional<std::pair<std::string, YAML::Node>> chosen;
  int chosen_rank = 0;
  int chosen_priority = 0;
  for (const auto& [path, priority] :
       {std::pair<const char*, int>{kStitchPrecision, 2},
        std::pair<const char*, int>{kStitchPrecisionOfTheControls, 1}}) {
    const auto value = get_node(resolved.values, path);
    if (!value || !value->IsDefined() || value->IsNull())
      continue;
    const auto found = resolved.ranks.find(path);
    const int rank = std::max(0, found == resolved.ranks.end() ? -1 : found->second);
    if (!chosen || rank > chosen_rank || (rank == chosen_rank && priority > chosen_priority)) {
      chosen = std::pair<std::string, YAML::Node>{path, *value};
      chosen_rank = rank;
      chosen_priority = priority;
    }
  }
  return chosen;
}

// The mode, with the key it was taken from and the key's value, and the precision where the mode forces
// one. No file is read. An error where the chosen key's value names no mode.
absl::StatusOr<LaunchPrecision> ModeOfTheLaunch(const hm::config::ProgramConfiguration& resolved) {
  LaunchPrecision precision;
  if (const auto chosen = Chosen(resolved)) {
    precision.key = chosen->first;
    if (!chosen->second.IsScalar())
      return absl::InvalidArgumentError(precision.key + " must be auto or a boolean");
    precision.value = chosen->second.Scalar();
    const auto mode = ReadStitchPrecisionMode(chosen->second);
    if (!mode)
      return absl::InvalidArgumentError(precision.key + " must be auto, true, false, 1, or 0");
    precision.mode = *mode;
  }
  if (precision.mode != StitchPrecisionMode::kAuto)
    precision.ten_bits = precision.mode == StitchPrecisionMode::kOn;
  return precision;
}

// The cameras' own precision, for `auto`: ten bits where every saved chapter's header says ten or more.
void ReadTheCameras(const ProgramLaunch& launch, LaunchPrecision* precision) {
  const std::string game = launch.game.filename().string();
  const auto cameras = hm::program::HasSavedProgramCalibrationSources(launch.saved);
  if (!cameras.ok() || !*cameras) {
    precision->unknown = game + " saves no cameras to read it from";
    return;
  }
  for (const char* side : {"left", "right"}) {
    const auto playlist = get_node(launch.saved, std::string("game.videos.") + side);
    if (!playlist || !playlist->IsSequence())
      continue;
    for (const auto& chapter : *playlist) {
      const std::filesystem::path file = launch.game / chapter.Scalar();
      const auto format = hm::stitching::ReadCameraTrackFormat(file.string());
      if (!format.ok() || format->bit_depth <= 0) {
        precision->unknown = "the header of " + file.filename().string() + " does not give it";
        return;
      }
      precision->least_depth =
          precision->chapters == 0 ? format->bit_depth : std::min(precision->least_depth, format->bit_depth);
      ++precision->chapters;
    }
  }
  if (precision->chapters == 0) {
    precision->unknown = game + " saves no chapter to read it from";
    return;
  }
  precision->ten_bits = precision->least_depth >= 10;
}

// The name of the frame the saved game's rink mask keeps, where the launch's mask is of a selected time and
// the game names one.
std::optional<std::string> KeptFrameOf(const ProgramLaunch& launch) {
  const auto time = hm::stitching::read_rink_mask_frame_time(launch.Restored().values);
  if (!time.ok() || *time == "auto")
    return std::nullopt;
  const auto frame = get_node(launch.saved, "rink.mask_frame");
  if (!frame || !frame->IsMap() || !(*frame)["input_id"].IsDefined() || !(*frame)["input_id"].IsScalar())
    return std::nullopt;
  return (*frame)["input_id"].Scalar();
}

const char* Bits(bool ten) {
  return ten ? "ten bits" : "eight bits";
}

} // namespace

absl::StatusOr<LaunchPrecision> PrecisionOfTheLaunch(const ProgramLaunch& launch) {
  auto precision = ModeOfTheLaunch(launch.Restored());
  if (precision.ok() && precision->mode == StitchPrecisionMode::kAuto)
    ReadTheCameras(launch, &*precision);
  return precision;
}

std::optional<std::string> PrecisionNotPlayed(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    SeenCalibration* seen) {
  // One switch (StitchPrecision.h): the stitcher's precision under a name the configurator does not decide
  // by would set the stitcher, and what the sources' side reads of it, apart from the precision the
  // configurator decides everything else by. A launch's own options and overlay are its tables' to refuse.
  for (const char* other : kOtherNamesOfTheStitchPrecision) {
    const hm::config::ProgramConfiguration& resolved = launch.Restored();
    const auto rank = resolved.ranks.find(other);
    if (rank != resolved.ranks.end() && rank->second >= kLaunchRank)
      continue;
    if (const auto named = get_node(resolved.values, other); named && named->IsDefined())
      return std::string("a stitch precision under another name than the configurator's: the launch's settings name ") +
          other + ", which the stitcher or its bin reads as the stitcher's precision, and the configurator decides " +
          "the precision by " + kStitchPrecision + " alone";
  }
  // A benchmark's graph is shaped by a function of its own, plays a saved calibration and makes no mask.
  if (line.benchmark)
    return std::nullopt;
  // The mode, which reads no file. A value that names no mode ends the launch in the configurator, before
  // any mask is made; on a line that names it itself the window's rule says so before the claim
  // (WindowLine.h).
  auto precision = ModeOfTheLaunch(launch.Restored());
  if (!precision.ok())
    return std::nullopt;
  // What depends on the precision: the stitched archive, and the frame a rink mask keeps. The frame is asked
  // for where the line makes a mask of a selected time, the game names the frame it kept, and nothing shows
  // yet that the launch makes its alignment or its mask (a launch that does makes the mask whatever is
  // kept). Where the launch's own word gives the precision another mode than the launch has without it, the
  // window's rule holds the word to the kept frame and refuses the launch by name (WindowLine.h): it is not
  // seen here. A kept frame that does not read has no precision to see: the start-up holds it by its files
  // (CalibrationLaunch.h), and the configurator's load finds it once the game is claimed, as before.
  const bool archive = line.sinks.count(kStitchedArchive) != 0;
  std::optional<std::string> kept;
  if (seen && !seen->solves && !seen->masks && line.MakesMask() && !LaunchMovesTheStitchPrecision(launch))
    if (const auto name = KeptFrameOf(launch))
      if (auto format = KeptFrameFormat(launch.game, *name); format.ok())
        kept = std::move(*format);
  if (!archive && !kept)
    return std::nullopt;
  // `auto` is the cameras' own precision: the saved chapters' headers.
  const bool automatic = precision->mode == StitchPrecisionMode::kAuto;
  if (automatic)
    ReadTheCameras(launch, &*precision);
  // How the launch comes to its precision, for the words.
  const std::string named = precision->key.empty() ? std::string() : precision->key + "=" + precision->value;
  // An eight-bit stitch with the stitched archive: the sinks' side would refuse the first panorama, once
  // the game is claimed. Where the cameras' depth is not known here it still does.
  if (archive && precision->ten_bits && !*precision->ten_bits)
    return "a stitched archive from a panorama that is not the stitcher's ten-bit one (" +
        (!automatic          ? named + " stitches at eight bits"
             : named.empty() ? std::string("no setting names the stitch precision, and the cameras are eight bits")
                             : named + " stitches at the cameras' eight bits") +
        ")";
  if (!kept)
    return std::nullopt;
  const std::string game = launch.game.filename().string();
  const bool kept_at_ten = *kept == kKeptAtTenBits;
  if (!precision->ten_bits)
    return "making the rink mask again at another precision: " +
        (named.empty() ? std::string("no setting names the stitch precision, which is then the cameras' own")
                       : named + " takes the cameras' own precision") +
        ", and " + precision->unknown +
        ": the application asks a decoder once the game is claimed, and the rink "
        "mask of " +
        game + " keeps the frame it was made from at " + Bits(kept_at_ten) + " (" + *kept + ")";
  if (*precision->ten_bits == kept_at_ten)
    return std::nullopt;
  // The configurator makes the mask again for the launch's precision, in passes of their own (the mask is
  // of a selected time), and the pass replaces the kept frame and the mask's files.
  seen->masks = true;
  seen->in_its_own_graph = false;
  seen->why = "the saved rink mask keeps its frame at " + std::string(Bits(kept_at_ten)) + " (" + *kept +
      ") and the launch stitches at " + Bits(*precision->ten_bits) + " (" +
      (!automatic          ? named
           : named.empty() ? std::string("the cameras' own precision")
                           : named + ", the cameras' own precision") +
      ")";
  return std::nullopt;
}

} // namespace hm::application::amd
