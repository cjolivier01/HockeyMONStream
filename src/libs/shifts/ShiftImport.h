#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftList.h"

// Shift lists from other sources: a table, one player's list of times, and the document a detector outside
// this repository writes. Whatever gives a side, a number, a start and an end makes a list that the other
// commands read like a detection's. docs/shift-videos.md describes each format.
//
// Such files come from sheets whose cells hold more than the columns named here, a player's name among them.
// Of a table nothing but the named columns is read, so a column of names is never stored, and a refusal names
// the line or the member that is wrong. A text the import cannot read is never repeated. What a refusal says
// of the file's own text is what the import has read as a word it knows: the name of a column that a header
// gives twice, the side and the number of a row that is one shift more than its player may have, a document's
// clock where it is one of the two and not the request's, and a team's name in the place of the team's report
// and of its members (`teams.A.never_read[1]`), a name the request gave a side or `home` or `away`.
namespace hm::shifts {

// A file that is imported is a few hundred kilobytes; this bounds what is read of one that is something else.
inline constexpr size_t kMaximumImportBytes = size_t{4} << 20;

struct ImportRequest {
  // `table`: lines of cells with a header that names the columns `side`, `number`, `start` and `end`, and
  // optionally `confidence`, `inferred` and `reads`; cells are separated by tabs where the header holds one,
  // else by commas, and a cell may stand in double quotes. A column of another name is passed over.
  // `times`: one `START END` a line, the shifts of the one player the request names.
  // `list`: the JSON document of a detector: `players` with a `team`, a `number`, `shifts` and `candidates`,
  // `unnamed`, `play`, `periods` and `teams`, its times in seconds on the clock its `clock` member declares
  // (`archive_seconds` or `game_seconds`).
  // A time of a table and of a list of times is seconds or `[[H:]MM:]SS[.mmm]`; a document's is a number of
  // seconds. Each is taken to the millisecond, and one that is finer is refused.
  std::string format;
  std::string text; // the file's bytes
  std::string game_id;
  std::string created_utc;
  // What an interval is: `stay`, a stay on the ice, or `clip`, what a video shows as it stands. Empty: the
  // format's own, which is `clip` for `times` and `stay` otherwise.
  std::string bounds;
  // The clock of the file's times, which the person states: `game`, or `archive` for positions in the archive
  // named here, whose `start_time_ms` is then added to every time. No start is assumed.
  std::string clock;
  std::optional<ArchiveRecord> archive;
  std::optional<int64_t> origin_ns; // where the archive's start was read, for the list's clock
  std::string origin_source;
  // `times`: whose shifts the lines are. A player is typed, never taken from the name of a file.
  std::optional<PlayerKey> player;
  // `list`: the side of each team the document names, as the person states it: {"A", "home"}, {"B", "away"}.
  // A document whose teams are named `home` and `away` needs none.
  std::vector<std::pair<std::string, std::string>> teams;
};

// The list of what was imported. InvalidArgument for a file or a request that cannot be imported: by the
// line for a table and a list of times, by the member for a document.
absl::StatusOr<ShiftList> ImportShifts(const ImportRequest& request);

} // namespace hm::shifts
