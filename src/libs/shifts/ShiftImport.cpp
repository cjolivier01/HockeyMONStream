#include "hstream/src/libs/shifts/ShiftImport.h"

#include <algorithm>
#include <map>
#include <tuple>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
using json::Fields;
using json::Node;

constexpr std::string_view kNotANumber = "is not a player's number: one or two digits, or u1 to u9";
constexpr std::string_view kNotATime = "is not a time: seconds or [[H:]MM:]SS[.mmm], to the millisecond";

absl::Status Refuse(const std::string& what) {
  return absl::InvalidArgumentError(what);
}

bool Blank(char character) {
  return character == ' ' || character == '\t' || character == '\r';
}
std::string_view Trimmed(std::string_view text) {
  while (!text.empty() && Blank(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && Blank(text.back()))
    text.remove_suffix(1);
  return text;
}
bool Digit(char character) {
  return character >= '0' && character <= '9';
}

// Whether a text names a decoder: a word a program wrote, which is a small letter and then small letters,
// digits, points, underscores and hyphens. It is the rule a list has for a candidate's decoder, without the
// bound of 32 bytes, which the document's reader asks as it reads the text. The rule is written here too so
// that the reader can ask it of the row where the document has it; shift_import_test holds the reader to the
// list's rule.
bool IsDecoderName(std::string_view text) {
  if (text.empty() || text.front() < 'a' || text.front() > 'z')
    return false;
  for (const char character : text)
    if ((character < 'a' || character > 'z') && !Digit(character) && character != '.' && character != '_' &&
        character != '-')
      return false;
  return true;
}

// A text file's lines with their numbers, counted from one: without the lines that hold only blanks and the
// lines whose first character that is no blank is `#`. A byte order mark before the first line is passed over.
std::vector<std::pair<size_t, std::string_view>> Lines(std::string_view text) {
  if (text.substr(0, 3) == "\xef\xbb\xbf")
    text.remove_prefix(3);
  std::vector<std::pair<size_t, std::string_view>> lines;
  size_t number = 0;
  for (size_t at = 0; at < text.size();) {
    const size_t end = std::min(text.find('\n', at), text.size());
    const std::string_view line = text.substr(at, end - at);
    at = end + 1;
    ++number;
    const std::string_view content = Trimmed(line);
    if (!content.empty() && content.front() != '#')
      lines.emplace_back(number, line);
  }
  return lines;
}

// The cells of one line. A cell in double quotes runs to its closing quote, and two quotes inside it are
// one. False where a quote is not closed, or where something other than blanks stands between a closing
// quote and the next separator.
bool Cells(std::string_view line, char separator, std::vector<std::string>* cells) {
  cells->clear();
  size_t at = 0;
  while (true) {
    size_t begin = at;
    while (begin < line.size() && line[begin] == ' ')
      ++begin;
    std::string cell;
    if (begin < line.size() && line[begin] == '"') {
      at = begin + 1;
      while (true) {
        if (at >= line.size())
          return false;
        if (line[at] == '"') {
          if (at + 1 < line.size() && line[at + 1] == '"') {
            cell.push_back('"');
            at += 2;
            continue;
          }
          ++at;
          break;
        }
        cell.push_back(line[at++]);
      }
      while (at < line.size() && line[at] != separator) {
        if (!Blank(line[at]))
          return false;
        ++at;
      }
    } else {
      const size_t end = std::min(line.find(separator, at), line.size());
      cell = std::string(Trimmed(line.substr(at, end - at)));
      at = end;
    }
    cells->push_back(std::move(cell));
    if (at >= line.size())
      return true;
    ++at;
  }
}

// A share from 0 to 1 written in decimal digits: `1`, `0.93`.
std::optional<double> ParseShare(std::string_view text) {
  size_t at = 0;
  int64_t whole = 0;
  while (at < text.size() && Digit(text[at]) && at < 2)
    whole = whole * 10 + (text[at++] - '0');
  if (at == 0)
    return std::nullopt;
  int64_t fraction = 0, scale = 1;
  if (at < text.size() && text[at] == '.') {
    const size_t begin = ++at;
    while (at < text.size() && Digit(text[at]) && at - begin < 9) {
      fraction = fraction * 10 + (text[at++] - '0');
      scale *= 10;
    }
    if (at == begin)
      return std::nullopt;
  }
  const double share = static_cast<double>(whole) + static_cast<double>(fraction) / static_cast<double>(scale);
  if (at != text.size() || share > 1.0)
    return std::nullopt;
  return share;
}

std::optional<int64_t> ParseCount(std::string_view text) {
  if (text.empty() || text.size() > 9)
    return std::nullopt;
  int64_t count = 0;
  for (const char digit : text) {
    if (!Digit(digit))
      return std::nullopt;
    count = count * 10 + (digit - '0');
  }
  return count;
}

// The players of an import as they are gathered, and at the end in the list's order: home before away, each
// side by number, the sweaters without one last.
class Players {
 public:
  Player* Of(const std::string& side, const std::string& number) {
    return &players_[{side == "away", Rank(number), number}];
  }
  bool Has(const std::string& side, const std::string& number) const {
    return players_.count({side == "away", Rank(number), number}) != 0;
  }
  size_t CountOf(const std::string& side) const {
    size_t count = 0;
    for (const auto& [key, player] : players_)
      count += std::get<0>(key) == (side == "away");
    return count;
  }
  std::vector<Player> Sorted() {
    std::vector<Player> sorted;
    for (auto& [key, player] : players_) {
      player.side = std::get<0>(key) ? "away" : "home";
      player.number = std::get<2>(key);
      std::stable_sort(player.shifts.begin(), player.shifts.end(), [](const Shift& left, const Shift& right) {
        return std::tie(left.start_ms, left.end_ms) < std::tie(right.start_ms, right.end_ms);
      });
      std::stable_sort(
          player.candidates.begin(), player.candidates.end(), [](const Candidate& left, const Candidate& right) {
            return left.start_ms < right.start_ms;
          });
      sorted.push_back(std::move(player));
    }
    return sorted;
  }

 private:
  static int Rank(const std::string& number) {
    if (number.empty())
      return 0;
    if (number[0] == 'u')
      return 1000 + (number.back() - '0');
    int value = 0;
    for (const char digit : number)
      value = value * 10 + (digit - '0');
    return value;
  }
  std::map<std::tuple<bool, int, std::string>, Player> players_;
};

// Adds one shift of a player. `where` is the line or the member it came from.
absl::Status AddShift(Players* players, const PlayerKey& key, const Shift& shift, const std::string& where) {
  if (!players->Has(key.side, key.number) && players->CountOf(key.side) >= kMaximumPlayersASide)
    return Refuse(where + " is of more players than a side may have (" + std::to_string(kMaximumPlayersASide) + ")");
  Player* player = players->Of(key.side, key.number);
  if (player->shifts.size() >= kMaximumShiftsAPlayer)
    return Refuse(
        where + " is one shift more than a player may have (" + std::to_string(kMaximumShiftsAPlayer) +
        "): " + key.side + ":" + key.number);
  player->shifts.push_back(shift);
  return absl::OkStatus();
}

// A position on the import's clock as game time; below zero where it is past a day.
int64_t GameTime(int64_t position_ms, int64_t offset_ms) {
  return position_ms > kMaximumTimeMs - offset_ms ? -1 : position_ms + offset_ms;
}

absl::Status ImportTable(std::string_view text, int64_t offset_ms, Players* players) {
  const auto lines = Lines(text);
  if (lines.empty())
    return Refuse("holds no header: a table names its columns in its first line");
  const char separator = lines[0].second.find('\t') != std::string_view::npos ? '\t' : ',';
  std::vector<std::string> cells;
  if (!Cells(lines[0].second, separator, &cells))
    return Refuse("line " + std::to_string(lines[0].first) + " has a quote that is not closed");
  // Where each named column stands. A column of another name is not read: such tables hold players' names.
  constexpr const char* kColumns[] = {"side", "number", "start", "end", "confidence", "inferred", "reads"};
  enum { kSide, kNumber, kStart, kEnd, kConfidence, kInferred, kReads, kCount };
  size_t column[kCount];
  std::fill(column, column + kCount, std::string::npos);
  for (size_t i = 0; i < cells.size(); ++i) {
    std::string name = cells[i];
    for (char& character : name)
      if (character >= 'A' && character <= 'Z')
        character = static_cast<char>(character - 'A' + 'a');
    for (int known = 0; known < kCount; ++known) {
      if (name != kColumns[known])
        continue;
      if (column[known] != std::string::npos)
        return Refuse("line " + std::to_string(lines[0].first) + " names the column " + kColumns[known] + " twice");
      column[known] = i;
    }
  }
  for (const int needed : {kSide, kNumber, kStart, kEnd})
    if (column[needed] == std::string::npos)
      return Refuse(
          "line " + std::to_string(lines[0].first) + " names no column " + kColumns[needed] +
          ": a table's header names side, number, start and end");
  const size_t width = cells.size();
  for (size_t row = 1; row < lines.size(); ++row) {
    const std::string where = "line " + std::to_string(lines[row].first);
    if (!Cells(lines[row].second, separator, &cells))
      return Refuse(where + " has a quote that is not closed");
    if (cells.size() > width)
      return Refuse(where + " has more cells than the header names columns");
    const auto cell = [&](int known) { return column[known] < cells.size() ? cells[column[known]] : std::string(); };
    PlayerKey key{cell(kSide), cell(kNumber)};
    if (!IsSide(key.side))
      return Refuse(where + ": the side is not home or away");
    if (!IsPlayerNumber(key.number))
      return Refuse(where + ": the number " + std::string(kNotANumber));
    const auto start = ParseTime(cell(kStart)), end = ParseTime(cell(kEnd));
    if (!start)
      return Refuse(where + ": the start " + std::string(kNotATime));
    if (!end)
      return Refuse(where + ": the end " + std::string(kNotATime));
    if (*end <= *start)
      return Refuse(where + " ends at or before its start");
    Shift shift;
    shift.start_ms = GameTime(*start, offset_ms);
    shift.end_ms = GameTime(*end, offset_ms);
    if (shift.start_ms < 0 || shift.end_ms < 0)
      return Refuse(where + " is past a day of game time");
    if (const std::string confidence = cell(kConfidence); !confidence.empty()) {
      const auto share = ParseShare(confidence);
      if (!share)
        return Refuse(where + ": the confidence is not a number from 0 to 1");
      shift.confidence = *share;
    }
    if (const std::string inferred = cell(kInferred); !inferred.empty()) {
      if (inferred != "true" && inferred != "false" && inferred != "1" && inferred != "0")
        return Refuse(where + ": inferred is not true or false");
      shift.inferred = inferred == "true" || inferred == "1";
    }
    if (const std::string reads = cell(kReads); !reads.empty()) {
      shift.reads = ParseCount(reads);
      if (!shift.reads)
        return Refuse(where + ": reads is not a count");
    }
    if (const absl::Status added = AddShift(players, key, shift, where); !added.ok())
      return added;
  }
  return absl::OkStatus();
}

absl::Status ImportTimes(std::string_view text, int64_t offset_ms, const PlayerKey& key, Players* players) {
  for (const auto& [number, line] : Lines(text)) {
    const std::string where = "line " + std::to_string(number);
    std::vector<std::string_view> fields;
    for (size_t at = 0; at < line.size();) {
      while (at < line.size() && Blank(line[at]))
        ++at;
      const size_t begin = at;
      while (at < line.size() && !Blank(line[at]))
        ++at;
      if (at > begin)
        fields.push_back(line.substr(begin, at - begin));
    }
    const auto start = ParseTime(fields[0]), end = ParseTime(fields.back());
    if (fields.size() != 2 || !start || !end)
      return Refuse(where + " is not `START END`: two times written as [[H:]MM:]SS[.mmm], such as 00:12:10 00:12:55");
    if (*end <= *start)
      return Refuse(where + " ends at or before its start");
    Shift shift;
    shift.start_ms = GameTime(*start, offset_ms);
    shift.end_ms = GameTime(*end, offset_ms);
    if (shift.start_ms < 0 || shift.end_ms < 0)
      return Refuse(where + " is past a day of game time");
    if (const absl::Status added = AddShift(players, key, shift, where); !added.ok())
      return added;
  }
  return absl::OkStatus();
}

// Reads the document of a detector member by member. Every fault names the member of that document.
class Document {
 public:
  Document(const ImportRequest& request, int64_t offset_ms, ShiftList* list, Players* players)
      : request_(request), offset_ms_(offset_ms), list_(list), players_(players) {}

  absl::Status Read(const Node& document) {
    Fields top(document, "", &fault_);
    const std::string clock = top.Text("clock", 64);
    if (fault_.ok() && clock != (request_.clock == "archive" ? "archive_seconds" : "game_seconds"))
      return Refuse(
          clock == "archive_seconds" || clock == "game_seconds"
              ? "clock: the document's times are " + clock + ", and the import was told --clock " + request_.clock
              : "clock must be archive_seconds or game_seconds");
    const Node players = top.Array("players", 2 * kMaximumPlayersASide);
    for (size_t i = 0; i < players.Size() && fault_.ok(); ++i)
      ReadPlayer(players.Element(i), "players[" + std::to_string(i) + "]");
    const Node unnamed = top.ArrayIf("unnamed", kMaximumUnnamedRows);
    for (size_t i = 0; i < unnamed.Size() && fault_.ok(); ++i)
      ReadUnnamed(unnamed.Element(i), "unnamed[" + std::to_string(i) + "]");
    if (const Node play = top.ArrayIf("play", kMaximumPlayStretches)) {
      list_->play.emplace();
      for (size_t i = 0; i < play.Size() && fault_.ok(); ++i)
        list_->play->push_back(Pair(play.Element(i), "play[" + std::to_string(i) + "]"));
    }
    const Node periods = top.ArrayIf("periods", kMaximumPeriods);
    for (size_t i = 0; i < periods.Size() && fault_.ok(); ++i) {
      const Span span = Pair(periods.Element(i), "periods[" + std::to_string(i) + "]");
      list_->periods.push_back({static_cast<int64_t>(i) + 1, span.start_ms, span.end_ms});
    }
    if (list_->play || !list_->periods.empty())
      list_->play_source = "imported";
    if (const Node teams = top.ObjectIf("teams")) {
      for (const auto& [team, side] : Teams()) {
        const Node report = teams.Member(team);
        if (report && fault_.ok())
          ReadTeam(report, "teams." + team, side);
      }
    }
    return fault_;
  }

 private:
  // The teams the document may name with their sides: as the person stated them, or the two sides themselves.
  std::vector<std::pair<std::string, std::string>> Teams() const {
    if (!request_.teams.empty())
      return request_.teams;
    return {{"home", "home"}, {"away", "away"}};
  }
  // The side of a team's name; empty for a name that has none.
  std::string SideOf(const std::string& team) const {
    for (const auto& [name, side] : Teams())
      if (name == team)
        return side;
    return {};
  }
  std::string Side(Fields* fields) {
    const std::string side = SideOf(fields->Text("team", 64));
    if (fields->ok() && side.empty())
      fields->Fail("team", "names a team the import was given no side for");
    return side;
  }
  std::string Number(Fields* fields) {
    const std::string number = fields->Text("number", 64);
    if (fields->ok() && !IsPlayerNumber(number))
      fields->Fail("number", std::string(kNotANumber));
    return number;
  }
  // A time of the document as game time in milliseconds.
  int64_t Time(double seconds, const std::string& place) {
    const auto position = SecondsToMilliseconds(seconds);
    const int64_t time = position ? GameTime(*position, offset_ms_) : -1;
    if (fault_.ok() && !position)
      fault_ = Refuse(place + " is not a time in seconds, to the millisecond");
    if (fault_.ok() && time < 0)
      fault_ = Refuse(place + " is past a day of game time");
    return time;
  }
  // `start` and `end` of a row.
  Span Row(Fields* fields) {
    Span span;
    span.start_ms = Time(fields->Real("start", 0, 86400000), fields->Place("start"));
    span.end_ms = Time(fields->Real("end", 0, 86400000), fields->Place("end"));
    if (fields->ok() && span.end_ms <= span.start_ms)
      fields->Fail("end", "is at or before its start");
    return span;
  }
  // A stretch written as a list of two times.
  Span Pair(const Node& pair, const std::string& place) {
    Span span;
    if (!pair.IsArray() || pair.Size() != 2 || !pair.Element(0).IsNumber() || !pair.Element(1).IsNumber()) {
      if (fault_.ok())
        fault_ = Refuse(place + " must be two times: a start and an end");
      return span;
    }
    span.start_ms = Time(pair.Element(0).real(), place + "[0]");
    span.end_ms = Time(pair.Element(1).real(), place + "[1]");
    if (fault_.ok() && span.end_ms <= span.start_ms)
      fault_ = Refuse(place + "[1] is at or before its start");
    return span;
  }

  void ReadPlayer(const Node& node, const std::string& place) {
    Fields fields(node, place, &fault_);
    const PlayerKey key{Side(&fields), Number(&fields)};
    const Node shifts = fields.Array("shifts", kMaximumShiftsAPlayer);
    const Node candidates = fields.ArrayIf("candidates", kMaximumCandidatesAPlayer);
    if (!fault_.ok())
      return;
    if (players_->Has(key.side, key.number)) {
      fields.Fail("number", "is of a player the document already holds");
      return;
    }
    if (players_->CountOf(key.side) >= kMaximumPlayersASide) {
      fault_ =
          Refuse(place + " is of more players than a side may have (" + std::to_string(kMaximumPlayersASide) + ")");
      return;
    }
    // A player without a shift is listed too: the detector names every skater of the roster.
    Player* player = players_->Of(key.side, key.number);
    for (size_t i = 0; i < shifts.Size() && fault_.ok(); ++i) {
      Fields row(shifts.Element(i), place + ".shifts[" + std::to_string(i) + "]", &fault_);
      const Span span = Row(&row);
      Shift shift;
      shift.start_ms = span.start_ms;
      shift.end_ms = span.end_ms;
      shift.confidence = row.RealIf("confidence", 0, 1).value_or(1.0);
      shift.inferred = row.TruthIf("inferred").value_or(false);
      shift.reads = row.WholeIf("reads", 0, int64_t{1} << 40);
      shift.votes = row.RealIf("votes", 0, 16);
      shift.posterior = row.RealIf("posterior", 0, 1);
      player->shifts.push_back(shift);
    }
    for (size_t i = 0; i < candidates.Size() && fault_.ok(); ++i) {
      Fields row(candidates.Element(i), place + ".candidates[" + std::to_string(i) + "]", &fault_);
      const Span span = Row(&row);
      Candidate candidate;
      candidate.start_ms = span.start_ms;
      candidate.end_ms = span.end_ms;
      candidate.decoder = row.Text("decoder", 32);
      if (row.ok() && !IsDecoderName(candidate.decoder))
        row.Fail("decoder", "must name the decoder that showed it");
      candidate.confidence = row.Real("confidence", 0, 1);
      candidate.reads = row.WholeIf("reads", 0, int64_t{1} << 40);
      candidate.posterior = row.RealIf("posterior", 0, 1);
      player->candidates.push_back(candidate);
    }
  }

  void ReadUnnamed(const Node& node, const std::string& place) {
    Fields fields(node, place, &fault_);
    UnnamedRow row;
    // A row has a team, or it has none and a number.
    if (fields.Has("team"))
      row.side = Side(&fields);
    else
      row.number = Number(&fields);
    const Span span = Row(&fields);
    row.start_ms = span.start_ms;
    row.end_ms = span.end_ms;
    row.reads = fields.WholeIf("reads", 0, int64_t{1} << 40);
    row.empty_places = fields.WholeIf("slots", 1, 9);
    list_->unnamed.push_back(row);
  }

  std::vector<std::string> Numbers(Fields* fields, const char* name) {
    std::vector<std::string> numbers;
    const Node array = fields->ArrayIf(name, kMaximumReportedNumbers);
    for (size_t i = 0; i < array.Size() && fault_.ok(); ++i) {
      const std::string place = fields->Place(name) + "[" + std::to_string(i) + "]";
      const std::string number = json::TextElement(array, i, place, 64, &fault_);
      if (fault_.ok() && !IsPlayerNumber(number))
        fault_ = Refuse(place + " " + std::string(kNotANumber));
      numbers.push_back(number);
    }
    return numbers;
  }

  // What the detector says of one team beside its shifts.
  void ReadTeam(const Node& node, const std::string& place, const std::string& side) {
    Fields fields(node, place, &fault_);
    TeamReport report;
    report.decided_by = fields.TextIf("told_apart_by", 1024).value_or("");
    // One line a program wrote, as the list keeps it: no control character, 256 characters at most.
    size_t characters = 0;
    bool line = true;
    for (const char character : report.decided_by) {
      const unsigned char byte = static_cast<unsigned char>(character);
      line = line && byte >= 0x20 && byte != 0x7f;
      characters += (byte & 0xC0) != 0x80;
    }
    if (fault_.ok() && (!line || characters > kMaximumWarningCharacters))
      fields.Fail(
          "told_apart_by", "must be a line of at most " + std::to_string(kMaximumWarningCharacters) + " characters");
    const Node discovered = fields.ArrayIf("discovered_not_on_roster", kMaximumReportedNumbers);
    for (size_t i = 0; i < discovered.Size() && fault_.ok(); ++i) {
      Fields row(
          discovered.Element(i), fields.Place("discovered_not_on_roster") + "[" + std::to_string(i) + "]", &fault_);
      DiscoveredNumber number;
      number.number = Number(&row);
      number.looks = row.WholeIf("stock_looks", 0, int64_t{1} << 40);
      number.segments = row.WholeIf("segments_with_two_looks", 0, int64_t{1} << 40);
      number.explained = row.RealIf("explained_by_listed", 0, 1);
      report.discovered.push_back(number);
    }
    report.replaced = Numbers(&fields, "listed_but_replaced");
    report.never_read = Numbers(&fields, "never_read");
    // A goalie is never given a shift: it is listed as a player of that role, without any.
    for (const std::string& goalie : Numbers(&fields, "goalies_not_predicted")) {
      if (!fault_.ok())
        break;
      if (players_->Has(side, goalie)) {
        fields.Fail("goalies_not_predicted", "names a number the document gives shifts");
        break;
      }
      if (players_->CountOf(side) >= kMaximumPlayersASide) {
        fields.Fail("goalies_not_predicted", "makes more players than a side may have");
        break;
      }
      players_->Of(side, goalie)->role = "goalie";
    }
    (side == "home" ? list_->home : list_->away) = report;
  }

  const ImportRequest& request_;
  const int64_t offset_ms_;
  ShiftList* list_;
  Players* players_;
  absl::Status fault_;
};
} // namespace

absl::StatusOr<ShiftList> ImportShifts(const ImportRequest& request) {
  if (request.text.size() > kMaximumImportBytes)
    return Refuse("is larger than a file of shifts (" + std::to_string(kMaximumImportBytes) + " bytes at most)");
  ShiftList list;
  list.created_utc = request.created_utc;
  list.game_id = request.game_id;
  list.bounds = request.bounds.empty() ? (request.format == "times" ? "clip" : "stay") : request.bounds;
  if (list.bounds != "stay" && list.bounds != "clip")
    return Refuse("an interval is a stay or a clip");
  // The clock of the file's times. No start is assumed: an archive's is given, and game time needs none.
  int64_t offset_ms = 0;
  if (request.clock == "archive") {
    if (!request.archive || !request.archive->start_time_ms)
      return Refuse("times that are positions in an archive need that archive and its start");
    offset_ms = *request.archive->start_time_ms;
    list.source.archive = request.archive;
    list.clock.origin_ns = request.origin_ns ? *request.origin_ns : offset_ms * 1'000'000;
    list.clock.origin_source = request.origin_source;
  } else if (request.clock != "game" || request.archive) {
    return Refuse("the clock of an import is game time, or an archive's with that archive");
  }
  list.source.kind = "imported";
  list.source.format = request.format;
  list.source.sha256 = json::Sha256Hex(request.text);

  // The sides a document's teams were given: each team one side, each side one team.
  for (size_t i = 0; i < request.teams.size(); ++i) {
    if (request.teams[i].first.empty() || !IsSide(request.teams[i].second))
      return Refuse("a team is given the side home or away");
    for (size_t j = 0; j < i; ++j)
      if (request.teams[j].first == request.teams[i].first || request.teams[j].second == request.teams[i].second)
        return Refuse("each team is given one side, and each side one team");
  }

  Players players;
  absl::Status read;
  if (request.format == "table") {
    read = ImportTable(request.text, offset_ms, &players);
  } else if (request.format == "times") {
    if (!request.player || !IsSide(request.player->side) || !IsPlayerNumber(request.player->number))
      return Refuse("a list of times is one player's: the import names the player");
    read = ImportTimes(request.text, offset_ms, *request.player, &players);
  } else if (request.format == "list") {
    const auto document = json::Parse(request.text);
    if (!document.ok())
      return Refuse("is not JSON: " + std::string(document.status().message()));
    read = Document(request, offset_ms, &list, &players).Read(*document);
  } else {
    return Refuse("an import's format is table, times or list");
  }
  if (!read.ok())
    return read;
  list.players = players.Sorted();
  size_t shifts = 0;
  for (const Player& player : list.players)
    shifts += player.shifts.size();
  if (shifts == 0)
    return Refuse("holds no shift");
  // What a list's rules ask of a row's members was asked above, of the row where it stands in the file, and a
  // player's shifts and candidates are in a list's order because Sorted() put them there. What the list's rules
  // can still refuse is of the list as a whole: what the request gave it (the game's id, when it was made, the
  // archive and where the clock begins), and a period or a stretch of play that begins before the one before
  // it has ended.
  if (const absl::Status rules = ValidateShiftList(list); !rules.ok())
    return rules;
  return list;
}

} // namespace hm::shifts
