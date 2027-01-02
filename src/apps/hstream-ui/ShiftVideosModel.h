#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/recording/PublishedRecordings.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"

// The Shift videos dialog without its widgets: one read of what a game holds, and what the dialog says of it.
// `ReadGame` reads the game once, on whichever thread calls it, into a `Snapshot`; every other function here
// answers from a snapshot and reads no file. So what decides a state, a word and a row can be tested without
// a window, and a later step of the dialog (a correction, an export) is handed the very documents the table
// was drawn from. No Qt here. docs/shift-videos.md, "The Shift videos dialog", says what is shown and why.
//
// The settings are the bundled baseline's `shifts` section alone, read as the command-line tool reads it
// (`ReadShiftSettings`): no user overlay and no game's own settings reach them, or a table and a cut would
// disagree.
namespace hm::ui::shift_videos {

// ---- The dialog's own sentences --------------------------------------------------------------------------

// A sentence of the dialog, with `{}` for each value in the order given. `key` is the name the generated
// web contract carries the sentence under; it decides nothing here. scripts/sync_stream_contract.py reads
// every call of these two functions in the dialog's sources (`shift_videos_text`), and the browser's dialog
// says the same sentences from the contract: write the key and the sentence as literals in the call, and
// give a key one sentence.
std::string Sentence(const char* key, std::string_view sentence, std::initializer_list<std::string> values = {});
// A sentence that takes a count: its form for one, and for any other number. The count chooses the form
// and is a value like the others where the sentence shows it.
std::string CountedSentence(
    const char* key,
    std::string_view one,
    std::string_view many,
    size_t count,
    std::initializer_list<std::string> values = {});

// A size as the dialog writes one: 5.4 GB, in decimal units as a file manager shows them.
std::string SizeText(uint64_t bytes);

// ---- One read of a game -----------------------------------------------------------------------------------

// What a person chose in the dialog's three selectors; nothing for the game's own choice.
struct Choice {
  // Recording: the telemetry database's file name and its run. Empty: the run of the list that is shown,
  // else the game's newest unplanned recording.
  std::string database, run_id;
  // Cut from: an archive by its file name. Empty: none is named, and the Video column is a player's newest
  // video of any archive.
  std::string archive;
  // Shifts from: a list without `.json`. Empty: the detection of the recording that was chosen, else the
  // game's choice (`ChooseAmong` with neither a name nor a run).
  std::string list;
};

// A recording of the game: a completed run in a telemetry database.
struct Recording {
  recording::PublishedRecording published;
  std::string database_name; // the database's file name
  // What the database's name says of its run: the label, the number and the name its detected list has.
  // No value for a name that is no run's telemetry database.
  std::optional<shifts::ListName> run;
  // The archives of that run, by name, that a scan reads: of the kinds `shifts.scan.routes` names, in that
  // order.
  std::vector<std::string> scan_archives;
};

// What is known of a video beside its sidecar.
struct VideoFacts {
  uint64_t bytes = 0; // the file's size; 0 where the video does not stand beside its sidecar
  // Whether a cut made now would write it again. No value until the read has checked the videos.
  std::optional<shifts::VideoState> state;
};

// Everything one read found. A snapshot is never changed after it is handed over.
struct Snapshot {
  std::filesystem::path game;
  std::string game_id;
  Choice asked;

  // Why nothing of the game can be shown: the baseline's settings or the game's id cannot be read. Empty
  // otherwise.
  std::string fault;
  shifts::ShiftSettings settings;
  std::vector<std::string> scan_routes; // `shifts.scan.routes`
  double scan_warn_below_looks_per_second = 0; // `shifts.scan.warn_below_looks_per_second`

  std::vector<Recording> recordings; // the newest first
  std::vector<recording::PublishedArchive> archives;
  std::vector<shifts::ListName> lists;

  // The recording in view, an index into `recordings`; -1 where the game has none, or where the list that is
  // shown was detected in a run whose database is no longer in the game.
  int recording = -1;
  // The run in view: the recording's, else that of the detected list that is shown, else that of the game's
  // only evidence.
  std::optional<shifts::ListName> run;

  // The evidence of the run in view: its file's name and its meta rows. No meta where the game holds none of
  // that run or where it does not read.
  std::string evidence_name;
  std::optional<shifts::EvidenceMeta> evidence;

  // The game's roster; no player and an empty hash where it has none or where it does not read.
  shifts::LoadedRoster roster;

  // The list that is shown, with the game's corrections applied. `list_name` without `shown` is a list that
  // could not be opened: `list_fault` says why. Neither: no list is shown.
  std::string list_name;
  std::string list_fault;
  std::optional<shifts::ShownList> shown;

  // The game's videos by their sidecars, and what is known of each by its file name. `video_folder` is
  // whether the game has its video directory at all.
  bool video_folder = false;
  shifts::PublishedVideos videos;
  std::map<std::string, VideoFacts> video_facts;
  bool videos_checked = false;

  // What the read has to tell a person, a line each, in the order it was found: what a document's reader
  // said of a file it could not take, what was taken on trust, which archive did not open.
  std::vector<std::string> log;
};

// A read delivers twice: first everything but whether the videos are current, so that the table can be shown,
// then the same with every video checked (`videos_checked`), which opens each archive the videos were cut
// from. A read that is cancelled delivers what it has delivered so far and nothing more.
using Deliver = std::function<void(std::shared_ptr<const Snapshot>)>;
void ReadGame(
    const std::filesystem::path& game,
    const Choice& choice,
    const Deliver& deliver,
    const std::function<bool()>& cancelled);

// ---- What the game holds ------------------------------------------------------------------------------------

// The five things a game can hold, in the order it gains them, and a sixth answer for a game that cannot be
// read at all.
enum class GameState {
  kNoRun, // no recording a scan takes
  kNoEvidence, // a recording, and no evidence of it
  kNoRoster, // evidence, and no roster
  kNoList, // evidence and a roster, and no list
  kList, // a list
  kUnreadable, // the settings, the game's id or the list that was asked for cannot be read
};
// Whether a detected list is what a solve would give now. An import, and a list that does not record what it
// was made with, is neither.
enum class ListAge { kNotAsked, kCurrent, kOld };
struct StateLine {
  GameState state = GameState::kNoRun;
  ListAge age = ListAge::kNotAsked;
  std::string text; // what the dialog says at its top, with the reason
};
StateLine StateOf(const Snapshot& snapshot);

// ---- The selectors ------------------------------------------------------------------------------------------

struct Item {
  std::string text, value;
};
// Shifts from: the game's lists, the detections with the highest run first, then the imports by name.
std::vector<Item> ListItems(const Snapshot& snapshot);
// Cut from: "Automatic", whose value is empty, then the game's archives by their names.
std::vector<Item> ArchiveItems(const Snapshot& snapshot);

// What the selectors ask of the next read once a person picks an entry of one of them. A recording shows its
// own detection, so the list that was chosen is let go. A detected list moves the recording to its run, where
// that run's database is still in the game. An imported list is of no run and leaves the recording as it is:
// the one a person picked, else the one `snapshot` has in view, which the choice then names. Where the
// snapshot has none in view, the choice names none, and the next read puts in view what it does under an
// import that nobody picked a recording for: the game's newest recording that is not planned, or its newest
// where every one is planned.
Choice WithRecording(Choice choice, const std::string& database, const std::string& run_id);
Choice WithList(const Snapshot& snapshot, Choice choice, const std::string& list);

// ---- The players --------------------------------------------------------------------------------------------

enum PlayerColumn {
  kPlayerTicked,
  kPlayerSide,
  kPlayerNumber,
  kPlayerRole,
  kPlayerShifts,
  kPlayerOnIce,
  kPlayerInPlay,
  kPlayerRead,
  kPlayerInVideo,
  kPlayerLeftOut,
  kPlayerToReview,
  kPlayerCandidates,
  kPlayerVideo,
  kPlayerColumns,
};
// The heads of the players' columns; the ticks' column has none. The fifth reads "On ice" for a list of stays
// and "Clips" for a list of clips.
std::vector<std::string> PlayerHeads(const Snapshot& snapshot);

struct PlayerRow {
  // A player, or the time of a side that nobody was named for.
  bool unnamed = false;
  shifts::PlayerKey player; // an unnamed row has its side, or none for a number both sides wear
  // The colour a detection found the side's sweaters to be, as red, green and blue.
  std::optional<std::array<int64_t, 3>> sweater;
  std::vector<std::string> cells; // one a column; the ticks' is empty
  // His newest video that is no review file, of the archive that was chosen: its name, and nothing for none.
  std::string video_file;
  uint64_t video_bytes = 0;
};
// The players of the list that is shown, home before away, each side's unnamed time after its players, and the
// time of numbers both sides wear last. None without a list.
std::vector<PlayerRow> PlayerRows(const Snapshot& snapshot);

// What is said under the players' table of the players a person ticked; nothing without a list.
std::string TickedLine(const Snapshot& snapshot, const std::vector<shifts::PlayerKey>& ticked);

// ---- One player's shifts --------------------------------------------------------------------------------------

enum ShiftColumn {
  kShiftNumber,
  kShiftPeriod,
  kShiftStart,
  kShiftEnd,
  kShiftLength,
  kShiftConfidence,
  kShiftReads,
  kShiftState,
  kShiftInVideo,
  kShiftForReview,
  kShiftColumns,
};
std::vector<std::string> ShiftHeads();

struct ShiftRow {
  bool candidate = false;
  int number = 0; // the shift's number, or the candidate's, which is written c3
  int64_t start_ms = 0, end_ms = 0; // game time
  std::vector<std::string> cells;
};
// The player's shifts in the order of the game, the dropped among them, then his candidates that nobody has
// answered. None for a player the list does not hold.
std::vector<ShiftRow> ShiftRows(const Snapshot& snapshot, const shifts::PlayerKey& player);
// What the times of those rows are counted from, and that periods are estimates where the list has any.
std::string TimesLine(const Snapshot& snapshot);

// ---- One player's videos --------------------------------------------------------------------------------------

struct VideoRow {
  std::string file_name;
  std::string text; // the name, the size, whether it is a review file, and whether it is current
};
// Every video of the player under the game's video directory, the newest first: his videos and his review
// files, earlier versions among them.
std::vector<VideoRow> VideosOf(const Snapshot& snapshot, const shifts::PlayerKey& player);

// ---- Checks and warnings ----------------------------------------------------------------------------------------

struct CheckGroup {
  std::string heading;
  std::vector<std::string> lines;
};
// What a person is told of the list beside its rows, a group each, and no group without a line: the checks
// that find a wrong list fast, the list's stored warnings as they are, what the scan noted of the recording,
// what the detection changed in the roster, the time nobody is named for, and how much is for review.
std::vector<CheckGroup> ChecksAndWarnings(const Snapshot& snapshot);

} // namespace hm::ui::shift_videos
