// hstream-shifts list: who has how many shifts in one of a game's lists, how long on the ice and how much of
// that in play, what was left unnamed and what the list warns of.
#include <limits.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;
using shifts::json::Node;

// How long a `list` whose output is not ready for more waits before it looks for a stop again. A signal ends
// the wait at once; this is how soon a line `q`, or the end of an input that is followed, is seen.
constexpr int kStopLookMs = 100;

int Fail(const absl::Status& status) {
  std::cerr << "hstream-shifts list: " +
          (absl::IsCancelled(status) ? std::string("stopped before the list was printed to its end")
                                     : std::string(status.message())) +
          "\n";
  return ExitStatusOf(status);
}

// Writes what `list` prints. That text is the command's result, so the command ends well only when all of it is
// written: a write that fails is the command's failure, said with the system's word. A stop is looked for
// before every piece, and every tenth of a second while the output is not ready for one, as the pipe to a pager
// is that nobody scrolls. A piece is at most PIPE_BUF bytes, which a pipe that is ready takes whole and at once:
// behind a pipe the command waits where it sees a stop, not inside a write.
absl::Status PrintResult(std::string_view text) {
  while (!text.empty()) {
    if (StopRequested())
      return absl::CancelledError("");
    struct pollfd output {};
    output.fd = STDOUT_FILENO;
    output.events = POLLOUT;
    const int ready = ::poll(&output, 1, kStopLookMs);
    if (ready == 0 || (ready < 0 && errno == EINTR))
      continue;
    const ssize_t count = ::write(STDOUT_FILENO, text.data(), std::min<size_t>(text.size(), PIPE_BUF));
    if (count >= 0)
      text.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return absl::UnknownError(std::string("cannot write the list to the standard output: ") + std::strerror(errno));
  }
  return absl::OkStatus();
}

// What `list` says of one player.
struct Row {
  const shifts::Player* player;
  int64_t length_ms = 0, play_ms = 0;
  size_t inferred = 0;
};

// What `list` says of the time nobody was named for: a side's, or that of numbers both sides wear.
struct Unnamed {
  std::string side;
  size_t stretches = 0;
  int64_t length_ms = 0;
};

// What an imported list was imported from, by its format.
const char* ImportedFrom(const std::string& format) {
  if (format == "table")
    return "a table";
  if (format == "times")
    return "a player's times";
  return "a detector's list";
}

std::string Count(size_t count, const char* one, const char* many) {
  return std::to_string(count) + " " + (count == 1 ? one : many);
}

std::string Joined(const std::vector<std::string>& numbers) {
  std::string text;
  for (const std::string& number : numbers)
    text += (text.empty() ? "" : ", ") + number;
  return text;
}
} // namespace

int List(const std::vector<std::string>& words) {
  const Arguments arguments(words, {"--shifts", "--run"}, {"--json"});
  if (arguments.plain().size() != 1)
    throw UsageError{"list takes a game directory"};
  const fs::path game = arguments.plain()[0];
  const std::string named = arguments.Value("--shifts").value_or("");
  std::optional<int64_t> run;
  if (const auto text = arguments.Value("--run")) {
    if (!named.empty())
      throw UsageError{"--shifts names a list and --run a run's: one of the two"};
    // A run's number as a game's files have it: digits.
    int64_t number = 0;
    bool digits = !text->empty() && text->size() <= 18;
    for (const char digit : *text) {
      digits = digits && digit >= '0' && digit <= '9';
      number = number * 10 + (digit - '0');
    }
    if (!digits)
      throw UsageError{"--run is a run's number"};
    run = number;
  }
  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  const auto chosen = shifts::ChooseList(game, named, run);
  if (!chosen.ok())
    return Fail(chosen.status());
  const auto read = shifts::ReadShiftList(shifts::ListPath(game, chosen->name));
  if (!read.ok())
    return Fail(read.status());
  const shifts::ShiftList& list = *read;
  const bool stays = list.bounds == "stay";

  // On the ice and in play are two lengths under two names: a stay holds the stoppages inside it. What two
  // of a player's intervals share is counted once.
  std::vector<Row> rows;
  for (const shifts::Player& player : list.players) {
    Row row{&player};
    std::vector<shifts::Span> spans;
    for (const shifts::Shift& shift : player.shifts) {
      spans.push_back({shift.start_ms, shift.end_ms});
      row.inferred += shift.inferred;
    }
    row.length_ms = shifts::CoveredMilliseconds(spans);
    if (list.play)
      row.play_ms = shifts::PlayedMilliseconds(spans, *list.play);
    rows.push_back(row);
  }
  std::vector<Unnamed> unnamed;
  for (const char* side : {"home", "away", ""}) {
    Unnamed of_side{side};
    std::vector<shifts::Span> spans;
    for (const shifts::UnnamedRow& row : list.unnamed)
      if (row.side == side) {
        ++of_side.stretches;
        spans.push_back({row.start_ms, row.end_ms});
      }
    // Two empty places at one time are two stretches and one time.
    of_side.length_ms = shifts::CoveredMilliseconds(spans);
    if (of_side.stretches)
      unnamed.push_back(of_side);
  }

  if (arguments.Flag("--json")) {
    Node document = Node::Object();
    document.Set("schema", Node::Text("hstream-shifts-summary-v1"));
    document.Set("list", Node::Text(chosen->name));
    document.Set("game_id", Node::Text(list.game_id));
    document.Set("created_utc", Node::Text(list.created_utc));
    document.Set("source", Node::Text(list.source.kind));
    document.Set("bounds", Node::Text(list.bounds));
    Node players = Node::Array();
    for (const Row& row : rows) {
      Node player = Node::Object();
      player.Set("side", Node::Text(row.player->side));
      player.Set("number", Node::Text(row.player->number));
      if (!row.player->role.empty())
        player.Set("role", Node::Text(row.player->role));
      player.Set("shifts", Node::Whole(static_cast<int64_t>(row.player->shifts.size())));
      player.Set(stays ? "on_ice_ms" : "clips_ms", Node::Whole(row.length_ms));
      if (list.play)
        player.Set("in_play_ms", Node::Whole(row.play_ms));
      player.Set("inferred", Node::Whole(static_cast<int64_t>(row.inferred)));
      player.Set("candidates", Node::Whole(static_cast<int64_t>(row.player->candidates.size())));
      players.Add(player);
    }
    document.Set("players", players);
    Node left = Node::Array();
    for (const Unnamed& of_side : unnamed) {
      Node row = Node::Object();
      if (!of_side.side.empty())
        row.Set("side", Node::Text(of_side.side));
      row.Set("stretches", Node::Whole(static_cast<int64_t>(of_side.stretches)));
      row.Set("length_ms", Node::Whole(of_side.length_ms));
      left.Add(row);
    }
    document.Set("unnamed", left);
    Node warnings = Node::Array();
    for (const std::string& warning : list.warnings)
      warnings.Add(Node::Text(warning));
    document.Set("warnings", warnings);
    const absl::Status printed = PrintResult(shifts::json::Print(document));
    return printed.ok() ? kDone : Fail(printed);
  }

  std::string text = chosen->name + ": game " + list.game_id + ", ";
  if (list.source.kind == "imported")
    text += std::string("imported from ") + ImportedFrom(list.source.format);
  else
    text += "detected in run " + list.source.run_id + " of " + list.source.database;
  text += ", made " + list.created_utc + "\n";
  text += stays ? "an interval is a stay on the ice\n" : "an interval is a clip, cut as it stands\n";
  if (list.clock.origin_ns)
    text += (list.source.archive ? "the archive " + list.source.archive->name : std::string("the run")) +
        " begins at " + shifts::FormatTime(*list.clock.origin_ns / 1'000'000) + " of the game (" +
        list.clock.origin_source + ")\n";
  const std::string length = stays ? "on ice " : "clips ";
  for (const char* side : {"home", "away"}) {
    bool any = false;
    for (const Row& row : rows) {
      if (row.player->side != side)
        continue;
      if (!any)
        text += std::string(side) + "\n";
      any = true;
      std::string line =
          "  " + row.player->number + std::string(4 - std::min<size_t>(row.player->number.size(), 3), ' ');
      if (row.player->role == "goalie")
        line += "goalie, ";
      line += row.player->shifts.empty() ? "no shifts" : Count(row.player->shifts.size(), "shift", "shifts");
      if (!row.player->shifts.empty()) {
        line += ", " + length + shifts::FormatTime(row.length_ms);
        if (list.play)
          line += ", in play " + shifts::FormatTime(row.play_ms);
        if (row.inferred)
          line += ", " + std::to_string(row.inferred) + " without a read";
      }
      if (!row.player->candidates.empty())
        line += ", " + Count(row.player->candidates.size(), "candidate", "candidates");
      text += line + "\n";
    }
  }
  for (const Unnamed& of_side : unnamed)
    text += "unnamed, " + (of_side.side.empty() ? std::string("of a number both sides wear") : of_side.side) + ": " +
        Count(of_side.stretches, "stretch", "stretches") + " over " + shifts::FormatTime(of_side.length_ms) + "\n";
  if (!list.periods.empty()) {
    // A period is an estimate from the play, never a game clock; said once, where periods are printed.
    text += "periods estimated from the play (" + list.play_source + "):";
    for (const shifts::Period& period : list.periods)
      text += " " + std::to_string(period.number) + " from " + shifts::FormatTime(period.start_ms) + " to " +
          shifts::FormatTime(period.end_ms) + (&period == &list.periods.back() ? "" : ";");
    text += "\n";
  }
  for (const auto& [side, report] : {std::pair{"home", &list.home}, std::pair{"away", &list.away}}) {
    if (!report->has_value())
      continue;
    const shifts::TeamReport& team = **report;
    std::vector<std::string> discovered;
    for (const shifts::DiscoveredNumber& number : team.discovered)
      discovered.push_back(number.number);
    if (!discovered.empty())
      text += std::string(side) + ", found and not on the roster: " + Joined(discovered) + "\n";
    if (!team.replaced.empty())
      text += std::string(side) + ", on the roster and replaced: " + Joined(team.replaced) + "\n";
    if (!team.never_read.empty())
      text += std::string(side) + ", on the roster and never read: " + Joined(team.never_read) + "\n";
  }
  if (!list.off_roster.empty()) {
    std::vector<std::string> numbers;
    for (const shifts::OffRosterRow& row : list.off_roster)
      numbers.push_back(row.number + (row.side.empty() ? "" : " (" + row.side + ")"));
    text += "read often and on no roster: " + Joined(numbers) + "\n";
  }
  for (const std::string& warning : list.warnings)
    text += "warning: " + warning + "\n";
  const absl::Status printed = PrintResult(text);
  return printed.ok() ? kDone : Fail(printed);
}
} // namespace hm::shifts_tool
