#include "hstream/src/libs/shifts/ShiftCorrections.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
using namespace grammar;
using json::Fields;
using json::Node;

// What a count may be at most: a whole number every reader of JSON keeps.
constexpr int64_t kMaximumCount = int64_t{1} << 40;
// What is read of a text before its own rule is asked: longer than any member may be.
constexpr size_t kMaximumTextBytes = 1024;
constexpr char kWhat[] = "a game's corrections";

// A word a program wrote, which a refusal may repeat: small letters, digits, hyphens and underscores.
bool IsPlainWord(std::string_view text) {
  if (text.empty() || text.size() > 32)
    return false;
  for (const char character : text)
    if (!Small(character) && !Digit(character) && character != '-' && character != '_')
      return false;
  return true;
}

std::string At(const std::string& place, size_t index) {
  return place + "[" + std::to_string(index) + "]";
}

// A kind or a scope this build does not know. The word is repeated where it is a word a program wrote: the
// file is refused by it.
std::string Unknown(const std::string& word, const char* what, const char* known) {
  const std::string said = IsPlainWord(word) ? "is \"" + word + "\", " + what + " this build does not know"
                                             : std::string("is not ") + what + " this build knows";
  return said + ": it knows " + known +
      ". A statement that is passed over could put back what a person removed, so none of the file is applied";
}

Statement ReadStatement(const Node& node, const std::string& place, absl::Status* fault) {
  Fields fields(node, place, fault);
  Statement statement;
  statement.action = fields.Whole("action", INT64_MIN, INT64_MAX);
  const std::string kind = fields.Text("kind", kMaximumTextBytes);
  if (fields.ok() && kind == "on") {
    // A scope on an `on` is a meaning this build does not have.
    if (fields.Has("scope"))
      fields.Fail("scope", "stands on a statement of kind on, which has none in what this build knows");
  } else if (fields.ok() && kind == "off") {
    const std::string scope = fields.Text("scope", kMaximumTextBytes);
    if (fields.ok() && scope != "span" && scope != "shift")
      fields.Fail("scope", Unknown(scope, "a scope", "span and shift"));
    statement.kind = scope == "shift" ? StatementKind::kOffShift : StatementKind::kOffSpan;
  } else if (fields.ok()) {
    fields.Fail("kind", Unknown(kind, "a kind of statement", "on and off"));
  }
  statement.side = fields.Text("side", kMaximumTextBytes);
  statement.number = fields.Text("number", kMaximumTextBytes);
  statement.start_ms = fields.Whole("start_ms", INT64_MIN, INT64_MAX);
  statement.end_ms = fields.Whole("end_ms", INT64_MIN, INT64_MAX);
  statement.created_utc = fields.Text("created_utc", kMaximumTextBytes);
  statement.undone = fields.TruthIf("void").value_or(false);
  return statement;
}

// What is said of a schema this build does not read. The schema's own text is repeated only where it is a
// schema's name: letters, digits and hyphens.
std::string OtherSchema(const Node& document) {
  const Node schema = document.Member("schema");
  const std::string reads = std::string("this build reads ") + kCorrectionsSchema;
  if (!schema.IsText())
    return std::string("is not ") + kWhat + ": it has no schema, and " + reads;
  const std::string name = schema.text();
  bool plain = !name.empty() && name.size() <= 64;
  for (const char character : name)
    plain = plain && (Small(character) || Digit(character) || character == '-');
  return plain ? "is not corrections this build reads: its schema is " + name + ", and " + reads
               : std::string("is not ") + kWhat + ": its schema is no schema's name, and " + reads;
}

// The corrections of a document that is JSON.
absl::StatusOr<Corrections> ReadDocument(const Node& document) {
  if (!document.IsObject())
    return absl::InvalidArgumentError(std::string("is not ") + kWhat + ": it is not an object");
  if (const Node schema = document.Member("schema"); !schema.IsText() || schema.text() != kCorrectionsSchema)
    return absl::InvalidArgumentError(OtherSchema(document));
  absl::Status fault;
  Fields top(document, "", &fault);
  Corrections corrections;
  corrections.revision = top.Whole("revision", 1, kMaximumCount);
  if (const Node clock = top.ObjectIf("clock")) {
    corrections.clock = ReadClock(clock, &fault);
    // An origin is a run's, and the corrections are the game's: one that a later build wrote here is not read.
    corrections.clock.origin_ns.reset();
    corrections.clock.origin_source.clear();
  }
  const Node redo = top.ArrayIf("redo", kMaximumStatements);
  for (size_t i = 0; i < redo.Size() && fault.ok(); ++i)
    corrections.redo.push_back(json::WholeElement(redo, i, At("redo", i), INT64_MIN, INT64_MAX, &fault));
  const Node statements = top.Array("statements", kMaximumStatements);
  for (size_t i = 0; i < statements.Size() && fault.ok(); ++i)
    corrections.statements.push_back(ReadStatement(statements.Element(i), At("statements", i), &fault));
  if (!fault.ok())
    return fault;
  if (const absl::Status rules = ValidateCorrections(corrections); !rules.ok())
    return rules;
  return corrections;
}

// The first fault of a document's rules.
void Require(absl::Status* fault, bool holds, const std::string& place, const std::string& what) {
  if (!holds && fault->ok())
    *fault = absl::InvalidArgumentError(place + " " + what);
}
void Range(absl::Status* fault, const std::string& place, int64_t value, int64_t low, int64_t high) {
  Require(
      fault,
      value >= low && value <= high,
      place,
      "must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
}

// A length in nanoseconds as milliseconds with three decimals.
std::string Ms(int64_t ns) {
  const int64_t thousandths = ns / 1000;
  return std::to_string(thousandths / 1000) + "." + std::to_string(1000 + thousandths % 1000).substr(1) + " ms";
}

// Whether two objects of source starts say the same: the same chapters, each with the same number or the
// same text.
bool SameStarts(const Node& left, const Node& right) {
  const auto values = [](const Node& object) {
    std::map<std::string, std::pair<bool, std::string>> starts;
    for (const std::string& name : object.Names()) {
      const Node value = object.Member(name);
      char number[40] = "";
      if (value.IsNumber())
        std::snprintf(number, sizeof(number), "%.17g", value.real());
      starts[name] = {value.IsNumber(), value.IsNumber() ? std::string(number) : value.text()};
    }
    return starts;
  };
  return values(left) == values(right);
}
} // namespace

absl::Status ValidateCorrections(const Corrections& corrections) {
  absl::Status fault;
  Range(&fault, "revision", corrections.revision, 0, kMaximumCount);
  Require(
      &fault,
      !corrections.clock.origin_ns && corrections.clock.origin_source.empty(),
      "clock",
      "states an origin, which is a run's and not the game's");
  if (fault.ok())
    fault = ValidateClock(corrections.clock);

  Require(
      &fault,
      corrections.statements.size() <= kMaximumStatements,
      "statements",
      "holds more than " + std::to_string(kMaximumStatements) + " entries");
  // Which actions have a statement that is applied, and which have none but undone ones.
  std::map<int64_t, bool> all_undone;
  for (size_t i = 0; i < corrections.statements.size(); ++i) {
    const Statement& statement = corrections.statements[i];
    const std::string row = At("statements", i);
    Range(&fault, row + ".action", statement.action, 1, kMaximumCount);
    Require(
        &fault,
        i == 0 || corrections.statements[i - 1].action <= statement.action,
        row + ".action",
        "must not be below the action before it");
    Require(&fault, IsSide(statement.side), row + ".side", "must be home or away");
    Require(
        &fault,
        IsPlayerNumber(statement.number),
        row + ".number",
        "must be a player's number: one or two digits, or u1 to u9");
    Range(&fault, row + ".start_ms", statement.start_ms, 0, kMaximumTimeMs);
    Range(&fault, row + ".end_ms", statement.end_ms, 0, kMaximumTimeMs);
    Require(&fault, statement.start_ms < statement.end_ms, row + ".end_ms", "must be after " + row + ".start_ms");
    Require(
        &fault, IsUtcStamp(statement.created_utc), row + ".created_utc", "must be a time written YYYY-MM-DDTHH:MM:SSZ");
    const auto found = all_undone.emplace(statement.action, statement.undone);
    found.first->second = found.first->second && statement.undone;
  }
  Require(
      &fault,
      corrections.redo.size() <= kMaximumStatements,
      "redo",
      "holds more than " + std::to_string(kMaximumStatements) + " entries");
  std::set<int64_t> undone;
  for (size_t i = 0; i < corrections.redo.size(); ++i) {
    const int64_t action = corrections.redo[i];
    const std::string row = At("redo", i);
    Range(&fault, row, action, 1, kMaximumCount);
    Require(&fault, undone.insert(action).second, row, "is an action the list of undone actions already holds");
    const auto found = all_undone.find(action);
    Require(
        &fault, found != all_undone.end() && found->second, row, "must be an action whose statements are all undone");
  }
  return fault;
}

absl::StatusOr<Corrections> ParseCorrections(std::string_view text) {
  if (text.size() > kMaximumCorrectionsBytes)
    return absl::InvalidArgumentError(
        std::string("is larger than ") + kWhat + " (" + std::to_string(kMaximumCorrectionsBytes) + " bytes at most)");
  const auto document = json::Parse(text);
  if (!document.ok())
    return absl::DataLossError("is not JSON: " + std::string(document.status().message()));
  return ReadDocument(*document);
}

absl::StatusOr<LoadedCorrections> LoadCorrections(const std::filesystem::path& file) {
  LoadedCorrections loaded;
  const auto text = json::ReadFile(file, kMaximumCorrectionsBytes, kWhat);
  if (absl::IsNotFound(text.status()))
    return loaded;
  if (!text.ok())
    return text.status();
  const auto in = [&](const absl::Status& status) {
    return absl::Status(status.code(), file.string() + ": " + std::string(status.message()));
  };
  auto document = json::Parse(*text);
  if (!document.ok())
    return in(absl::DataLossError("is not JSON: " + std::string(document.status().message())));
  auto corrections = ReadDocument(*document);
  if (!corrections.ok())
    return in(corrections.status());
  loaded.corrections = std::move(*corrections);
  loaded.document = std::move(*document);
  loaded.sha256 = json::Sha256Hex(*text);
  return loaded;
}

absl::Status CheckNoCompetingSave(const LoadedCorrections& loaded, const std::optional<std::string>& now) {
  const bool had = !loaded.sha256.empty();
  if (had != now.has_value() || (had && json::Sha256Hex(*now) != loaded.sha256))
    return absl::AbortedError("Another editor saved these corrections. Reopen before saving.");
  return absl::OkStatus();
}

absl::StatusOr<std::string> PrintCorrectionsForSave(const LoadedCorrections& loaded, const json::Node& edited) {
  if (!edited.IsObject())
    return absl::InvalidArgumentError("the corrections to save are not an object");
  // A handle on the same tree: the two members a save owns are set where they stand, or added.
  Node tree = edited;
  tree.Set("schema", Node::Text(kCorrectionsSchema));
  tree.Set("revision", Node::Whole(loaded.corrections.revision + 1));
  std::string text = json::Print(tree);
  if (const auto read = ParseCorrections(text); !read.ok())
    return absl::InvalidArgumentError("the corrections to save: " + std::string(read.status().message()));
  return text;
}

absl::Status CheckSameClock(const Clock& corrections, const Clock& list, bool* compared) {
  *compared = false;
  const auto differs = [](const std::string& what) {
    return absl::FailedPreconditionError(
        "the list is on another clock than the game's corrections were made on: " + what +
        ". The corrections are not applied to it");
  };
  if (!corrections.first_chapters.empty() && !list.first_chapters.empty()) {
    *compared = true;
    if (corrections.first_chapters != list.first_chapters)
      return differs("the cameras' first chapters are others");
  }
  if (corrections.input_start_times && list.input_start_times) {
    *compared = true;
    if (!SameStarts(corrections.input_start_times, list.input_start_times))
      return differs("the source starts are others");
  }
  // One frame period, in nanoseconds: an offset moves by less than that when a recording is synchronized anew.
  const auto rate = list.frame_rate ? list.frame_rate : corrections.frame_rate;
  const int64_t period = rate ? rate->second * 1'000'000'000 / rate->first : 0;
  for (const auto& [name, theirs, its] :
       {std::tuple{"left_offset_ns", corrections.left_offset_ns, list.left_offset_ns},
        std::tuple{"right_offset_ns", corrections.right_offset_ns, list.right_offset_ns}}) {
    if (!theirs || !its)
      continue;
    *compared = true;
    const int64_t apart = std::llabs(*theirs - *its);
    if (apart > period)
      return differs(
          std::string(name) + " is " + std::to_string(*its) + " in the list and " + std::to_string(*theirs) +
          " in the corrections, " + Ms(apart) + " apart" +
          (rate ? ", more than one frame of " + Ms(period) : ", and neither states a frame rate to allow for"));
  }
  return absl::OkStatus();
}

} // namespace hm::shifts
