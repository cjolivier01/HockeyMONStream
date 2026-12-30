#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

// What `list` and `correct` share: a game's list as a person is shown it, never without the game's
// corrections applied, the settings both read, and the words both say of a player.
namespace hm::shifts_tool {

// The `shifts` section of the baseline as these commands read it, and how long a busy game admission is asked
// again. Every value comes from the baseline, and none has a fallback here.
struct ShiftSettings {
  shifts::VideoSettings video;
  shifts::CorrectionSettings correct;
  shifts::ReviewSettings review;
  std::chrono::milliseconds patience{0};
};
// nullopt where a key is missing or is not what it has to be, with that said for the command on the standard
// error: the command then ends with the status of a configuration. A command that writes nothing into the
// game does not ask for the patience.
std::optional<ShiftSettings> ReadShiftSettings(const std::string& command, bool writes);

// A list of a game with the game's corrections applied.
struct ShownList {
  shifts::ListName chosen;
  shifts::ShiftList list;
  shifts::LoadedCorrections corrections;
  shifts::EffectiveList effective;
  // What the person should read: that a clock is taken on trust.
  std::vector<std::string> notes;
};
// Reads a list by its name, by its run's number or by the game's choice, and the game's corrections, and
// applies them. NotFound where the game has no such list; FailedPrecondition where the corrections were
// made on another clock than the list's, which says by how much the two differ: they are then not applied,
// and nothing is shown.
absl::StatusOr<ShownList> OpenShownList(
    const std::filesystem::path& game,
    const std::string& named,
    const std::optional<int64_t>& run,
    const shifts::CorrectionSettings& correct);

// Whether the videos of a game are the ones a cut would write now, which is how `video` knows that nothing is
// to be cut. A cut is planned from the list in use and from the archive a video was cut from, so each archive
// the videos name is opened once, when a video of it is first asked for.
class VideoStates {
 public:
  VideoStates(std::filesystem::path game, std::string list, const ShiftSettings& settings);
  // Whether a cut made now, from the list as `effective` has it, would write this video. nullopt where the
  // video's archive cannot be opened: `unchecked` then has one line for that archive, which says why.
  std::optional<bool> Current(const shifts::PublishedVideo& video, const shifts::EffectiveList& effective);
  const std::vector<std::string>& unchecked() const {
    return unchecked_;
  }

 private:
  std::filesystem::path game_;
  std::string game_id_; // empty where the directory's name gives none
  std::string list_;
  ShiftSettings settings_;
  // By the archive's name; no value for one that did not open.
  std::map<std::string, std::optional<shifts::VideoSource>> sources_;
  std::vector<std::string> unchecked_;
};
// `current`, `out of date`, or `not checked` for a video whose archive could not be opened.
const char* VideoStateWord(const std::optional<bool>& current);

// SIDE:NUMBER.
std::string PlayerName(const shifts::PlayerKey& player);
std::string PlayerName(const shifts::EffectivePlayer& player);
// `1 shift`, `2 shifts`.
std::string Counted(size_t count, const char* one, const char* many);
// What is said of a player after his number: how many shifts, how long on the ice and in play, how much of
// that a read of his number supports, what a video of his holds and why not the rest, what is for review.
std::string PlayerWords(const shifts::PlayerSummary& summary, const shifts::ShiftList& list, bool goalie);

} // namespace hm::shifts_tool
