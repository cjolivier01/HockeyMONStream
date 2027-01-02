#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"

// A game's corrections: what a person said of who was on the ice, one JSON document a game,
// `_hockeymon/shifts/corrections.json`. A statement is a span of game time for one player. It names no shift,
// no run and no tracker, so it holds for every list of the game: `EffectiveShifts` applies the statements
// whenever `video`, `list` or `correct` reads a list's shifts. docs/shift-videos.md describes the document member
// by member.
//
// A player is a side and the number worn. No member holds a person's name or a text a person typed.
namespace hm::shifts {

inline constexpr char kCorrectionsSchema[] = "hstream-shift-corrections-v1";
inline constexpr char kCorrectionsFileName[] = "corrections.json";

// The limits of the document, on read and on write, whichever is met first. Undone statements count.
inline constexpr size_t kMaximumCorrectionsBytes = size_t{1} << 20;
inline constexpr size_t kMaximumStatements = 4096;

// What a statement says of its span.
enum class StatementKind {
  kOn, // `on`: he was on the ice for the whole span
  kOffSpan, // `off`, scope `span`: he was not on the ice anywhere in the span
  kOffShift, // `off`, scope `shift`: the shift that was found here is not his
};

struct Statement {
  // Statements a person made with one command have one action, and are undone together.
  int64_t action = 0;
  StatementKind kind = StatementKind::kOn;
  std::string side, number;
  int64_t start_ms = 0, end_ms = 0;
  std::string created_utc; // YYYY-MM-DDTHH:MM:SSZ
  bool undone = false; // the document's `void`: the statement stays in the file and is not applied
};

struct Corrections {
  // Rises with every save. 0: the game has no corrections.
  int64_t revision = 0;
  // What defined game time when the first statement was made: the members of a list's clock but its origin,
  // each there or not.
  Clock clock;
  // The actions that were undone, in the order they were: the last of them is what a redo brings back.
  std::vector<int64_t> redo;
  std::vector<Statement> statements;
};

// The rules the document has to keep: grammars, ranges, orders and limits. A fault names the member, such as
// `statements[3].end_ms`, and what it has to be.
absl::Status ValidateCorrections(const Corrections& corrections);

// The corrections of a text. DataLoss for a text that is not JSON; InvalidArgument for a document of another
// schema, said by the schema's name, for one that breaks a rule, and for a statement whose `kind` or `scope`
// this build does not know, said by that word: a statement that is passed over would put a shift back that a
// person removed, so the whole file is refused. Members this build does not know are passed over.
absl::StatusOr<Corrections> ParseCorrections(std::string_view text);

// A game's corrections as they were read: for a reader, and for the one save that may follow it.
struct LoadedCorrections {
  Corrections corrections; // no statement and revision 0 where there is no file
  json::Node document; // the document's tree, which an edit changes and a save writes; no node without a file
  std::string sha256; // of the file's bytes; empty without a file
};
// From a file, each fault with the file's path before it. A file that is not there is no fault: the game has
// no corrections yet.
absl::StatusOr<LoadedCorrections> LoadCorrections(const std::filesystem::path& file);

// The rule of a competing save. `now` is what the file holds when a save is about to write it, read under
// the game's shift lock: nullopt where there is no file. Aborted, "Another editor saved these corrections.
// Reopen before saving.", unless the file still is what `loaded` was read from.
absl::Status CheckNoCompetingSave(const LoadedCorrections& loaded, const std::optional<std::string>& now);

// The bytes a save writes: the edited tree with the schema and the next revision, held to every rule and
// limit of the document. The tree is what was loaded with the edit applied, so members a newer build wrote
// stay; for a game without corrections it is a new object. InvalidArgument for a tree that breaks a rule.
absl::StatusOr<std::string> PrintCorrectionsForSave(const LoadedCorrections& loaded, const json::Node& edited);

// ---- Edits of a game's corrections ---------------------------------------------------------------------------
// What a command that corrects does to the document's tree before the one save. Each changes the tree where
// it stands and keeps what it does not speak of, members a newer build wrote among them. No statement is ever
// removed: one that is taken back stays in the file, marked `void`.

// The tree an edit begins from: the loaded document itself, which the edit then changes where it stands, or a
// new one for a game without corrections. What was loaded takes one edit and one save.
json::Node CorrectionsTreeToEdit(const LoadedCorrections& loaded);

// Appends the statements of one action, what a person said with one command, in the order given, and
// returns the action's number: one more than the highest the document holds. `action` and `undone` of what
// is given are not read. A new action empties the list of undone actions: what was undone before it stays
// undone and can no longer be brought back. The document's clock gains each member the list's clock states
// and it lacks, and nothing of the list's origin, which is a run's: the first action takes the clock from
// the list in use, and a document begun against a list that states less gains the rest later.
int64_t AppendAction(
    json::Node* tree,
    const Corrections& loaded,
    const std::vector<Statement>& statements,
    const Clock& list_clock);

// Takes back the newest action of which a statement is still applied: every statement of it is marked `void`,
// and the action is noted as the one undone last. NotFound where no statement is applied. Returns the
// action's number.
absl::StatusOr<int64_t> UndoAction(json::Node* tree, const Corrections& loaded);
// Brings back the action that was undone last: its statements lose the mark, and the action leaves the list
// of undone actions. NotFound where that list is empty. Returns the action's number.
absl::StatusOr<int64_t> RedoAction(json::Node* tree, const Corrections& loaded);

// Whether a list is on the clock a game's corrections were made on. The members both state are compared:
// each camera's first chapter and the source starts for equality, each stitcher offset to within one frame
// period, which is the list's where it states its frame rate and the corrections' otherwise; without a frame
// rate an offset has to be equal. A member only one of the two states is not compared. `compared` says
// whether any member was: where none was, the clock is taken on trust. FailedPrecondition says which member
// differs and by how much.
absl::Status CheckSameClock(const Clock& corrections, const Clock& list, bool* compared);

} // namespace hm::shifts
