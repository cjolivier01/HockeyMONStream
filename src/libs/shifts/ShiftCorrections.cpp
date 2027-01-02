#include "hstream/src/libs/shifts/ShiftCorrections.h"

#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <tuple>
#include <utility>

#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftRules.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
using namespace grammar;
using json::Fields;
using json::Node;
using rules::At;
using rules::Rules;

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

// The corrections of a document that is JSON.
absl::StatusOr<Corrections> ReadDocument(const Node& document) {
  if (const absl::Status schema = rules::CheckSchema(document, kWhat, kCorrectionsSchema); !schema.ok())
    return schema;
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
  Rules rules;
  rules.Range("revision", corrections.revision, 0, kMaximumCount);
  rules.Require(
      !corrections.clock.origin_ns && corrections.clock.origin_source.empty(),
      "clock",
      "states an origin, which is a run's and not the game's");
  if (!rules.status().ok())
    return rules.status();
  if (const absl::Status clock = ValidateClock(corrections.clock); !clock.ok())
    return clock;

  rules.Limit("statements", corrections.statements.size(), kMaximumStatements);
  // Which actions have a statement that is applied, and which have none but undone ones.
  std::map<int64_t, bool> all_undone;
  for (size_t i = 0; i < corrections.statements.size(); ++i) {
    const Statement& statement = corrections.statements[i];
    const std::string row = At("statements", i);
    rules.Range(row + ".action", statement.action, 1, kMaximumCount);
    rules.Require(
        i == 0 || corrections.statements[i - 1].action <= statement.action,
        row + ".action",
        "must not be below the action before it");
    rules.Side(row + ".side", statement.side);
    rules.Number(row + ".number", statement.number);
    rules.SpanOf(row, statement.start_ms, statement.end_ms);
    rules.Stamp(row + ".created_utc", statement.created_utc);
    const auto found = all_undone.emplace(statement.action, statement.undone);
    found.first->second = found.first->second && statement.undone;
  }
  rules.Limit("redo", corrections.redo.size(), kMaximumStatements);
  std::set<int64_t> undone;
  for (size_t i = 0; i < corrections.redo.size(); ++i) {
    const int64_t action = corrections.redo[i];
    const std::string row = At("redo", i);
    rules.Range(row, action, 1, kMaximumCount);
    rules.Require(undone.insert(action).second, row, "is an action the list of undone actions already holds");
    const auto found = all_undone.find(action);
    rules.Require(found != all_undone.end() && found->second, row, "must be an action whose statements are all undone");
  }
  return rules.status();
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
    return Refused(
        Refusal::kChangedSinceRead,
        absl::AbortedError("Another editor saved these corrections. Reopen before saving."));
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

json::Node CorrectionsTreeToEdit(const LoadedCorrections& loaded) {
  if (loaded.document)
    return loaded.document;
  // The members a save owns stand first; the save gives them their values.
  Node tree = Node::Object();
  tree.Set("schema", Node::Text(kCorrectionsSchema));
  tree.Set("revision", Node::Whole(0));
  return tree;
}

int64_t AppendAction(
    json::Node* tree,
    const Corrections& loaded,
    const std::vector<Statement>& statements,
    const Clock& list_clock) {
  // What defines game time, as far as the list in use says more of it than the document does.
  Node clock = tree->Member("clock");
  if (!clock.IsObject())
    clock = Node::Object();
  const Node stated = BuildClock(list_clock);
  for (const char* member : {"frame_rate", "left_offset_ns", "right_offset_ns", "input_start_times", "first_chapters"})
    if (!clock.Member(member) && stated.Member(member))
      clock.Set(member, stated.Member(member));
  if (!clock.Names().empty())
    tree->Set("clock", clock);
  tree->Set("redo", Node::Array());
  Node rows = tree->Member("statements");
  if (!rows.IsArray()) {
    rows = Node::Array();
    tree->Set("statements", rows);
  }
  // Actions stand in ascending order, so the last statement has the highest.
  const int64_t action = (loaded.statements.empty() ? 0 : loaded.statements.back().action) + 1;
  for (const Statement& statement : statements) {
    Node row = Node::Object();
    row.Set("action", Node::Whole(action));
    row.Set("kind", Node::Text(statement.kind == StatementKind::kOn ? "on" : "off"));
    if (statement.kind != StatementKind::kOn)
      row.Set("scope", Node::Text(statement.kind == StatementKind::kOffShift ? "shift" : "span"));
    row.Set("side", Node::Text(statement.side));
    row.Set("number", Node::Text(statement.number));
    row.Set("start_ms", Node::Whole(statement.start_ms));
    row.Set("end_ms", Node::Whole(statement.end_ms));
    row.Set("created_utc", Node::Text(statement.created_utc));
    rows.Add(row);
  }
  return action;
}

absl::StatusOr<int64_t> UndoAction(json::Node* tree, const Corrections& loaded) {
  std::optional<int64_t> action;
  for (const Statement& statement : loaded.statements)
    if (!statement.undone)
      action = statement.action;
  if (!action)
    return absl::NotFoundError("the game's corrections hold no statement that is applied: there is nothing to undo");
  const Node rows = tree->Member("statements");
  for (size_t i = 0; i < loaded.statements.size(); ++i)
    if (loaded.statements[i].action == *action)
      rows.Element(i).Set("void", Node::Truth(true));
  Node redo = tree->Member("redo");
  if (!redo.IsArray()) {
    redo = Node::Array();
    tree->Set("redo", redo);
  }
  redo.Add(Node::Whole(*action));
  return *action;
}

absl::StatusOr<int64_t> RedoAction(json::Node* tree, const Corrections& loaded) {
  if (loaded.redo.empty())
    return absl::NotFoundError(
        "the game's corrections hold no action that was undone and can be brought back: there is nothing to redo");
  const int64_t action = loaded.redo.back();
  const Node rows = tree->Member("statements");
  for (size_t i = 0; i < loaded.statements.size(); ++i)
    if (loaded.statements[i].action == action)
      rows.Element(i).Remove("void");
  Node redo = Node::Array();
  for (size_t i = 0; i + 1 < loaded.redo.size(); ++i)
    redo.Add(Node::Whole(loaded.redo[i]));
  tree->Set("redo", redo);
  return action;
}

absl::Status CheckSameClock(const Clock& corrections, const Clock& list, bool* compared) {
  *compared = false;
  const auto differs = [](const std::string& what) {
    return Refused(
        Refusal::kCorrectionsOtherClock,
        absl::FailedPreconditionError(
            "the list is on another clock than the game's corrections were made on: " + what +
            ". The corrections are not applied to it"));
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
