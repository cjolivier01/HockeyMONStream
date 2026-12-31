// What the AMD start-up reads of the main window's line, where the line plays (WindowLine.h): the two settings
// of the calibration the window names on every line, each held to what the launch resolves without the line's
// own word for it; and the stitcher's precision, where the operator moved it: eight bits refused, ten bits held
// to the frame the game's rink mask keeps. Nothing here writes anything. Rule (ii) of the precision reads the
// kept frame's file and, for `auto`, the saved chapters' headers; nothing else opens a file.
// docs/gpu-backend-one-application-plan.md, unit 30h.
#include "src/apps/hstream-cli/amd_sides/WindowLine.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <filesystem>
#include <string_view>
#include <utility>

#include "hstream/src/libs/common/ConfigLayers.h"
#include "hstream/src/libs/common/ConfigPath.h"
#include "hstream/src/libs/program/ProgramLaunchConfig.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/ImuSynchronization.h"
#include "hstream/src/libs/stitching/RinkMaskInputStore.h"
#include "hstream/src/libs/stitching/Synchronization.h"

namespace hm::application::amd {
namespace {

// The rank of the leaves a launch names itself, by its options and its overlay (hm::config::RecordLeafRanks).
constexpr int kLaunchRank = 3;

// The sink of the stitched archive, by the name the line's option takes.
constexpr char kStitchedArchive[] = "ENCODE_STITCHED_FILE";

// The two formats a rink mask's frame is kept in (RinkMaskInputStore.h), by the precision of the stitch.
constexpr char kKeptAtTenBits[] = "half4-bits";
constexpr char kKeptAtEightBits[] = "rgba8";

// Whether `path` is the key `root` or a key below it.
bool IsOrBelow(std::string_view path, std::string_view root) {
  return path.size() >= root.size() && path.substr(0, root.size()) == root &&
      (path.size() == root.size() || path[root.size()] == '.');
}

// Whether the launch's own leaves name the setting at `key`, or one below it: the options and the overlay
// can make a map of any key.
bool TheLaunchNames(const hm::config::ProgramConfiguration& launch, std::string_view key) {
  return std::any_of(launch.ranks.begin(), launch.ranks.end(), [&](const auto& leaf) {
    return leaf.second >= kLaunchRank && IsOrBelow(leaf.first, key);
  });
}

// A launch without its own word: the document of the layers under the launch's, merged as the resolver
// merges them, with the ranks of their leaves as the resolver records them.
struct WithoutItsOwnWord {
  YAML::Node document;
  hm::config::LeafRanks ranks;
};

// The resolver keeps its layers in precedence order: the baseline with the structural file under it, the
// account's, the game's, and the launch's own last (hm::config::ResolveProgramConfiguration). The rank of
// the first is none, of the account's 1 and of the game's 2.
WithoutItsOwnWord UnderTheLaunchsOwnWord(const hm::config::ProgramConfiguration& launch) {
  WithoutItsOwnWord under;
  under.document = YAML::Node(YAML::NodeType::Map);
  for (size_t layer = 0; layer + 1 < launch.layers.size(); ++layer) {
    under.document = layer == 0 ? YAML::Clone(launch.layers[layer])
                                : hm::config::MergeNodes(under.document, YAML::Clone(launch.layers[layer]), false);
    if (layer > 0)
      hm::config::RecordLeafRanks(launch.layers[layer], {}, static_cast<int>(layer), under.ranks);
  }
  return under;
}

// A value as it is said in a refusal: its text, or what it is where it is no one text.
std::string Said(const std::optional<YAML::Node>& value) {
  if (!value || !value->IsDefined() || value->IsNull())
    return "nothing";
  if (value->IsMap())
    return "a map";
  if (value->IsSequence())
    return "a list";
  return value->Scalar();
}

// A mode by the word the settings spell it with.
const char* ModeName(StitchPrecisionMode mode) {
  return mode == StitchPrecisionMode::kAuto ? "auto" : mode == StitchPrecisionMode::kOn ? "true" : "false";
}

const char* Bits(bool ten) {
  return ten ? "ten bits" : "eight bits";
}

} // namespace

std::optional<std::string> SynchronizationIsNotTheSavedGames(const ProgramLaunch& launch) {
  const hm::config::ProgramConfiguration& resolved = launch.Restored();
  if (!TheLaunchNames(resolved, kSynchronizationMethod))
    return std::nullopt;
  const std::string unread =
      std::string("a synchronization method that does not read (") + kSynchronizationMethod + "): ";
  try {
    const auto named = get_node(resolved.values, kSynchronizationMethod);
    if (!named || !named->IsDefined() || !named->IsScalar())
      return unread + "the launch's options or overlay make it " + Said(named) +
          ", where the application reads one text";
    const auto method = hm::stitching::parse_synchronization_method(named->Scalar());
    if (!method.ok())
      return unread + std::string(method.status().message());
    // The method the launch resolves without its own word: the game's, else the account's, else the
    // baseline's.
    const WithoutItsOwnWord under = UnderTheLaunchsOwnWord(resolved);
    const auto saved = get_node(under.document, kSynchronizationMethod);
    if (saved && saved->IsDefined() && saved->IsScalar()) {
      const auto saved_method = hm::stitching::parse_synchronization_method(saved->Scalar());
      if (saved_method.ok() && *saved_method == *method)
        return std::nullopt;
    }
    return "synchronizing the cameras again: the launch's options or overlay name " +
        std::string(kSynchronizationMethod) + "=" + named->Scalar() + ", and the settings of " +
        launch.game.filename().string() + " under the launch's own give " + Said(saved) +
        "; for another method than a game's cameras were synchronized with the application's configurator can "
        "drop the game's saved camera roles and offsets and synchronize the cameras again, which a line that "
        "plays does not";
  } catch (const std::exception& error) {
    return unread + error.what();
  }
}

std::optional<StitchPrecisionMode> ReadStitchPrecisionMode(const YAML::Node& value) {
  if (!value.IsDefined() || !value.IsScalar())
    return std::nullopt;
  std::string text = value.Scalar();
  std::transform(text.begin(), text.end(), text.begin(), [](unsigned char character) {
    return static_cast<char>(std::tolower(character));
  });
  if (text == "auto")
    return StitchPrecisionMode::kAuto;
  if (text == "true" || text == "1")
    return StitchPrecisionMode::kOn;
  if (text == "false" || text == "0")
    return StitchPrecisionMode::kOff;
  return std::nullopt;
}

std::optional<StitchPrecisionChoice> ChooseStitchPrecision(
    const YAML::Node& document,
    const hm::config::LeafRanks& ranks) {
  std::optional<StitchPrecisionChoice> selected;
  int selected_rank = 0, selected_priority = 0;
  for (const auto& [path, priority] :
       {std::pair<const char*, int>{kStitchPrecision, 2},
        std::pair<const char*, int>{kStitchPrecisionOfTheControls, 1}}) {
    const auto value = get_node(document, path);
    if (!value || !value->IsDefined() || value->IsNull())
      continue;
    const auto found = ranks.find(path);
    const int rank = std::max(0, found == ranks.end() ? -1 : found->second);
    if (!selected || rank > selected_rank || (rank == selected_rank && priority > selected_priority)) {
      selected = StitchPrecisionChoice{path, *value};
      selected_rank = rank;
      selected_priority = priority;
    }
  }
  return selected;
}

std::optional<StitchPrecisionMode> ResolveStitchPrecisionMode(
    const YAML::Node& document,
    const hm::config::LeafRanks& ranks) {
  const auto chosen = ChooseStitchPrecision(document, ranks);
  if (!chosen)
    return StitchPrecisionMode::kAuto;
  return ReadStitchPrecisionMode(chosen->value);
}

std::optional<std::string> StitchPrecisionIsNotTheKeptFrames(const ProgramLaunch& launch, const CalibratingLine& line) {
  const hm::config::ProgramConfiguration& resolved = launch.Restored();
  if (!TheLaunchNames(resolved, kStitchPrecision))
    return std::nullopt;
  const std::string key = kStitchPrecision;
  const std::string unread = "a stitch precision that does not read: ";
  const std::string game = launch.game.filename().string();
  try {
    // The launch's mode is its own word: no rank is above the launch's, and of two keys of one rank the
    // stitcher's own is taken.
    const auto named = get_node(resolved.values, key);
    if (!named || !named->IsDefined() || !named->IsScalar())
      return unread + key + " must be auto or a boolean";
    const auto mode = ReadStitchPrecisionMode(*named);
    if (!mode)
      return unread + key + " must be auto, true, false, 1, or 0";
    const std::string said = "the launch's options or overlay name " + key + "=" + named->Scalar();
    const bool archive = line.sinks.count(kStitchedArchive) != 0;
    const auto eight_bit_archive = [&](const std::string& why) {
      return "a stitched archive from a panorama that is not the stitcher's ten-bit one (" + why + ")";
    };
    // A forced eight bits with the stitched archive on the line: nothing is read for it.
    if (*mode == StitchPrecisionMode::kOff && archive)
      return eight_bit_archive(key + "=" + named->Scalar() + " stitches at eight bits");
    // (i) The mode the launch resolves without its own word is the line's: the launch is the line without
    // the key.
    const WithoutItsOwnWord under = UnderTheLaunchsOwnWord(resolved);
    const auto without = ResolveStitchPrecisionMode(under.document, under.ranks);
    if (without && *without == *mode)
      return std::nullopt;
    // (ii) Another mode. What the configurator compares the precision with: the frame a rink mask of a
    // selected time keeps, where the line makes a mask and the saved game names that frame.
    std::optional<std::string> kept_frame;
    if (line.MakesMask()) {
      const auto time = hm::stitching::read_rink_mask_frame_time(resolved.values);
      const auto frame = get_node(launch.saved, "rink.mask_frame");
      if (time.ok() && *time != "auto" && frame && frame->IsMap() && (*frame)["input_id"].IsDefined() &&
          (*frame)["input_id"].IsScalar())
        kept_frame = (*frame)["input_id"].Scalar();
    }
    // What the refusal begins with: the mask's, where the precision is compared with a kept frame or the
    // stitched archive is on the line; the stitch's own otherwise.
    const std::string again = kept_frame || archive ? "making the rink mask again at another precision: " + said
                                                    : "stitching at a precision the launch's own word gives: " + said;
    // The precision the line gives. `auto` is the cameras' own: ten bits where every saved chapter's header
    // says ten or more, as the configurator decides it.
    bool ten_bits = *mode == StitchPrecisionMode::kOn;
    if (*mode == StitchPrecisionMode::kAuto) {
      const auto cameras = hm::program::HasSavedProgramCalibrationSources(launch.saved);
      if (!cameras.ok() || !*cameras)
        return again + ", which takes the cameras' own precision, and " + game + " saves no cameras to read it from";
      size_t chapters = 0;
      int least = 0;
      for (const std::string side : {"left", "right"}) {
        const auto playlist = get_node(launch.saved, "game.videos." + side);
        if (!playlist || !playlist->IsSequence())
          continue;
        for (const auto& chapter : *playlist) {
          const std::filesystem::path file = launch.game / chapter.Scalar();
          const auto format = hm::stitching::ReadCameraTrackFormat(file.string());
          if (!format.ok() || format->bit_depth <= 0)
            return again + ", which takes the cameras' own precision, and the header of " + file.filename().string() +
                " does not give it: the application asks a decoder once the game is claimed";
          least = chapters == 0 ? format->bit_depth : std::min(least, format->bit_depth);
          ++chapters;
        }
      }
      ten_bits = chapters > 0 && least >= 10;
    }
    if (archive && !ten_bits)
      return eight_bit_archive(key + "=" + named->Scalar() + " stitches at the cameras' eight bits");
    // Eight bits by the launch's own word, on every line and whatever a kept frame is of: no launch of this
    // application has stitched at eight bits yet (its sources decode for the ten-bit stitch, the tone moves to
    // the cropper, and a board's corners are handed to a ten-bit stitcher alone), and a line is opened with
    // the launch that plays it. Eight bits that the game's own settings give, with the line's word or
    // without, is not asked here: the mode is then the one the launch resolves without the word.
    if (!ten_bits)
      return "stitching at eight bits by the launch's own word: " + said + ", which stitches at " +
          (*mode == StitchPrecisionMode::kAuto ? "the cameras' eight bits" : "eight bits") + ", and the settings of " +
          game + " under the launch's own give " + (without ? ModeName(*without) : "no mode that reads") +
          "; a stitch at eight bits that a launch's own word asks for is not played yet";
    // Ten bits by another mode's word: opened where nothing is compared, or the kept frame is of ten bits.
    if (!kept_frame)
      return std::nullopt;
    const auto limits = hm::stitching::ReadRinkMaskInputLimits(resolved.values);
    if (!limits.ok())
      return again + ", and the limits of the frame the rink mask of " + game + " keeps do not read (" +
          std::string(limits.status().message()) + ")";
    const auto kept = hm::stitching::InspectRinkMaskInput(launch.game, *kept_frame, *limits);
    if (!kept.ok())
      return again + ", and the frame the rink mask of " + game + " keeps does not read (" +
          std::string(kept.status().message()) + ")";
    const std::string& format = kept->description.format;
    if (format == (ten_bits ? kKeptAtTenBits : kKeptAtEightBits))
      return std::nullopt;
    return again + ", which stitches at " + Bits(ten_bits) + ", and the rink mask of " + game +
        " keeps the frame it was made from at " + Bits(format == kKeptAtTenBits) + " (" + format +
        "): the application's configurator makes the mask again for another precision, which a line that plays "
        "does not";
  } catch (const std::exception& error) {
    return unread + error.what();
  }
}

std::optional<std::string> WindowLineNotPlayed(
    const ProgramLaunch& launch,
    const CalibratingLine& line,
    const SeenCalibration& seen) {
  if (seen.Calibrates())
    return std::nullopt;
  if (const auto synchronized = SynchronizationIsNotTheSavedGames(launch))
    return synchronized;
  return StitchPrecisionIsNotTheKeptFrames(launch, line);
}

} // namespace hm::application::amd
