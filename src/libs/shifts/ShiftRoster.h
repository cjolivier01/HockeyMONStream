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

// A game's roster: who wore which number, one JSON document a game, `_hockeymon/shifts/roster.json`. It is
// an input a person types, not a truth: `list` says which of its numbers got no shift and which numbers a
// list holds that it lacks. It is the game's and not a run's, since who wore what does not change between two
// runs of one recording. docs/shift-videos.md describes the document member by member.
//
// A player is the number worn in this game. No member holds a person's name or a text a person typed.
namespace hm::shifts {

inline constexpr char kRosterSchema[] = "hstream-shift-roster-v1";
inline constexpr char kRosterFileName[] = "roster.json";

// The limits of the document, on read and on write, whichever is met first; a side holds
// `kMaximumPlayersASide` players at most.
inline constexpr size_t kMaximumRosterBytes = size_t{64} << 10;

struct RosterPlayer {
  std::string number; // the number worn: the key, once on its side
  bool goalie = false; // the document's `role`: `goalie`; a skater has none
  bool dressed = true; // the document's `dressed`; false marks a player of the season who did not play
  // The document's `known_as`: the number a scoresheet lists the player under and the one an analyst's table
  // uses, where they are not the number worn. Empty: the number worn.
  std::string scoresheet, analyst;
};

struct Roster {
  // Rises with every save. 0: the game has no roster.
  int64_t revision = 0;
  // The side whose videos `video --own` cuts: home | away; empty where nobody said.
  std::string own;
  // A side without players is allowed: its numbers are then taken from what was read.
  std::vector<RosterPlayer> home, away;

  const std::vector<RosterPlayer>& side(std::string_view name) const {
    return name == "away" ? away : home;
  }
};

// The rules the document has to keep: grammars, limits, and a number once on its side. A fault names the
// member, such as `teams.home.players[3].number`, and what it has to be.
absl::Status ValidateRoster(const Roster& roster);

// The roster of a text. DataLoss for a text that is not JSON; InvalidArgument for a document of another
// schema, said by the schema's name, and for one that breaks a rule. Members this build does not know are
// passed over.
absl::StatusOr<Roster> ParseRoster(std::string_view text);

// A game's roster as it was read: for a reader, and for the one save that may follow it.
struct LoadedRoster {
  Roster roster; // no player and revision 0 where there is no file
  json::Node document; // the document's tree, which an edit changes and a save writes; no node without a file
  std::string sha256; // of the file's bytes; empty without a file
};
// From a file, each fault with the file's path before it. A file that is not there is no fault: the game has
// no roster yet.
absl::StatusOr<LoadedRoster> LoadRoster(const std::filesystem::path& file);

// The rule of a competing save, as a game's corrections have it. `now` is what the file holds when a save is
// about to write it, read under the game's shift lock: nullopt where there is no file. Aborted, "Another
// editor saved this roster. Reopen before saving.", unless the file still is what `loaded` was read from.
absl::Status CheckNoCompetingRosterSave(const LoadedRoster& loaded, const std::optional<std::string>& now);

// The bytes a save writes: the edited tree with the schema and the next revision, held to every rule and
// limit of the document. The tree is what was loaded with the edit applied, so members a newer build wrote
// stay. InvalidArgument for a tree that breaks a rule.
absl::StatusOr<std::string> PrintRosterForSave(const LoadedRoster& loaded, const json::Node& edited);

// What a list records of the roster it was made with: the SHA-256 over each side's numbers with their roles
// and whether they are dressed, home before away and each side's players by their number as text, and over
// nothing else. So what another source calls a player, the side that is the owner's and a member a later
// build adds leave it as it is, and the order a person typed the numbers in does too.
std::string RosterSha256(const Roster& roster);

// ---- A side as a person types it ---------------------------------------------------------------------------

// The players of a side written as numbers with commas between them, `g` before a goalie's number and `x`
// before the number of a player who is not dressed: `4,8,17,22,g31,u1,x9`. An empty text is a side without
// players. InvalidArgument, which says how a side is written, for anything else: a number that is none, a
// number twice, a blank, more players than a side holds.
absl::StatusOr<std::vector<RosterPlayer>> ParseRosterSide(std::string_view text);
// The same text of a side's players, in their order.
std::string PrintRosterSide(const std::vector<RosterPlayer>& players);

// ---- Edits of a roster's tree --------------------------------------------------------------------------------
// Each changes the tree where it stands and keeps what it does not speak of: members a newer build wrote,
// and what another source calls a player whose number stays.

// The tree an edit begins from: the loaded document itself, which the edit then changes where it stands, or a
// new object for a game without a roster. What was loaded takes one edit and one save.
json::Node RosterTreeToEdit(const LoadedRoster& loaded);
// Gives a side these players, in this order. A player whose number the side held keeps his other members.
void SetRosterSide(json::Node* tree, const std::string& side, const std::vector<RosterPlayer>& players);
// Says which side is the owner's.
void SetRosterOwn(json::Node* tree, const std::string& side);
// Gives a side the players of another roster's own side, as that document has them: the season's players of
// the owner's team, whichever side they are on in the other game. FailedPrecondition where the other roster
// says no own side.
absl::Status CopyRosterOwnSide(json::Node* tree, const std::string& side, const LoadedRoster& other);
// Says under which number another source lists a player: `scoresheet`, what a scoresheet lists, or `analyst`,
// what an analyst's table uses. With the number he wears, or with no number, the source lists him as he is
// worn, which is what a roster says of a player without the entry: the entry is taken away. InvalidArgument
// for a source that is neither and for a number that is not one or two digits; NotFound where the side holds
// no such player; FailedPrecondition where it knows another player by that number in that source.
absl::Status SetRosterKnownAs(
    json::Node* tree,
    const std::string& source,
    const PlayerKey& player,
    const std::string& other);

} // namespace hm::shifts
