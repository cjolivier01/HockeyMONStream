#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/media/Mp4Splice.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

// A player's video: the clips of his shifts, copied out of one archive of the game into one new MP4 without
// decoding, under GAME/shifts/, with a sidecar beside it that says which shift is where in the file.
// docs/shift-videos.md describes the names, the sidecar and what a video holds.
//
// A video is published and never replaced: a later cut of the same player from the same archive is the next
// version, and the highest version is the current one. Nothing here registers a video in the game's
// inventory, and nothing removes one.
namespace hm::shifts {

// ---- Names ----------------------------------------------------------------------------------------------

// The directory of a game that holds its players' videos, GAME/shifts, and the suffix of a video's sidecar.
inline constexpr char kVideoDirectory[] = "shifts";
inline constexpr char kVideoSidecarSuffix[] = ".hstream-shift-video.json";

// A text as a part of a file's name, as the Highlights export cleans one: every run of characters other than
// letters, digits, `_` and `-` becomes one `_`, the `_` at both ends go, and what is left is cut at 64
// characters. Empty for a text that holds none of those characters.
std::string FileComponent(std::string_view text);

// What a video is called before its version: GAME-shifts-SIDE-NUMBER-ROUTE[-N][-FORM]. No name made of it
// ends in `-DIGITS`, which a game's next run number is read from, and none is an archive's name.
struct VideoName {
  std::string game; // the game directory's name, cleaned
  std::string side, number;
  std::string route; // the archive's, as its name spells it: program_4k, tracking, ...; `archive` for a file
                     // whose name is no archive's
  int64_t generation = 0; // the archive's number; 0 where its name has none
  std::string form; // empty for a player's video; `review` for a review file
};
std::string VideoPrefix(const VideoName& name);
// PREFIX-vK.mp4.
std::string VideoFileName(const std::string& prefix, int64_t version);
// The highest version an entry of a directory has under a prefix, whatever the entry is: a video, a sidecar
// or a picture somebody put there under a video's stem. 0 where no entry has one.
int64_t HighestVersion(const std::vector<std::string>& entries, const std::string& prefix);

// ---- The sidecar ----------------------------------------------------------------------------------------

inline constexpr char kVideoSidecarSchema[] = "hstream-shift-video-v1";
inline constexpr size_t kMaximumVideoSidecarBytes = size_t{1} << 20;
inline constexpr size_t kMaximumVideoRanges = 4096, kMaximumVideoClips = 4096;

// What was copied: a range of game time, and where it begins in the video.
struct VideoRange {
  int64_t start_ms = 0, end_ms = 0, at_ms = 0;
};
// One shift of the video.
struct VideoClip {
  int64_t shift = 0; // its number in the player's list when the video was cut
  std::string id; // shift:SIDE:NUMBER:SECOND, the second its stay begins in
  int64_t period = 0; // 0: none
  int64_t stay_start_ms = 0, stay_end_ms = 0; // the document's `stay_ms`
  int64_t range = 0; // the range its clip begins in
  int64_t at_ms = 0; // where its clip begins in the video
  std::string title;
};
struct VideoSidecar {
  std::string side, number;
  std::string form; // copy | review
  std::string created_utc;
  int64_t duration_ms = 0;
  std::string plan_sha256;
  std::string archive_name;
  int64_t archive_size = 0, archive_frames = 0, archive_start_time_ms = 0;
  std::string list_name, list_sha256; // the list's file name, and the hash of its bytes
  int64_t corrections_revision = 0; // 0: the game had no corrections
  std::vector<VideoRange> ranges;
  std::vector<VideoClip> clips;
  // The candidates a review file shows, the document's `candidates`: for each, `shift` is the candidate's
  // number among the player's candidates in the list, `id` is candidate:SIDE:NUMBER:SECOND, and the stay is
  // the candidate's span, the document's `span_ms`. A player's video has none, and its sidecar no such member.
  std::vector<VideoClip> candidates;
};
// The rules a sidecar keeps. The ranges tile the video: the first begins at 0, each next where the one
// before ends, and the last ends with the video.
absl::Status ValidateVideoSidecar(const VideoSidecar& sidecar);
absl::StatusOr<std::string> PrintVideoSidecar(const VideoSidecar& sidecar);
absl::StatusOr<VideoSidecar> ParseVideoSidecar(std::string_view text);
absl::StatusOr<VideoSidecar> ReadVideoSidecar(const std::filesystem::path& file);
// The game time of a position in the video, both in milliseconds: the range that holds the position, and as
// far into it. nullopt for a position the video does not have.
std::optional<int64_t> GameTimeAt(const VideoSidecar& sidecar, int64_t position_ms);

// ---- The videos a game has ----------------------------------------------------------------------------------

// How many sidecars of a game's video directory are read at most.
inline constexpr size_t kMaximumListedVideos = 4096;

// A video of GAME/shifts by its sidecar.
struct PublishedVideo {
  std::string file_name; // the video's name in GAME/shifts
  int64_t version = 0; // the K of its name's `-vK.mp4`; 0 for a name that has none
  bool present = false; // whether the video stands beside its sidecar
  VideoSidecar sidecar;
};
struct PublishedVideos {
  // The videos whose sidecars read, the oldest first: by the time their sidecars state, then by version and
  // by name.
  std::vector<PublishedVideo> videos;
  // The sidecars that do not read, by their file names, and whether the directory holds more sidecars than
  // are read.
  std::vector<std::string> unread;
  bool more = false;
};
// What stands under GAME/shifts. A game without the directory has no videos.
PublishedVideos ListVideos(const std::filesystem::path& game);

// ---- What a command reads once ----------------------------------------------------------------------------

struct VideoSourceRequest {
  std::filesystem::path game;
  std::string game_id;
  // Which list: one by its name, or the detection of a run; with neither, the game's choice (`ChooseList`).
  std::string list;
  std::optional<int64_t> run;
  // Which archive: a file of the game directory by its name, or the kind of archive of the list's own run;
  // with neither, the first kind of `routes` that the list's run has in the game directory.
  std::string archive, route;
  std::vector<std::string> routes;
  CorrectionSettings correct;
  // Which shifts are for review, which is what a review file holds.
  ReviewSettings review;
};

// A game's list with its corrections applied, and the archive a video is cut from.
struct VideoSource {
  std::filesystem::path game;
  std::string list_name; // without `.json`
  std::string list_sha256; // of the list's bytes
  ShiftList list;
  int64_t corrections_revision = 0;
  std::string corrections_sha256; // empty where the game has no corrections
  EffectiveList effective;
  ReviewSettings review; // the request's
  std::string archive_name;
  std::filesystem::path archive_path;
  std::string route; // as a video's name has it
  int64_t generation = 0;
  std::string start_source; // where the archive's start was read
  media::Mp4Index index;
  ArchiveTimes times;
  // What the person should read: which start was used and why, what was taken on trust.
  std::vector<std::string> notes;
};
// NotFound where the game has no such list or no archive to cut from; FailedPrecondition where the archive is
// not the one the list knew, its start cannot be had, the corrections were made on another clock, or the
// archive is one the cut does not take.
absl::StatusOr<VideoSource> OpenVideoSource(const VideoSourceRequest& request);

// ---- One player's video -----------------------------------------------------------------------------------

struct PlayerVideoPlan {
  PlayerKey player;
  // What the video holds, fitted to the pictures a cut can begin on.
  ClipPlan clips;
  // The ranges asked of the cut, in game time.
  std::vector<Span> asked;
  media::SplicePlan splice;
  std::string sha256; // the plan's hash
  std::string prefix; // the video's name before its version
  // The name a video cut now would get: the version after the highest that any entry of GAME/shifts has
  // under the prefix. Past version 999999999 no video gets a name: the export and the look refuse.
  std::string next_name;
  // The newest video of that prefix, where its sidecar holds this plan's hash: nothing is to be cut. A video
  // is a regular file of GAME/shifts named as an export names one, so this names a file that is there.
  std::string current;
  // The sidecar as it will be written; `created_utc` is set when it is.
  VideoSidecar sidecar;
  // Shifts of which the fit leaves nothing, and that are left out for it: every range a piece of the shift
  // lies in is left out, or begins after that piece, or ends before it. A range is left out where the archive
  // has no picture its cut can begin on: the IDR picture at or before its start lies before the end of time a
  // person removed, or the archive has none there, and none of the 32 key pictures from the range's start on
  // is an IDR picture inside the range. In an archive that is cut in whole groups of pictures a range is also
  // left out where it begins in the group that would run on into the off-time after it. A shift that keeps a
  // piece in a range that is cut has its clip there and is not counted here.
  size_t unstartable = 0;
  // Where no shift of his is left to cut, `clips.clips` is empty and this says how many shifts he has and why
  // each is left out; the plan then holds nothing to export.
  std::string nothing;
  std::vector<std::string> notes;
};
// NotFound for a player the list does not hold.
absl::StatusOr<PlayerVideoPlan> PlanPlayerVideo(
    const VideoSource& source,
    const PlayerKey& player,
    const VideoSettings& settings,
    Inclusion inclusion);

// Whether a cut made now would write the video a sidecar is of: a plan of the sidecar's player from this
// source has the hash the sidecar records, which is how `video` itself knows that nothing is to be cut. A
// player's video is held to the two plans it can have been cut by, of the shifts a player's video holds and
// of all that stand; a review file to its own; each also as `--no-trim` cuts it. Answered no for a video that
// was cut from another archive than the source's, and for one of a player the list does not hold.
bool IsCurrentCut(const VideoSource& source, const VideoSidecar& sidecar, const VideoSettings& settings);

// Whether what a cut copies keeps to the off-time beside each range. `copied` is the cut's own account of
// each range, positions in the archive in nanoseconds: none may begin on a picture from before the end of
// the off-time before its range, and of a stream that is cut in whole groups of pictures none may run past
// the start of the off-time after it. (A stream cut after any picture ends a range with the last picture
// that begins before the range's end, which begins before that off-time.) `PlanPlayerVideo` refuses a plan
// that does not: the fit leaves none, and this is the rule it is held to.
bool KeepsOffTime(
    const std::vector<ClipRange>& ranges,
    const std::vector<media::SpliceRange>& copied,
    bool whole_groups,
    int64_t archive_start_ms);

// The steps of an export that can take long, in the order they come.
enum class VideoStage {
  kCopy, // the staged file is made, and the cut is copied into it
  kPublish, // every byte is written: the video is synchronized and given its name, and its sidecar after it
  kDiscard, // the copy or the synchronization was stopped or has failed: the staged file is closed and removed
};

// How an export waits, stops and reports, and two things a test stands in for.
struct VideoExport {
  std::chrono::milliseconds patience{0}; // how long a busy game admission is asked again
  Waiting waiting; // for the shift lock; `cancelled` also stops the cut
  std::string created_utc; // the sidecar's
  // Bytes of the video, after every write. A write that completes a stride is told when the stride has been
  // handed to the file system (`media::Writeback`), which can wait; the count before it holds until then.
  std::function<void(uint64_t done, uint64_t total)> progress;
  // Told when a step begins, before the call of the system that makes it long: the copy's first write, the
  // synchronization, the close of a staged file that is given up. So a caller can say what is waited for.
  std::function<void(VideoStage)> stage;
  // The free bytes of the filesystem an open directory is on. Empty: the filesystem is asked.
  std::function<absl::StatusOr<uint64_t>(int directory)> free_bytes;
  // Called with the name the video is about to get, before it gets it.
  std::function<void(const std::string& file_name)> before_publish;
};
enum class VideoOutcome {
  kWritten,
  kCurrent, // the newest video of the player, archive and form is this plan's: nothing was written
  // The game's list or its corrections changed since the source was opened: nothing was written, and the
  // caller opens the source again.
  kStale,
};
struct ExportedVideo {
  VideoOutcome outcome = VideoOutcome::kWritten;
  std::filesystem::path file; // the video written, or the current one
};
// Stages, cuts and publishes one player's video; a plan that holds nothing is refused. In this order: the
// game is asked for an owner, and the export ends there where an operation owns it. The shift lock is taken,
// and the game is asked for an owner once more. The list and the corrections are held to the ones the plan
// was made from (`kStale` where they changed), and a video of this plan that is there by now is answered
// (`kCurrent`). The sidecar is made, and refused where it breaks a sidecar's rules. Only then is what a dead
// export left under `_hockeymon/shifts/work/` removed. GAME/shifts is made, and refused where it is a
// symbolic link or no directory of the game's filesystem; a name that has no version left is refused; the
// plan's bytes are held to the free space. The cut is written under `work/`, handed to the file system a
// stride at a time while it is written, synchronized, and linked under the version after the highest that any
// entry of GAME/shifts has, without replacing a file; the sidecar is written beside it.
// Cancelled, and nothing published, where the export is stopped. An export that fails before the video has
// its name publishes nothing either. One that fails after it leaves what has its name by then, and its
// answer says which: the video without its sidecar, which no later plan takes for current, or both, where
// only the flush of GAME/shifts failed. The caller refreshes the game's inventory once, after its last player.
absl::StatusOr<ExportedVideo> ExportPlayerVideo(
    const VideoSource& source,
    const PlayerVideoPlan& plan,
    const VideoExport& how);

// Five things `ExportPlayerVideo` refuses of a plan before it stages the video's first byte, asked without
// writing anything, in the export's own words and codes: a sidecar that does not keep a sidecar's rules, as an
// archive's name that is not UTF-8 gives one; a GAME/shifts that is a symbolic link or no directory; one on
// another filesystem than the game's private state; a name that has no version left; a video larger than the
// free space. A plan that holds nothing is refused first, as the export refuses one. `how.created_utc` and
// `how.free_bytes` are read as the export reads them. Where GAME/shifts or the private state is not there yet,
// the directory the export would make it in is asked for its filesystem and its free space. The private state
// is asked as the shift lock opens it: from the game's directory down to `_hockeymon/shifts/work`, each step
// without following a link. A step that is a link or a file is the lock's to refuse: the look asks the
// directory above it, and never what a link leads to.
// It is not all an export can end on before that byte. Not asked: the game's owner and the shift lock, which
// are about writing and make the files they look at; whether the documents changed since the plan was made;
// what the shift lock refuses of `_hockeymon/shifts` itself, a `work/` there that is a link or a file among
// it; and whether what the export makes can be made: GAME/shifts where it is not there, as in a game
// directory that may not be written, `work/`, and the staging directory in it.
absl::Status CheckPlayerVideoExport(const VideoSource& source, const PlayerVideoPlan& plan, const VideoExport& how);

// The free bytes of the filesystem a game is on, where a video is staged and published.
absl::StatusOr<uint64_t> FreeBytes(const std::filesystem::path& game);

} // namespace hm::shifts
