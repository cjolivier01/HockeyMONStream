#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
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

// SIDE:NUMBER.
std::string PlayerName(const shifts::PlayerKey& player);
std::string PlayerName(const shifts::EffectivePlayer& player);
// `1 shift`, `2 shifts`.
std::string Counted(size_t count, const char* one, const char* many);
// What is said of a player after his number: how many shifts, how long on the ice and in play, how much of
// that a read of his number supports, what a video of his holds and why not the rest, what is for review.
std::string PlayerWords(const shifts::PlayerSummary& summary, const shifts::ShiftList& list, bool goalie);

} // namespace hm::shifts_tool
