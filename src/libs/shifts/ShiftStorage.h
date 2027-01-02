#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"

// Where a game keeps its shift documents and how they get there: the names under `_hockeymon/shifts/`, the
// one lock, a save that leaves a whole document or the one before, which list a command reads, and what ties
// a list to a run and to an archive: the run's origin and an archive's start. docs/shift-videos.md and
// docs/game-storage.md describe the directory.
namespace hm::shifts {

// GAME/_hockeymon/shifts, and a document in it by its file name. Neither is created.
std::filesystem::path ShiftDirectory(const std::filesystem::path& game);

// A list is named for what made it, without the game's id. A detection's is named for its run's database:
// `shifts` and then what the database's file name has between `_telemetry` and its extension, so `shifts-3`
// for GAME_telemetry-3.db and for the older hstream_telemetry-3.db, `shifts--frame135-8` for a run with a
// label. An import's is `imported-NAME`, NAME typed by a person: a small letter or a digit, then up to 31
// small letters, digits, underscores and hyphens.
struct ListName {
  std::string name; // as its file is named, without `.json`
  bool imported = false;
  std::string label; // of a detection's run, without its two hyphens
  int64_t run = 0; // the number of a detection's run; 0 for a database without a number
};
std::optional<ListName> ParseListName(std::string_view name);
// nullopt for a file name that is no telemetry database's.
std::optional<ListName> ListNameForDatabase(const std::string& database_file_name);
bool IsImportName(std::string_view name);
// Where the game's inventory would not take an import's document for what it takes the shift directory and
// its other documents for. The inventory tells a path's role by parts of the names along it, so a document
// named for a word it knows would be listed as that word's kind: `imported-journal.json` as recovery state.
// `role` is what it would be listed as, and `word` the part of the name that does it: the shortest part for
// which an import named for it alone is listed so, the first of them where several are as short. nullopt for
// a name whose document is listed as the directory is. The inventory's own rules are asked
// (game_storage::InventoryRole), for the name and for its parts: there is no list of words here.
struct ImportNameConflict {
  std::string word, role;
};
std::optional<ImportNameConflict> FindImportNameConflict(std::string_view name);
std::string ImportedListName(const std::string& import_name);
std::filesystem::path ListPath(const std::filesystem::path& game, const std::string& list_name);

// Which list a command reads. With `named` the list of that name; with `run` the detection of that run's
// number; with neither the detection of the highest number, whether or not its database is still there, and
// an import only where it is the game's only list. NotFound where the game has no such list. InvalidArgument
// where the choice is no list's name or the game leaves more than one to choose from: what is said then
// names them.
absl::StatusOr<ListName> ChooseList(
    const std::filesystem::path& game,
    const std::string& named,
    const std::optional<int64_t>& run);

// A game's lists as a set: every regular file of its shift directory that is named as a list is, by name. Each
// says what its name says of it: the name, whether it is an import, and a detection's label and run. A game
// without the directory has none.
std::vector<ListName> Lists(const std::filesystem::path& game);
// `ChooseList`'s rule among lists that were read already, with its answers. So whoever shows a game's lists
// asks which of them is the game's choice, with neither a name nor a run, of the very lists it shows.
absl::StatusOr<ListName> ChooseAmong(
    const std::vector<ListName>& lists,
    const std::string& named,
    const std::optional<int64_t>& run);

// How a command waits and stops while it does.
struct Waiting {
  bool wait = true; // false: answer Aborted at once where another command holds the lock
  std::function<void()> told; // called once a second while the lock is waited for
  std::function<bool()> cancelled; // asked while waiting; a yes ends the wait with Cancelled
};

// The game's one shift lock: `_hockeymon/shifts/.lock`, held for every change of a document. Taking it makes
// the game's private state and the shift directory where they are not there. A reader takes none: every
// document is replaced whole.
class ShiftLock {
 public:
  static absl::StatusOr<std::unique_ptr<ShiftLock>> Take(const std::filesystem::path& game, const Waiting& waiting);
  ~ShiftLock();
  ShiftLock(const ShiftLock&) = delete;
  ShiftLock& operator=(const ShiftLock&) = delete;

  // Writes a document of the shift directory whole: into a temporary under `work/`, synchronized, renamed
  // into place, the directory synchronized. The files and links that stand in `work/` first are removed: a
  // save writes its temporary there under this lock, so a file there is what a process that died left. A
  // directory there goes with its files as well (OpenWork); one that holds a directory is nothing a save or
  // an export made and stays, and where it has a temporary's name it fails that document's save.
  // A save that fails has left the document as it was, but for one failure: the synchronization of the
  // directory, which comes after the rename. The document then stands under its name, whole, and is not taken
  // back; what did not succeed is the step that makes the name itself last through a power cut. The answer
  // says so, and `SavedUnflushed` tells it from every other.
  absl::Status Save(const std::string& file_name, std::string_view bytes);

  // `work/` of the shift directory, where everything is written before it gets its name: made where it is
  // not there and emptied of its files and of its directories with their files, which is what a document's
  // save and a video's export put there, since what stands in it was written under this lock by a process
  // that died. What lies deeper is nobody's of these and stays. The descriptor is the caller's to close.
  absl::StatusOr<int> OpenWork();

 private:
  ShiftLock(int directory, int lock, std::string place)
      : directory_(directory), lock_(lock), place_(std::move(place)) {}
  int directory_, lock_;
  std::string place_;
};

// Whether a save's answer is that of a document that is saved all the same: it has its name and holds every
// byte, and the synchronization of its directory after that failed (`ShiftLock::Save`). `SaveCorrections`,
// `SaveRoster` and `WriteDocument` hand that answer on. A command that gets it has written the document: it
// does what follows a save, and fails.
bool SavedUnflushed(const absl::Status& status);

// A game's corrections: GAME/_hockeymon/shifts/corrections.json. `LoadCorrections` reads the file.
std::filesystem::path CorrectionsPath(const std::filesystem::path& game);
// Saves a game's corrections under the rule of a competing save. `loaded` is what the edit began from and
// `edited` its tree with the edit applied. Under the lock the file is read again: Aborted, and nothing
// written, where it is no longer what was loaded. The save gives the document its next revision.
absl::Status SaveCorrections(
    ShiftLock* lock,
    const std::filesystem::path& game,
    const LoadedCorrections& loaded,
    const json::Node& edited);

// A game's roster: GAME/_hockeymon/shifts/roster.json. `LoadRoster` reads the file.
std::filesystem::path RosterPath(const std::filesystem::path& game);
// Saves a game's roster under the rule of a competing save, as `SaveCorrections` saves its corrections.
absl::Status SaveRoster(
    ShiftLock* lock,
    const std::filesystem::path& game,
    const LoadedRoster& loaded,
    const json::Node& edited);

// Whether a command may write into the game now. It takes no claim of its own; it looks, once, before its
// first write. Aborted where an operation owns the game, with the owner's record, and where the game's
// admission is held for longer than `patience`, which a save of the game's settings does for a moment.
absl::Status CheckGameIsFree(
    const std::filesystem::path& game,
    std::chrono::milliseconds patience,
    const std::function<bool()>& cancelled);

// One document written into a game by a command that writes nothing else: the look for an owner, the lock,
// the save, and the game's inventory refreshed with the producer `shifts`. The inventory is refreshed for a
// document that is saved and whose directory could not be synchronized as well: the answer is then that
// save's (`SavedUnflushed`), with what the refresh said where it failed too.
absl::Status WriteDocument(
    const std::filesystem::path& game,
    const std::string& file_name,
    std::string_view bytes,
    std::chrono::milliseconds patience,
    const Waiting& waiting);

// Game time of a run's first sample, or of an archive's first picture, and where it was read.
struct Origin {
  int64_t ns = 0;
  // launch.first-sample-time-ns | launch.start-time-ns | launch-arguments | receipt | sidecar | person
  std::string source;
  // What a source said that could not be used, for the person to read.
  std::vector<std::string> notes;
  // The run it is the origin of, where a database was read.
  std::string run_id;
  int64_t sample_count = 0;
};

// The origin of a run. It is read in this order, and the first source that states it is taken:
//   1. `launch.first-sample-time-ns` of the configuration the run archived in its database: the first
//      sample's own time, which only one of the two applications records;
//   2. `launch.start-time-ns` there, the start that was asked for;
//   3. in an older desktop's archive, the one launch argument `--start-time=TIME`, where it names the same
//      time as the saved `hstream_ui.playback_start_time`, compared as times;
//   4. a completed receipt of a managed run under `_hockeymon` whose artifacts name the database, by file
//      name: its `start_time_ms`;
//   5. the sidecar of an archive with the database's label and number: its `start_time_ms`;
//   6. the person's word.
// There is no start of zero for a run that states none. A person's word that differs from what a source
// states is refused, with both. An origin is a game time within a day: what a source states past that is
// noted and not used, and a person's word past it is refused.
struct RunOriginRequest {
  std::filesystem::path game; // for the receipts and the sidecars; empty: the database alone is asked
  std::string game_id;
  std::filesystem::path database; // the run's database; it need not be there any more
  std::string run_id; // empty: the database's one completed run of the game
  std::optional<int64_t> person_ns;
};
absl::StatusOr<Origin> FindRunOrigin(const RunOriginRequest& request);

// Game time of the first picture of a file of the game directory, by the file's name: a completed receipt that
// names it; else, where the name is an archive's of the game (recording::ParsePublishedArchiveName), the origin
// of the run whose database the name pairs it with; else the file's own sidecar; else the person's word, in
// whole milliseconds. A file of any other name is of no run by its name, whatever number the name ends in: no
// database is asked for it. FailedPrecondition where none of them says: no start is assumed.
struct ArchiveStartRequest {
  std::filesystem::path game;
  std::string game_id;
  std::string archive_name;
  std::optional<int64_t> person_ms;
};
absl::StatusOr<Origin> FindArchiveStart(const ArchiveStartRequest& request);

// Whether a detected list is the list of a run in `database`: the run's identifier, its number of samples and
// its origin, which the list's clock has to begin at to the millisecond. Where one of the three is another's,
// FailedPrecondition says which: with both values for the samples and the origin, and with the list's run for
// the identifier.
absl::Status CheckRunBinding(
    const ShiftList& list,
    const std::filesystem::path& game,
    const std::filesystem::path& database);
// Whether the list's own archive stands in the game as the list knew it: by its name and, where the list
// recorded one, its size. NotFound where it is not there.
absl::Status CheckArchiveBinding(const ShiftList& list, const std::filesystem::path& game);

} // namespace hm::shifts
