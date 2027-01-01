#include "hstream/src/libs/shifts/ShiftList.h"

#include <algorithm>
#include <cmath>
#include <set>

#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
using json::Fields;
using json::Node;

constexpr int64_t kDayNs = kMaximumTimeMs * 1'000'000;
// What a count may be at most: more than any run holds, and a whole number every reader of JSON keeps.
constexpr int64_t kMaximumCount = int64_t{1} << 40;
// What is read of a text before its own rule is asked: longer than any member may be.
constexpr size_t kMaximumTextBytes = 1024;
constexpr size_t kMaximumInputStartTimes = 64;
constexpr size_t kMaximumFirstChapters = 8;

bool Digit(char character) {
  return character >= '0' && character <= '9';
}
bool Small(char character) {
  return character >= 'a' && character <= 'z';
}

// A word a program wrote: a small letter, then small letters, digits, points, underscores and hyphens.
bool IsWord(std::string_view text, size_t maximum) {
  if (text.empty() || text.size() > maximum || !Small(text[0]))
    return false;
  for (const char character : text)
    if (!Small(character) && !Digit(character) && character != '.' && character != '_' && character != '-')
      return false;
  return true;
}

bool IsHash(std::string_view text) {
  if (text.size() != 64)
    return false;
  for (const char character : text)
    if (!Digit(character) && !(character >= 'a' && character <= 'f'))
      return false;
  return true;
}

// Whether a text is well-formed UTF-8: no overlong form, no half of a surrogate pair, nothing above U+10FFFF and
// no character cut short. A list is written as JSON, and a reader refuses a document whose strings hold other
// bytes before it reads a member of it: the JSON gate of common/JsonSyntax.cpp draws this line, and
// shift_documents_test holds the two to each other. So a text that is not UTF-8 has no place in a list. A
// game's id and an archive's name can be such a text: the one is a directory's name, the other a word of a
// command line.
bool IsUtf8(std::string_view text) {
  for (size_t at = 0; at < text.size();) {
    const unsigned char lead = static_cast<unsigned char>(text[at]);
    // How many bytes follow the first of a character, and what the first of them may be.
    size_t more = 0;
    unsigned char low = 0x80, high = 0xBF;
    if (lead >= 0xC2 && lead <= 0xDF) {
      more = 1;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      more = 2;
      low = lead == 0xE0 ? 0xA0 : 0x80;
      high = lead == 0xED ? 0x9F : 0xBF;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      more = 3;
      low = lead == 0xF0 ? 0x90 : 0x80;
      high = lead == 0xF4 ? 0x8F : 0xBF;
    } else if (lead >= 0x80) {
      return false;
    }
    if (text.size() - at <= more)
      return false;
    for (size_t i = 1; i <= more; ++i) {
      const unsigned char next = static_cast<unsigned char>(text[at + i]);
      if (next < low || next > high)
        return false;
      low = 0x80;
      high = 0xBF;
    }
    at += more + 1;
  }
  return true;
}

// A file's name in the game directory: no path, in UTF-8.
bool IsFileName(std::string_view text) {
  if (text.empty() || text.size() > 255 || text == "." || text == ".." || !IsUtf8(text))
    return false;
  for (const char character : text)
    if (character == '/' || static_cast<unsigned char>(character) < 0x20 || character == 0x7f)
      return false;
  return true;
}

// Text on one line: UTF-8, no control character, and at most so many characters, each of which UTF-8 holds in
// up to four bytes.
bool IsLine(std::string_view text, size_t maximum_characters) {
  if (!IsUtf8(text))
    return false;
  size_t characters = 0;
  for (const char character : text) {
    const unsigned char byte = static_cast<unsigned char>(character);
    if (byte < 0x20 || byte == 0x7f)
      return false;
    characters += (byte & 0xC0) != 0x80;
  }
  return characters <= maximum_characters;
}

// An identifier a run was given: letters, digits, points, underscores and hyphens.
bool IsIdentifier(std::string_view text, size_t maximum) {
  if (text.empty() || text.size() > maximum)
    return false;
  for (const char character : text)
    if (!Small(character) && !Digit(character) && !(character >= 'A' && character <= 'Z') && character != '.' &&
        character != '_' && character != '-')
      return false;
  return true;
}

// YYYY-MM-DDTHH:MM:SSZ.
bool IsUtcStamp(std::string_view text) {
  constexpr std::string_view shape = "dddd-dd-ddTdd:dd:ddZ";
  if (text.size() != shape.size())
    return false;
  for (size_t i = 0; i < shape.size(); ++i)
    if (shape[i] == 'd' ? !Digit(text[i]) : text[i] != shape[i])
      return false;
  return true;
}

std::string At(const std::string& place, size_t index) {
  return place + "[" + std::to_string(index) + "]";
}

// The rules, one fault kept: the first.
class Rules {
 public:
  absl::Status status() const {
    return fault_;
  }
  void Require(bool holds, const std::string& place, const std::string& what) {
    if (!holds && fault_.ok())
      fault_ = absl::InvalidArgumentError(place + " " + what);
  }
  // The rule of a free text: a line or a file's name, which neither is unless it is UTF-8. A text that is not
  // UTF-8 is said to be that, whatever else its member has to be: the person who gave it sees what to change.
  void Text(bool holds, const std::string& place, std::string_view text, const std::string& what) {
    Require(holds, place, IsUtf8(text) ? what : "must be UTF-8");
  }
  void Range(const std::string& place, int64_t value, int64_t low, int64_t high) {
    Require(
        value >= low && value <= high,
        place,
        "must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
  }
  void Range(const std::string& place, const std::optional<int64_t>& value, int64_t low, int64_t high) {
    if (value)
      Range(place, *value, low, high);
  }
  void Share(const std::string& place, double value, double high = 1.0) {
    Require(value >= 0 && value <= high, place, "must be a number from 0 to " + std::to_string(static_cast<int>(high)));
  }
  void Share(const std::string& place, const std::optional<double>& value, double high = 1.0) {
    if (value)
      Share(place, *value, high);
  }
  // A span of game time inside a day that has a length.
  void SpanOf(const std::string& place, int64_t start_ms, int64_t end_ms) {
    Range(place + ".start_ms", start_ms, 0, kMaximumTimeMs);
    Range(place + ".end_ms", end_ms, 0, kMaximumTimeMs);
    Require(start_ms < end_ms, place + ".end_ms", "must be after " + place + ".start_ms");
  }
  void Limit(const std::string& place, size_t size, size_t maximum) {
    Require(size <= maximum, place, "holds more than " + std::to_string(maximum) + " entries");
  }
  void Number(const std::string& place, const std::string& number) {
    Require(IsPlayerNumber(number), place, "must be a player's number: one or two digits, or u1 to u9");
  }
  void Side(const std::string& place, const std::string& side) {
    Require(IsSide(side), place, "must be home or away");
  }
  void Hash(const std::string& place, const std::string& hash) {
    Require(IsHash(hash), place, "must be a SHA-256 as 64 hexadecimal digits");
  }
  void File(const std::string& place, const std::string& name) {
    Text(IsFileName(name), place, name, "must be a file's name without a path");
  }

 private:
  absl::Status fault_;
};

void CheckClock(const Clock& clock, Rules* rules) {
  rules->Require(
      clock.origin_ns.has_value() == !clock.origin_source.empty(),
      "clock",
      "must have origin_ns and origin_source together or neither");
  rules->Range("clock.origin_ns", clock.origin_ns, 0, kDayNs);
  if (!clock.origin_source.empty())
    rules->Require(IsWord(clock.origin_source, 64), "clock.origin_source", "must name where the origin was read");
  if (clock.frame_rate) {
    rules->Range("clock.frame_rate[0]", clock.frame_rate->first, 1, 1'000'000);
    rules->Range("clock.frame_rate[1]", clock.frame_rate->second, 1, 1'000'000);
  }
  rules->Range("clock.left_offset_ns", clock.left_offset_ns, 0, kDayNs);
  rules->Range("clock.right_offset_ns", clock.right_offset_ns, 0, kDayNs);
  if (clock.input_start_times) {
    const std::string place = "clock.input_start_times";
    rules->Require(clock.input_start_times.IsObject(), place, "must be an object");
    const auto names = clock.input_start_times.Names();
    rules->Limit(place, names.size(), kMaximumInputStartTimes);
    for (size_t i = 0; i < names.size(); ++i) {
      const Node value = clock.input_start_times.Member(names[i]);
      // A member is named for a chapter, which a fault does not repeat.
      rules->Text(IsFileName(names[i]), place, names[i], "must name each start by its chapter's file name");
      rules->Text(
          (value.IsNumber() && std::isfinite(value.real())) || (value.IsText() && IsLine(value.text(), 64)),
          place,
          value.text(),
          "must give each start as a number or as a time's text");
    }
  }
  rules->Limit("clock.first_chapters", clock.first_chapters.size(), kMaximumFirstChapters);
  for (size_t i = 0; i < clock.first_chapters.size(); ++i)
    rules->File(At("clock.first_chapters", i), clock.first_chapters[i]);
}

void CheckArchive(const ArchiveRecord& archive, Rules* rules) {
  rules->File("source.archive.name", archive.name);
  if (!archive.route.empty())
    rules->Require(IsWord(archive.route, 32), "source.archive.route", "must be a route as an archive's name spells it");
  rules->Require(
      archive.pairing.empty() || archive.pairing == "name" || archive.pairing == "receipt" ||
          archive.pairing == "asserted",
      "source.archive.pairing",
      "must be name, receipt or asserted");
  rules->Range("source.archive.frames", archive.frames, 0, kMaximumCount);
  rules->Range("source.archive.size", archive.size, 0, int64_t{1} << 53);
  rules->Range("source.archive.start_time_ms", archive.start_time_ms, 0, kMaximumTimeMs);
  rules->Range("source.archive.width", archive.width, 1, 65536);
  rules->Range("source.archive.height", archive.height, 1, 65536);
}

void CheckSource(const Source& source, Rules* rules) {
  const bool detected = source.kind == "detected", imported = source.kind == "imported";
  rules->Require(detected || imported, "source.kind", "must be detected or imported");
  if (detected) {
    rules->File("source.database", source.database);
    rules->Require(IsIdentifier(source.run_id, 64), "source.run_id", "must be the run's identifier");
    rules->Text(
        source.started_utc.empty() || IsLine(source.started_utc, 32),
        "source.started_utc",
        source.started_utc,
        "must be a time's text");
    rules->Require(source.sample_count.has_value(), "source.sample_count", "is missing");
    rules->Range("source.sample_count", source.sample_count, 0, kMaximumCount);
    rules->Require(
        source.format.empty() && source.sha256.empty(), "source", "of a detected list has no format and no sha256");
  }
  if (imported) {
    rules->Require(IsWord(source.format, 32), "source.format", "must name the format that was imported");
    rules->Hash("source.sha256", source.sha256);
    rules->Require(
        source.database.empty() && source.run_id.empty() && source.started_utc.empty() && !source.sample_count &&
            !source.evidence && !source.generator,
        "source",
        "of an imported list names no run");
  }
  if (source.archive)
    CheckArchive(*source.archive, rules);
  if (source.evidence) {
    rules->File("source.evidence.name", source.evidence->name);
    rules->Hash("source.evidence.sha256", source.evidence->sha256);
    rules->Range("source.evidence.looks", source.evidence->looks, 0, kMaximumCount);
  }
  if (source.generator) {
    const Generator& generator = *source.generator;
    const auto line = [&](const char* name, const std::string& text) {
      rules->Text(
          IsLine(text, 128), std::string("source.generator.") + name, text, "must be a line of at most 128 characters");
    };
    line("revision", generator.revision);
    line("solver", generator.solver);
    line("play_model", generator.play_model);
    rules->Range("source.generator.scanner", generator.scanner, 0, kMaximumCount);
    if (!generator.parameters_sha256.empty())
      rules->Hash("source.generator.parameters_sha256", generator.parameters_sha256);
    if (!generator.roster_sha256.empty())
      rules->Hash("source.generator.roster_sha256", generator.roster_sha256);
  }
}

void CheckTeam(const std::string& place, const TeamReport& team, Rules* rules) {
  rules->Text(
      IsLine(team.decided_by, kMaximumWarningCharacters),
      place + ".decided_by",
      team.decided_by,
      "must be a line of at most " + std::to_string(kMaximumWarningCharacters) + " characters");
  rules->Range(place + ".matched_numbers", team.matched_numbers, 0, static_cast<int64_t>(kMaximumReportedNumbers));
  if (team.sweater_rgb)
    for (size_t i = 0; i < 3; ++i)
      rules->Range(At(place + ".sweater_rgb", i), (*team.sweater_rgb)[i], 0, 255);
  rules->Limit(place + ".discovered", team.discovered.size(), kMaximumReportedNumbers);
  for (size_t i = 0; i < team.discovered.size(); ++i) {
    const std::string row = At(place + ".discovered", i);
    rules->Number(row + ".number", team.discovered[i].number);
    rules->Range(row + ".looks", team.discovered[i].looks, 0, kMaximumCount);
    rules->Range(row + ".segments", team.discovered[i].segments, 0, kMaximumCount);
    rules->Share(row + ".explained", team.discovered[i].explained);
  }
  rules->Limit(place + ".replaced", team.replaced.size(), kMaximumReportedNumbers);
  for (size_t i = 0; i < team.replaced.size(); ++i)
    rules->Number(At(place + ".replaced", i), team.replaced[i]);
  rules->Limit(place + ".never_read", team.never_read.size(), kMaximumReportedNumbers);
  for (size_t i = 0; i < team.never_read.size(); ++i)
    rules->Number(At(place + ".never_read", i), team.never_read[i]);
}

void CheckPlayer(const std::string& place, const Player& player, Rules* rules) {
  rules->Side(place + ".side", player.side);
  rules->Number(place + ".number", player.number);
  rules->Require(
      player.role.empty() || player.role == "skater" || player.role == "goalie",
      place + ".role",
      "must be skater or goalie");
  rules->Limit(place + ".shifts", player.shifts.size(), kMaximumShiftsAPlayer);
  for (size_t i = 0; i < player.shifts.size(); ++i) {
    const Shift& shift = player.shifts[i];
    const std::string row = At(place + ".shifts", i);
    rules->SpanOf(row, shift.start_ms, shift.end_ms);
    rules->Require(
        i == 0 || player.shifts[i - 1].start_ms <= shift.start_ms,
        row + ".start_ms",
        "must not be before the shift before it");
    rules->Share(row + ".confidence", shift.confidence);
    rules->Range(row + ".reads", shift.reads, 0, kMaximumCount);
    rules->Share(row + ".votes", shift.votes, 16.0);
    rules->Share(row + ".posterior", shift.posterior);
    if (shift.best_look) {
      const Look& look = *shift.best_look;
      const std::string best = row + ".best_look";
      rules->Require(
          look.time_ms >= shift.start_ms && look.time_ms < shift.end_ms, best + ".time_ms", "must be inside its shift");
      rules->Range(best + ".sample_id", look.sample_id, 1, kMaximumCount);
      for (const auto& [name, box] : {std::pair{".box", look.box}, std::pair{".archive_box", look.archive_box}}) {
        for (size_t side = 0; side < 2; ++side)
          rules->Range(At(best + name, side), box[side], -1'000'000, 1'000'000);
        for (size_t side = 2; side < 4; ++side)
          rules->Range(At(best + name, side), box[side], 1, 1'000'000);
      }
      rules->Require(
          !look.text.empty() && look.text.size() <= 2 && Digit(look.text[0]) && Digit(look.text.back()),
          best + ".text",
          "must be the one or two digits that were read");
      rules->Share(best + ".confidence", look.confidence);
    }
  }
  rules->Limit(place + ".candidates", player.candidates.size(), kMaximumCandidatesAPlayer);
  for (size_t i = 0; i < player.candidates.size(); ++i) {
    const Candidate& candidate = player.candidates[i];
    const std::string row = At(place + ".candidates", i);
    rules->SpanOf(row, candidate.start_ms, candidate.end_ms);
    rules->Require(
        i == 0 || player.candidates[i - 1].start_ms <= candidate.start_ms,
        row + ".start_ms",
        "must not be before the candidate before it");
    rules->Require(IsWord(candidate.decoder, 32), row + ".decoder", "must name the decoder that showed it");
    rules->Share(row + ".confidence", candidate.confidence);
    rules->Range(row + ".reads", candidate.reads, 0, kMaximumCount);
    rules->Share(row + ".posterior", candidate.posterior);
  }
}

// What the text of a list holds beyond what its rules ask: the reads below answer a zero for a member that
// is not what it should be and keep the fault.
std::array<int64_t, 4> Box(Fields* fields, const char* name, absl::Status* fault) {
  std::array<int64_t, 4> box{};
  const Node array = fields->Array(name, 4);
  if (fields->ok() && array.Size() != 4)
    fields->Fail(name, "must be a box: left, top, width, height");
  for (size_t i = 0; i < 4 && fields->ok(); ++i)
    box[i] = json::WholeElement(array, i, At(fields->Place(name), i), INT64_MIN, INT64_MAX, fault);
  return box;
}

Shift ReadShift(const Node& node, const std::string& place, absl::Status* fault) {
  Fields fields(node, place, fault);
  Shift shift;
  shift.start_ms = fields.Whole("start_ms", INT64_MIN, INT64_MAX);
  shift.end_ms = fields.Whole("end_ms", INT64_MIN, INT64_MAX);
  shift.confidence = fields.Real("confidence", 0, 1);
  shift.inferred = fields.Truth("inferred");
  shift.reads = fields.WholeIf("reads", INT64_MIN, INT64_MAX);
  shift.votes = fields.RealIf("votes", 0, 16);
  shift.posterior = fields.RealIf("posterior", 0, 1);
  if (const Node best = fields.ObjectIf("best_look")) {
    Fields look(best, fields.Place("best_look"), fault);
    Look read;
    read.time_ms = look.Whole("time_ms", INT64_MIN, INT64_MAX);
    read.sample_id = look.Whole("sample_id", INT64_MIN, INT64_MAX);
    read.box = Box(&look, "box", fault);
    read.archive_box = Box(&look, "archive_box", fault);
    read.text = look.Text("text", kMaximumTextBytes);
    read.confidence = look.Real("confidence", 0, 1);
    shift.best_look = read;
  }
  return shift;
}

Candidate ReadCandidate(const Node& node, const std::string& place, absl::Status* fault) {
  Fields fields(node, place, fault);
  Candidate candidate;
  candidate.start_ms = fields.Whole("start_ms", INT64_MIN, INT64_MAX);
  candidate.end_ms = fields.Whole("end_ms", INT64_MIN, INT64_MAX);
  candidate.decoder = fields.Text("decoder", kMaximumTextBytes);
  candidate.confidence = fields.Real("confidence", 0, 1);
  candidate.reads = fields.WholeIf("reads", INT64_MIN, INT64_MAX);
  candidate.posterior = fields.RealIf("posterior", 0, 1);
  return candidate;
}

std::vector<std::string> ReadTexts(Fields* fields, const char* name, size_t maximum, absl::Status* fault) {
  std::vector<std::string> texts;
  const Node array = fields->ArrayIf(name, maximum);
  for (size_t i = 0; i < array.Size() && fault->ok(); ++i)
    texts.push_back(json::TextElement(array, i, At(fields->Place(name), i), kMaximumTextBytes, fault));
  return texts;
}

TeamReport ReadTeam(const Node& node, const std::string& place, absl::Status* fault) {
  Fields fields(node, place, fault);
  TeamReport team;
  team.decided_by = fields.TextIf("decided_by", kMaximumTextBytes).value_or("");
  team.matched_numbers = fields.WholeIf("matched_numbers", INT64_MIN, INT64_MAX);
  if (const Node colour = fields.ArrayIf("sweater_rgb", 3)) {
    if (fields.ok() && colour.Size() != 3)
      fields.Fail("sweater_rgb", "must be three numbers: red, green, blue");
    std::array<int64_t, 3> rgb{};
    for (size_t i = 0; i < 3 && fields.ok(); ++i)
      rgb[i] = json::WholeElement(colour, i, At(fields.Place("sweater_rgb"), i), INT64_MIN, INT64_MAX, fault);
    team.sweater_rgb = rgb;
  }
  const Node discovered = fields.ArrayIf("discovered", kMaximumReportedNumbers);
  for (size_t i = 0; i < discovered.Size() && fault->ok(); ++i) {
    Fields row(discovered.Element(i), At(fields.Place("discovered"), i), fault);
    DiscoveredNumber number;
    number.number = row.Text("number", kMaximumTextBytes);
    number.looks = row.WholeIf("looks", INT64_MIN, INT64_MAX);
    number.segments = row.WholeIf("segments", INT64_MIN, INT64_MAX);
    number.explained = row.RealIf("explained", 0, 1);
    team.discovered.push_back(number);
  }
  team.replaced = ReadTexts(&fields, "replaced", kMaximumReportedNumbers, fault);
  team.never_read = ReadTexts(&fields, "never_read", kMaximumReportedNumbers, fault);
  return team;
}

void SetIf(Node* object, const char* name, const std::optional<int64_t>& value) {
  if (value)
    object->Set(name, Node::Whole(*value));
}
void SetIf(Node* object, const char* name, const std::optional<double>& value) {
  if (value)
    object->Set(name, Node::Confidence(*value));
}
void SetIf(Node* object, const char* name, const std::string& text) {
  if (!text.empty())
    object->Set(name, Node::Text(text));
}
Node Numbers(const int64_t* values, size_t count) {
  Node array = Node::Array();
  for (size_t i = 0; i < count; ++i)
    array.Add(Node::Whole(values[i]));
  return array;
}
Node Texts(const std::vector<std::string>& texts) {
  Node array = Node::Array();
  for (const std::string& text : texts)
    array.Add(Node::Text(text));
  return array;
}

Node BuildTeam(const TeamReport& team) {
  Node object = Node::Object();
  SetIf(&object, "decided_by", team.decided_by);
  SetIf(&object, "matched_numbers", team.matched_numbers);
  if (team.sweater_rgb)
    object.Set("sweater_rgb", Numbers(team.sweater_rgb->data(), 3));
  if (!team.discovered.empty()) {
    Node rows = Node::Array();
    for (const DiscoveredNumber& number : team.discovered) {
      Node row = Node::Object();
      row.Set("number", Node::Text(number.number));
      SetIf(&row, "looks", number.looks);
      SetIf(&row, "segments", number.segments);
      SetIf(&row, "explained", number.explained);
      rows.Add(row);
    }
    object.Set("discovered", rows);
  }
  if (!team.replaced.empty())
    object.Set("replaced", Texts(team.replaced));
  if (!team.never_read.empty())
    object.Set("never_read", Texts(team.never_read));
  return object;
}

Node BuildList(const ShiftList& list) {
  Node root = Node::Object();
  root.Set("schema", Node::Text(kShiftListSchema));
  root.Set("created_utc", Node::Text(list.created_utc));
  root.Set("game_id", Node::Text(list.game_id));
  root.Set("bounds", Node::Text(list.bounds));

  Node clock = Node::Object();
  SetIf(&clock, "origin_ns", list.clock.origin_ns);
  SetIf(&clock, "origin_source", list.clock.origin_source);
  if (list.clock.frame_rate) {
    const int64_t rate[] = {list.clock.frame_rate->first, list.clock.frame_rate->second};
    clock.Set("frame_rate", Numbers(rate, 2));
  }
  SetIf(&clock, "left_offset_ns", list.clock.left_offset_ns);
  SetIf(&clock, "right_offset_ns", list.clock.right_offset_ns);
  if (list.clock.input_start_times)
    clock.Set("input_start_times", list.clock.input_start_times);
  if (!list.clock.first_chapters.empty())
    clock.Set("first_chapters", Texts(list.clock.first_chapters));
  // A list whose clock says nothing has none: an import that was given game times and no archive.
  if (!clock.Names().empty())
    root.Set("clock", clock);

  Node source = Node::Object();
  source.Set("kind", Node::Text(list.source.kind));
  SetIf(&source, "format", list.source.format);
  SetIf(&source, "sha256", list.source.sha256);
  SetIf(&source, "database", list.source.database);
  SetIf(&source, "run_id", list.source.run_id);
  SetIf(&source, "started_utc", list.source.started_utc);
  SetIf(&source, "sample_count", list.source.sample_count);
  if (list.source.archive) {
    const ArchiveRecord& record = *list.source.archive;
    Node archive = Node::Object();
    archive.Set("name", Node::Text(record.name));
    SetIf(&archive, "route", record.route);
    SetIf(&archive, "pairing", record.pairing);
    SetIf(&archive, "frames", record.frames);
    SetIf(&archive, "size", record.size);
    SetIf(&archive, "start_time_ms", record.start_time_ms);
    SetIf(&archive, "width", record.width);
    SetIf(&archive, "height", record.height);
    source.Set("archive", archive);
  }
  if (list.source.evidence) {
    Node evidence = Node::Object();
    evidence.Set("name", Node::Text(list.source.evidence->name));
    evidence.Set("sha256", Node::Text(list.source.evidence->sha256));
    evidence.Set("looks", Node::Whole(list.source.evidence->looks));
    source.Set("evidence", evidence);
  }
  if (list.source.generator) {
    const Generator& made = *list.source.generator;
    Node generator = Node::Object();
    generator.Set("revision", Node::Text(made.revision));
    SetIf(&generator, "scanner", made.scanner);
    generator.Set("solver", Node::Text(made.solver));
    generator.Set("play_model", Node::Text(made.play_model));
    SetIf(&generator, "parameters_sha256", made.parameters_sha256);
    SetIf(&generator, "roster_sha256", made.roster_sha256);
    source.Set("generator", generator);
  }
  root.Set("source", source);

  if (list.home || list.away) {
    Node teams = Node::Object();
    if (list.home)
      teams.Set("home", BuildTeam(*list.home));
    if (list.away)
      teams.Set("away", BuildTeam(*list.away));
    root.Set("teams", teams);
  }
  SetIf(&root, "play_source", list.play_source);
  if (!list.periods.empty()) {
    Node periods = Node::Array();
    for (const Period& period : list.periods) {
      Node row = Node::Object();
      row.Set("number", Node::Whole(period.number));
      row.Set("start_ms", Node::Whole(period.start_ms));
      row.Set("end_ms", Node::Whole(period.end_ms));
      periods.Add(row);
    }
    root.Set("periods", periods);
  }
  if (list.play) {
    Node play = Node::Array();
    for (const Span& stretch : *list.play) {
      const int64_t pair[] = {stretch.start_ms, stretch.end_ms};
      play.Add(Numbers(pair, 2));
    }
    root.Set("play", play);
  }

  Node players = Node::Array();
  for (const Player& player : list.players) {
    Node row = Node::Object();
    row.Set("side", Node::Text(player.side));
    row.Set("number", Node::Text(player.number));
    SetIf(&row, "role", player.role);
    Node shifts = Node::Array();
    for (const Shift& shift : player.shifts) {
      Node entry = Node::Object();
      entry.Set("start_ms", Node::Whole(shift.start_ms));
      entry.Set("end_ms", Node::Whole(shift.end_ms));
      entry.Set("confidence", Node::Confidence(shift.confidence));
      entry.Set("inferred", Node::Truth(shift.inferred));
      SetIf(&entry, "reads", shift.reads);
      SetIf(&entry, "votes", shift.votes);
      SetIf(&entry, "posterior", shift.posterior);
      if (shift.best_look) {
        Node look = Node::Object();
        look.Set("time_ms", Node::Whole(shift.best_look->time_ms));
        look.Set("sample_id", Node::Whole(shift.best_look->sample_id));
        look.Set("box", Numbers(shift.best_look->box.data(), 4));
        look.Set("archive_box", Numbers(shift.best_look->archive_box.data(), 4));
        look.Set("text", Node::Text(shift.best_look->text));
        look.Set("confidence", Node::Confidence(shift.best_look->confidence));
        entry.Set("best_look", look);
      }
      shifts.Add(entry);
    }
    row.Set("shifts", shifts);
    if (!player.candidates.empty()) {
      Node candidates = Node::Array();
      for (const Candidate& candidate : player.candidates) {
        Node entry = Node::Object();
        entry.Set("start_ms", Node::Whole(candidate.start_ms));
        entry.Set("end_ms", Node::Whole(candidate.end_ms));
        entry.Set("decoder", Node::Text(candidate.decoder));
        entry.Set("confidence", Node::Confidence(candidate.confidence));
        SetIf(&entry, "reads", candidate.reads);
        SetIf(&entry, "posterior", candidate.posterior);
        candidates.Add(entry);
      }
      row.Set("candidates", candidates);
    }
    players.Add(row);
  }
  root.Set("players", players);

  if (!list.unnamed.empty()) {
    Node unnamed = Node::Array();
    for (const UnnamedRow& stretch : list.unnamed) {
      Node row = Node::Object();
      SetIf(&row, "side", stretch.side);
      SetIf(&row, "number", stretch.number);
      row.Set("start_ms", Node::Whole(stretch.start_ms));
      row.Set("end_ms", Node::Whole(stretch.end_ms));
      SetIf(&row, "reads", stretch.reads);
      SetIf(&row, "slots", stretch.empty_places);
      unnamed.Add(row);
    }
    root.Set("unnamed", unnamed);
  }
  if (!list.off_roster.empty()) {
    Node off_roster = Node::Array();
    for (const OffRosterRow& number : list.off_roster) {
      Node row = Node::Object();
      row.Set("number", Node::Text(number.number));
      SetIf(&row, "side", number.side);
      row.Set("reads", Node::Whole(number.reads));
      off_roster.Add(row);
    }
    root.Set("off_roster", off_roster);
  }
  if (!list.warnings.empty())
    root.Set("warnings", Texts(list.warnings));
  return root;
}

// What is said of a schema this build does not read. The schema's own text is repeated only where it is a
// schema's name: letters, digits and hyphens.
std::string OtherSchema(const Node& document) {
  const Node schema = document.Member("schema");
  const std::string reads = std::string("this build reads ") + kShiftListSchema;
  if (!schema.IsText())
    return "is not a shift list: it has no schema, and " + reads;
  const std::string name = schema.text();
  bool plain = !name.empty() && name.size() <= 64;
  for (const char character : name)
    plain = plain && (Small(character) || Digit(character) || character == '-');
  return plain ? "is not a shift list this build reads: its schema is " + name + ", and " + reads
               : "is not a shift list: its schema is no schema's name, and " + reads;
}
} // namespace

bool IsSide(std::string_view text) {
  return text == "home" || text == "away";
}

bool IsPlayerNumber(std::string_view text) {
  if (text.size() == 2 && text[0] == 'u')
    return text[1] >= '1' && text[1] <= '9';
  return (text.size() == 1 || text.size() == 2) && Digit(text[0]) && Digit(text.back());
}

std::optional<PlayerKey> ParsePlayerKey(std::string_view text) {
  const size_t colon = text.find(':');
  if (colon == std::string_view::npos)
    return std::nullopt;
  PlayerKey key{std::string(text.substr(0, colon)), std::string(text.substr(colon + 1))};
  if (!IsSide(key.side) || !IsPlayerNumber(key.number))
    return std::nullopt;
  return key;
}

absl::Status ValidateShiftList(const ShiftList& list) {
  Rules rules;
  rules.Require(IsUtcStamp(list.created_utc), "created_utc", "must be a time written YYYY-MM-DDTHH:MM:SSZ");
  rules.Text(
      !list.game_id.empty() && list.game_id.size() <= 255 && IsLine(list.game_id, 255),
      "game_id",
      list.game_id,
      "must be the game's id: a line of at most 255 bytes");
  rules.Require(list.bounds == "stay" || list.bounds == "clip", "bounds", "must be stay or clip");
  CheckClock(list.clock, &rules);
  CheckSource(list.source, &rules);
  if (list.home)
    CheckTeam("teams.home", *list.home, &rules);
  if (list.away)
    CheckTeam("teams.away", *list.away, &rules);

  const bool carries_play = list.play.has_value() || !list.periods.empty();
  rules.Require(
      carries_play ? IsWord(list.play_source, 32) : list.play_source.empty(),
      "play_source",
      carries_play ? "must name where the play and the periods come from"
                   : "belongs to a list that carries play or periods");
  rules.Limit("periods", list.periods.size(), kMaximumPeriods);
  for (size_t i = 0; i < list.periods.size(); ++i) {
    const Period& period = list.periods[i];
    const std::string row = At("periods", i);
    rules.Range(row + ".number", period.number, 1, 99);
    rules.SpanOf(row, period.start_ms, period.end_ms);
    if (i > 0) {
      rules.Require(
          list.periods[i - 1].number < period.number, row + ".number", "must be above the period's before it");
      rules.Require(
          list.periods[i - 1].end_ms <= period.start_ms,
          row + ".start_ms",
          "must not be before the end of the period before it");
    }
  }
  if (list.play) {
    rules.Limit("play", list.play->size(), kMaximumPlayStretches);
    for (size_t i = 0; i < list.play->size(); ++i) {
      const Span& stretch = (*list.play)[i];
      const std::string row = At("play", i);
      rules.Range(row + "[0]", stretch.start_ms, 0, kMaximumTimeMs);
      rules.Range(row + "[1]", stretch.end_ms, 0, kMaximumTimeMs);
      rules.Require(stretch.start_ms < stretch.end_ms, row + "[1]", "must be after " + row + "[0]");
      rules.Require(
          i == 0 || (*list.play)[i - 1].end_ms <= stretch.start_ms,
          row + "[0]",
          "must not be before the end of the stretch before it");
    }
  }

  size_t home = 0, away = 0;
  std::set<std::pair<std::string, std::string>> keys;
  for (size_t i = 0; i < list.players.size(); ++i) {
    const Player& player = list.players[i];
    const std::string row = At("players", i);
    CheckPlayer(row, player, &rules);
    rules.Require(keys.emplace(player.side, player.number).second, row, "is a player the list already holds");
    home += player.side == "home";
    away += player.side == "away";
  }
  rules.Require(
      home <= kMaximumPlayersASide && away <= kMaximumPlayersASide,
      "players",
      "holds more than " + std::to_string(kMaximumPlayersASide) + " players of one side");

  rules.Limit("unnamed", list.unnamed.size(), kMaximumUnnamedRows);
  for (size_t i = 0; i < list.unnamed.size(); ++i) {
    const UnnamedRow& stretch = list.unnamed[i];
    const std::string row = At("unnamed", i);
    rules.Require(stretch.side.empty() != stretch.number.empty(), row, "must have a side, or no side and a number");
    if (!stretch.side.empty())
      rules.Side(row + ".side", stretch.side);
    if (!stretch.number.empty())
      rules.Number(row + ".number", stretch.number);
    rules.SpanOf(row, stretch.start_ms, stretch.end_ms);
    rules.Range(row + ".reads", stretch.reads, 0, kMaximumCount);
    rules.Range(row + ".slots", stretch.empty_places, 1, 9);
  }
  rules.Limit("off_roster", list.off_roster.size(), kMaximumOffRosterRows);
  for (size_t i = 0; i < list.off_roster.size(); ++i) {
    const OffRosterRow& number = list.off_roster[i];
    const std::string row = At("off_roster", i);
    rules.Number(row + ".number", number.number);
    if (!number.side.empty())
      rules.Side(row + ".side", number.side);
    rules.Range(row + ".reads", number.reads, 0, kMaximumCount);
  }
  rules.Limit("warnings", list.warnings.size(), kMaximumWarnings);
  for (size_t i = 0; i < list.warnings.size(); ++i)
    rules.Text(
        !list.warnings[i].empty() && IsLine(list.warnings[i], kMaximumWarningCharacters),
        At("warnings", i),
        list.warnings[i],
        "must be a line of at most " + std::to_string(kMaximumWarningCharacters) + " characters");
  return rules.status();
}

absl::StatusOr<ShiftList> ParseShiftList(std::string_view text) {
  if (text.size() > kMaximumShiftListBytes)
    return absl::InvalidArgumentError(
        "is larger than a shift list (" + std::to_string(kMaximumShiftListBytes) + " bytes at most)");
  const auto document = json::Parse(text);
  if (!document.ok())
    return absl::DataLossError("is not JSON: " + std::string(document.status().message()));
  if (!document->IsObject())
    return absl::InvalidArgumentError("is not a shift list: it is not an object");
  if (const Node schema = document->Member("schema"); !schema.IsText() || schema.text() != kShiftListSchema)
    return absl::InvalidArgumentError(OtherSchema(*document));

  absl::Status fault;
  Fields top(*document, "", &fault);
  ShiftList list;
  list.created_utc = top.Text("created_utc", kMaximumTextBytes);
  list.game_id = top.Text("game_id", kMaximumTextBytes);
  list.bounds = top.Text("bounds", kMaximumTextBytes);

  if (const Node node = top.ObjectIf("clock")) {
    Fields clock(node, "clock", &fault);
    list.clock.origin_ns = clock.WholeIf("origin_ns", INT64_MIN, INT64_MAX);
    list.clock.origin_source = clock.TextIf("origin_source", kMaximumTextBytes).value_or("");
    if (const Node rate = clock.ArrayIf("frame_rate", 2)) {
      if (clock.ok() && rate.Size() != 2)
        clock.Fail("frame_rate", "must be two whole numbers: frames and seconds");
      const int64_t frames = json::WholeElement(rate, 0, "clock.frame_rate[0]", INT64_MIN, INT64_MAX, &fault);
      const int64_t seconds = json::WholeElement(rate, 1, "clock.frame_rate[1]", INT64_MIN, INT64_MAX, &fault);
      list.clock.frame_rate = std::pair{frames, seconds};
    }
    list.clock.left_offset_ns = clock.WholeIf("left_offset_ns", INT64_MIN, INT64_MAX);
    list.clock.right_offset_ns = clock.WholeIf("right_offset_ns", INT64_MIN, INT64_MAX);
    list.clock.input_start_times = clock.ObjectIf("input_start_times");
    list.clock.first_chapters = ReadTexts(&clock, "first_chapters", kMaximumFirstChapters, &fault);
  }
  {
    Fields source(top.Object("source"), "source", &fault);
    list.source.kind = source.Text("kind", kMaximumTextBytes);
    list.source.format = source.TextIf("format", kMaximumTextBytes).value_or("");
    list.source.sha256 = source.TextIf("sha256", kMaximumTextBytes).value_or("");
    list.source.database = source.TextIf("database", kMaximumTextBytes).value_or("");
    list.source.run_id = source.TextIf("run_id", kMaximumTextBytes).value_or("");
    list.source.started_utc = source.TextIf("started_utc", kMaximumTextBytes).value_or("");
    list.source.sample_count = source.WholeIf("sample_count", INT64_MIN, INT64_MAX);
    if (const Node node = source.ObjectIf("archive")) {
      Fields archive(node, "source.archive", &fault);
      ArchiveRecord record;
      record.name = archive.Text("name", kMaximumTextBytes);
      record.route = archive.TextIf("route", kMaximumTextBytes).value_or("");
      record.pairing = archive.TextIf("pairing", kMaximumTextBytes).value_or("");
      record.frames = archive.WholeIf("frames", INT64_MIN, INT64_MAX);
      record.size = archive.WholeIf("size", INT64_MIN, INT64_MAX);
      record.start_time_ms = archive.WholeIf("start_time_ms", INT64_MIN, INT64_MAX);
      record.width = archive.WholeIf("width", INT64_MIN, INT64_MAX);
      record.height = archive.WholeIf("height", INT64_MIN, INT64_MAX);
      list.source.archive = record;
    }
    if (const Node node = source.ObjectIf("evidence")) {
      Fields evidence(node, "source.evidence", &fault);
      EvidenceRecord record;
      record.name = evidence.Text("name", kMaximumTextBytes);
      record.sha256 = evidence.Text("sha256", kMaximumTextBytes);
      record.looks = evidence.Whole("looks", INT64_MIN, INT64_MAX);
      list.source.evidence = record;
    }
    if (const Node node = source.ObjectIf("generator")) {
      Fields generator(node, "source.generator", &fault);
      Generator made;
      made.revision = generator.Text("revision", kMaximumTextBytes);
      made.scanner = generator.WholeIf("scanner", INT64_MIN, INT64_MAX);
      made.solver = generator.Text("solver", kMaximumTextBytes);
      made.play_model = generator.Text("play_model", kMaximumTextBytes);
      made.parameters_sha256 = generator.TextIf("parameters_sha256", kMaximumTextBytes).value_or("");
      made.roster_sha256 = generator.TextIf("roster_sha256", kMaximumTextBytes).value_or("");
      list.source.generator = made;
    }
  }
  if (const Node teams = top.ObjectIf("teams")) {
    Fields sides(teams, "teams", &fault);
    if (const Node home = sides.ObjectIf("home"))
      list.home = ReadTeam(home, "teams.home", &fault);
    if (const Node away = sides.ObjectIf("away"))
      list.away = ReadTeam(away, "teams.away", &fault);
  }
  list.play_source = top.TextIf("play_source", kMaximumTextBytes).value_or("");
  const Node periods = top.ArrayIf("periods", kMaximumPeriods);
  for (size_t i = 0; i < periods.Size() && fault.ok(); ++i) {
    Fields row(periods.Element(i), At("periods", i), &fault);
    Period period;
    period.number = row.Whole("number", INT64_MIN, INT64_MAX);
    period.start_ms = row.Whole("start_ms", INT64_MIN, INT64_MAX);
    period.end_ms = row.Whole("end_ms", INT64_MIN, INT64_MAX);
    list.periods.push_back(period);
  }
  if (const Node play = top.ArrayIf("play", kMaximumPlayStretches)) {
    list.play.emplace();
    for (size_t i = 0; i < play.Size() && fault.ok(); ++i) {
      const Node pair = play.Element(i);
      const std::string row = At("play", i);
      if (!pair.IsArray() || pair.Size() != 2) {
        fault = absl::InvalidArgumentError(row + " must be a stretch of play: its start and its end");
        break;
      }
      Span stretch;
      stretch.start_ms = json::WholeElement(pair, 0, row + "[0]", INT64_MIN, INT64_MAX, &fault);
      stretch.end_ms = json::WholeElement(pair, 1, row + "[1]", INT64_MIN, INT64_MAX, &fault);
      list.play->push_back(stretch);
    }
  }
  const Node players = top.Array("players", 2 * kMaximumPlayersASide);
  for (size_t i = 0; i < players.Size() && fault.ok(); ++i) {
    const std::string place = At("players", i);
    Fields row(players.Element(i), place, &fault);
    Player player;
    player.side = row.Text("side", kMaximumTextBytes);
    player.number = row.Text("number", kMaximumTextBytes);
    player.role = row.TextIf("role", kMaximumTextBytes).value_or("");
    const Node shifts = row.Array("shifts", kMaximumShiftsAPlayer);
    for (size_t j = 0; j < shifts.Size() && fault.ok(); ++j)
      player.shifts.push_back(ReadShift(shifts.Element(j), At(place + ".shifts", j), &fault));
    const Node candidates = row.ArrayIf("candidates", kMaximumCandidatesAPlayer);
    for (size_t j = 0; j < candidates.Size() && fault.ok(); ++j)
      player.candidates.push_back(ReadCandidate(candidates.Element(j), At(place + ".candidates", j), &fault));
    list.players.push_back(std::move(player));
  }
  const Node unnamed = top.ArrayIf("unnamed", kMaximumUnnamedRows);
  for (size_t i = 0; i < unnamed.Size() && fault.ok(); ++i) {
    Fields row(unnamed.Element(i), At("unnamed", i), &fault);
    UnnamedRow stretch;
    stretch.side = row.TextIf("side", kMaximumTextBytes).value_or("");
    stretch.number = row.TextIf("number", kMaximumTextBytes).value_or("");
    stretch.start_ms = row.Whole("start_ms", INT64_MIN, INT64_MAX);
    stretch.end_ms = row.Whole("end_ms", INT64_MIN, INT64_MAX);
    stretch.reads = row.WholeIf("reads", INT64_MIN, INT64_MAX);
    stretch.empty_places = row.WholeIf("slots", INT64_MIN, INT64_MAX);
    list.unnamed.push_back(stretch);
  }
  const Node off_roster = top.ArrayIf("off_roster", kMaximumOffRosterRows);
  for (size_t i = 0; i < off_roster.Size() && fault.ok(); ++i) {
    Fields row(off_roster.Element(i), At("off_roster", i), &fault);
    OffRosterRow number;
    number.number = row.Text("number", kMaximumTextBytes);
    number.side = row.TextIf("side", kMaximumTextBytes).value_or("");
    number.reads = row.Whole("reads", INT64_MIN, INT64_MAX);
    list.off_roster.push_back(number);
  }
  list.warnings = ReadTexts(&top, "warnings", kMaximumWarnings, &fault);
  if (!fault.ok())
    return fault;
  if (const absl::Status rules = ValidateShiftList(list); !rules.ok())
    return rules;
  return list;
}

absl::StatusOr<ShiftList> ReadShiftList(const std::filesystem::path& path) {
  const auto text = json::ReadFile(path, kMaximumShiftListBytes, "a shift list");
  if (!text.ok())
    return text.status();
  auto list = ParseShiftList(*text);
  if (!list.ok())
    return absl::Status(list.status().code(), path.string() + ": " + std::string(list.status().message()));
  return list;
}

absl::StatusOr<std::string> PrintShiftList(const ShiftList& list) {
  if (const absl::Status rules = ValidateShiftList(list); !rules.ok())
    return rules;
  std::string text = json::Print(BuildList(list));
  if (text.size() > kMaximumShiftListBytes)
    return absl::InvalidArgumentError(
        "the list is larger than a shift list may be (" + std::to_string(kMaximumShiftListBytes) + " bytes at most)");
  return text;
}

int64_t CoveredMilliseconds(std::vector<Span> spans) {
  std::sort(
      spans.begin(), spans.end(), [](const Span& left, const Span& right) { return left.start_ms < right.start_ms; });
  int64_t covered = 0, reached = INT64_MIN;
  for (const Span& span : spans) {
    const int64_t from = std::max(span.start_ms, reached);
    if (span.end_ms > from)
      covered += span.end_ms - from;
    reached = std::max(reached, span.end_ms);
  }
  return covered;
}

int64_t PlayedMilliseconds(std::vector<Span> spans, const std::vector<Span>& play) {
  // What the spans share with each stretch, the stretch's own time counted once however many spans cover it.
  std::vector<Span> shared;
  for (const Span& span : spans)
    for (const Span& stretch : play) {
      const int64_t from = std::max(span.start_ms, stretch.start_ms), to = std::min(span.end_ms, stretch.end_ms);
      if (to > from)
        shared.push_back({from, to});
    }
  return CoveredMilliseconds(std::move(shared));
}

} // namespace hm::shifts
