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
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

// A game's shifts as a person is shown them, for every program that shows them: the settings all of them
// read, a game's list with the game's corrections applied, whether each video is the one a cut would write
// now, who a team is, the time nobody was named for, and the sentences said of a player and of a list's
// checks. The command-line tool prints what these return, and a second program that calls them says the same
// of the same game. Nothing here prints, and nothing here reads the environment but the one read of the
// baseline. docs/shift-videos.md has the rules with what each is for.
namespace hm::shifts {

// ---- What more than one command asks ----------------------------------------------------------------------

// The time it is, as a document writes when it was made: YYYY-MM-DDTHH:MM:SSZ.
std::string NowUtc();
// A game's id: what is stated, else the name of the game's directory. InvalidArgument for a directory whose
// name is none.
absl::StatusOr<std::string> GameIdOf(const std::filesystem::path& game, const std::optional<std::string>& stated);
// How long a busy game admission is asked again: `workflow.poll_interval_ms` of the baseline, the time the
// desktop's own claims give such a holder. The key has no fallback here: InvalidArgument, which names the key
// and the baseline's file, where it is missing or no whole number of milliseconds from 1 to 60000.
absl::StatusOr<std::chrono::milliseconds> AdmissionPatience(const baseline_config::BaselineConfig& baseline);

// ---- The settings -----------------------------------------------------------------------------------------

// The `shifts` section of the baseline as the commands that show or correct a list read it, and how long a
// busy game admission is asked again. Every value comes from the baseline, and none has a fallback here.
struct ShiftSettings {
  VideoSettings video;
  CorrectionSettings correct;
  ReviewSettings review;
  std::chrono::milliseconds patience{0};
};
// The three blocks in one read of a baseline. A key that is missing or is not what it has to be is refused by
// its name, with the baseline's file after it, and no value is returned then: a caller ends as for a
// configuration that cannot be used. A caller that writes nothing into the game does not ask for the patience.
absl::StatusOr<ShiftSettings> ReadShiftSettings(const baseline_config::BaselineConfig& baseline, bool writes);
// The same of the baseline this process uses (`baseline_config::load`), with what that load refuses.
absl::StatusOr<ShiftSettings> ReadShiftSettings(bool writes);

// ---- A list as it is shown --------------------------------------------------------------------------------

// A list of a game with the game's corrections applied.
struct ShownList {
  ListName chosen;
  ShiftList list;
  std::string list_sha256; // of the list's bytes as they were read
  LoadedCorrections corrections;
  EffectiveList effective;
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
    const CorrectionSettings& correct);

// Where the times a person is shown are counted from: the list's own archive, where it names one, since that
// is what a player shows while the archive plays; else the game's clock.
struct ShownTimes {
  int64_t origin_ms = 0;
  std::string said; // `times are positions in ARCHIVE`, or `times are game time`
};
ShownTimes TimesOf(const ShiftList& list);

// The period a span of game time is shown with beside a shift or a candidate: the first of the list's periods
// that the span overlaps, null where it overlaps none or the list has none. A clip's title states another
// period, the one the play of its stay begins in (`Clip::period`, ShiftClips.h): the stay is first cut to the
// play inside it, so a stay that begins in an intermission is shown there with the period it is played in.
const Period* FirstPeriodOverlapped(const ShiftList& list, int64_t start_ms, int64_t end_ms);

// ---- Whether a video is current ---------------------------------------------------------------------------

// What is said of a player's video: he has none, a cut made now would write it again as it is, a cut made
// now would write another, or its archive could not be opened to tell.
enum class VideoState { kNone, kCurrent, kOutOfDate, kNotChecked };
// `none`, `current`, `out of date`, `not checked`.
const char* VideoStateName(VideoState state);

// Whether the videos of a game are the ones a cut would write now, which is how `video` knows that nothing is
// to be cut. A cut is planned from the list in use and from the archive a video was cut from, so each archive
// the videos name is opened once, when a video of it is first asked for.
class VideoStates {
 public:
  VideoStates(std::filesystem::path game, std::string list, const ShiftSettings& settings);
  // The same for a caller that holds archives of the game as files outside its directory: for an archive by
  // the name a video's sidecar has for it, the file its bytes are read from (`VideoSourceRequest::archive_file`,
  // with what that refuses of a file). An archive that is given no file is GAME/NAME, as without this.
  VideoStates(
      std::filesystem::path game,
      std::string list,
      const ShiftSettings& settings,
      std::map<std::string, std::filesystem::path> archive_files);
  // Whether a cut made now, from the list as `effective` has it, would write this video. nullopt where the
  // video's archive cannot be opened: `unchecked` then has one line for that archive, which says why.
  std::optional<bool> Current(const PublishedVideo& video, const EffectiveList& effective);
  // The same as one of the four answers; `kNone` for no video.
  VideoState StateOf(const PublishedVideo* video, const EffectiveList& effective);
  const std::vector<std::string>& unchecked() const {
    return unchecked_;
  }

 private:
  std::filesystem::path game_;
  std::string game_id_; // empty where the directory's name gives none
  std::string list_;
  ShiftSettings settings_;
  // By the archive's name: the caller's own file for it.
  std::map<std::string, std::filesystem::path> archive_files_;
  // By the archive's name; no value for one that did not open.
  std::map<std::string, std::optional<VideoSource>> sources_;
  std::vector<std::string> unchecked_;
};
// `current`, `out of date`, or `not checked` for a video whose archive could not be opened.
const char* VideoStateWord(const std::optional<bool>& current);

// The newest video of a player that stands in the game's video directory and is no review file; null where
// he has none. With an archive's name, the newest that was cut from that archive. `videos` are the game's, the
// oldest first, as `ListVideos` gives them.
const PublishedVideo* NewestVideo(
    const std::vector<PublishedVideo>& videos,
    const EffectivePlayer& player,
    const std::string& archive = {});

// ---- Who a team is ----------------------------------------------------------------------------------------

// The own team: every dressed skater of the side the game's roster calls the owner's, in the roster's order.
// NotFound where the game has no roster, where the roster does not say which side is the owner's, and where
// it lists no dressed skater of that side.
absl::StatusOr<std::vector<PlayerKey>> OwnTeam(const LoadedRoster& roster);
// A side's team: every player of the side that the list or a statement gives a shift, but its goalies, in the
// effective list's order. NotFound, which names the list, where the side has none.
absl::StatusOr<std::vector<PlayerKey>> TeamOf(
    const EffectiveList& effective,
    const std::string& side,
    const std::string& list_name);

// ---- The time nobody was named for ------------------------------------------------------------------------

// The time of a list that no player was named for: a side's, or that of numbers both sides wear.
struct UnnamedTime {
  std::string side; // home | away; empty for a number both sides wear
  size_t stretches = 0; // the list's rows
  int64_t length_ms = 0; // two empty places at one time are two stretches and one time
};
// A side's, also where the list has no row of it.
UnnamedTime UnnamedTimeOf(const ShiftList& list, const std::string& side);
// Every side that has a row: home, away, then the numbers both sides wear.
std::vector<UnnamedTime> UnnamedTimes(const ShiftList& list);
// How much of the list's play that time is, in percent; nullopt for a list that carries no play of any length.
// A detection assumes five skaters a side always, so during a penalty this counts a place nobody fills.
std::optional<double> UnnamedPercentOfPlay(const ShiftList& list, const UnnamedTime& unnamed);

// ---- The sentences ----------------------------------------------------------------------------------------

// SIDE:NUMBER.
std::string PlayerName(const PlayerKey& player);
std::string PlayerName(const EffectivePlayer& player);
// `1 shift`, `2 shifts`.
std::string Counted(size_t count, const char* one, const char* many);
// What is said of a player after his number: how many shifts, how long on the ice and in play, how much of
// that a read of his number supports, what a video of his holds and why not the rest, what is for review.
std::string PlayerWords(const PlayerSummary& summary, const ShiftList& list, bool goalie);
// What is said of a list's checks, a sentence each, in the order they are shown: what the list was made
// from, the roster's three questions, each side with more skaters named than a side has on the ice, each
// player back too soon, each long shift. `times` is where the times in them are counted from (`TimesOf`).
std::vector<std::string> CheckSentences(const ListChecks& checks, const ShiftList& list, const ShownTimes& times);

} // namespace hm::shifts
