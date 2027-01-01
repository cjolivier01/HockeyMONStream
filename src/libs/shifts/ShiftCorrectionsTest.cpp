// A game's corrections as a document: what is read, what is refused and by which word, the limits, what a
// save writes and when a save is refused, and whether a list is on the corrections' clock. Every game, player
// and number is made up.
#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

namespace fs = std::filesystem;
using namespace hm::shifts;

namespace {
bool ok = true;
void expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    ok = false;
  }
}
void same(const std::string& got, const std::string& wanted, const std::string& what) {
  expect(got == wanted, what + ":\n  wanted " + wanted + "\n  got    " + got);
}
std::string Said(const absl::Status& status) {
  return status.ok() ? "OK"
                     : std::string(absl::StatusCodeToString(status.code())) + ": " + std::string(status.message());
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-corrections-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}
std::string Slurp(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}
void Spit(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

// The document of the design's example, with made-up values.
constexpr char kExample[] = R"({
  "schema": "hstream-shift-corrections-v1",
  "revision": 12,
  "clock": {"left_offset_ns": 0, "right_offset_ns": 12345678, "input_start_times": {},
            "first_chapters": ["GX010001.MP4", "GX010002.MP4"], "frame_rate": [60000, 1001]},
  "redo": [2],
  "statements": [
    {"action": 1, "kind": "off", "scope": "shift", "side": "home", "number": "17",
     "start_ms": 2817000, "end_ms": 2889000, "created_utc": "2026-12-29T18:04:11Z"},
    {"action": 1, "kind": "on", "side": "home", "number": "71",
     "start_ms": 2817000, "end_ms": 2889000, "created_utc": "2026-12-29T18:04:11Z"},
    {"action": 2, "kind": "off", "scope": "span", "side": "away", "number": "u1",
     "start_ms": 912000, "end_ms": 925000, "created_utc": "2026-12-29T18:09:40Z", "void": true}
  ]
}
)";

// A document of one statement, with one of its members written another way, or left out with `-`.
std::string One(const std::string& member = "", const std::string& value = "", const std::string& more = "") {
  const std::vector<std::pair<std::string, std::string>> members = {
      {"action", "1"},
      {"kind", "\"off\""},
      {"scope", "\"span\""},
      {"side", "\"home\""},
      {"number", "\"17\""},
      {"start_ms", "1000"},
      {"end_ms", "2000"},
      {"created_utc", "\"2026-12-29T18:04:11Z\""}};
  std::string statement;
  for (const auto& [name, usual] : members) {
    const std::string written = name == member ? value : usual;
    if (written != "-")
      statement += (statement.empty() ? "" : ", ") + ("\"" + name + "\": " + written);
  }
  return "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1" + more + ", \"statements\": [{" + statement +
      "}]}";
}

bool Refused(const std::string& text, const std::string& says) {
  const auto read = ParseCorrections(text);
  const bool refused = absl::IsInvalidArgument(read.status()) && read.status().message().find(says) == 0;
  if (!refused)
    std::cerr << "  (it said: " << Said(read.status()) << ")\n";
  return refused;
}

void Reads() {
  const auto read = ParseCorrections(kExample);
  expect(read.ok(), "The example is read: " + Said(read.status()));
  if (!read.ok())
    return;
  expect(read->revision == 12 && read->redo == std::vector<int64_t>({2}), "Its revision and what was undone");
  expect(
      read->clock.left_offset_ns == 0 && read->clock.right_offset_ns == 12345678 &&
          read->clock.first_chapters == std::vector<std::string>({"GX010001.MP4", "GX010002.MP4"}) &&
          read->clock.frame_rate == std::pair<int64_t, int64_t>{60000, 1001} &&
          read->clock.input_start_times.IsObject() && !read->clock.origin_ns && read->clock.origin_source.empty(),
      "Its clock");
  expect(read->statements.size() == 3, "Three statements");
  const Statement& drop = read->statements[0];
  expect(
      drop.action == 1 && drop.kind == StatementKind::kOffShift && drop.side == "home" && drop.number == "17" &&
          drop.start_ms == 2817000 && drop.end_ms == 2889000 && drop.created_utc == "2026-12-29T18:04:11Z" &&
          !drop.undone,
      "A drop: off, scope shift");
  expect(read->statements[1].kind == StatementKind::kOn && read->statements[1].number == "71", "An on");
  const Statement& span = read->statements[2];
  expect(
      span.action == 2 && span.kind == StatementKind::kOffSpan && span.side == "away" && span.number == "u1" &&
          span.undone,
      "An undone off, scope span");
  expect(ValidateCorrections(*read).ok(), "What is read holds");
  // A document without a clock, without anything undone and without a statement.
  const auto bare =
      ParseCorrections("{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": []}");
  expect(bare.ok() && bare->statements.empty() && bare->redo.empty() && bare->revision == 1, "The least document");
  // A whole number may be written as a real.
  expect(ParseCorrections(One("start_ms", "1000.0")).ok(), "A time written 1000.0");
  expect(ParseCorrections(One("void", "", ", \"later\": {\"a\": 1}")).ok(), "A member of a later build is passed over");
  // An origin in a corrections' clock is a run's: it is not read.
  const auto with_origin = ParseCorrections(
      "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"clock\": {\"origin_ns\": 5, "
      "\"origin_source\": \"person\", \"left_offset_ns\": 7}, \"statements\": []}");
  expect(
      with_origin.ok() && !with_origin->clock.origin_ns && with_origin->clock.origin_source.empty() &&
          with_origin->clock.left_offset_ns == 7,
      "An origin is not read: " + Said(with_origin.status()));
  // Nothing of the document is default: a game without the file has none.
  const Corrections none;
  expect(none.revision == 0 && none.statements.empty() && ValidateCorrections(none).ok(), "No corrections");
}

void Refusals() {
  // A kind or a scope this build does not know refuses the whole file, by that word.
  expect(
      Refused(
          One("kind", "\"box\""),
          "statements[0].kind is \"box\", a kind of statement this build does not know: it knows on and off. A "
          "statement that is passed over could put back what a person removed, so none of the file is applied"),
      "An unknown kind is refused by that word");
  expect(
      Refused(
          One("scope", "\"game\""),
          "statements[0].scope is \"game\", a scope this build does not know: it knows span and shift. A statement "
          "that is passed over could put back what a person removed, so none of the file is applied"),
      "An unknown scope is refused by that word");
  // A word that is none a program wrote is not repeated: it may be anything.
  expect(
      Refused(
          One("kind", "\"SOMEBODY off\""),
          "statements[0].kind is not a kind of statement this build knows: it knows on and off."),
      "A kind that is no word is not repeated");
  expect(
      Refused(
          One("scope", "\"Span\""), "statements[0].scope is not a scope this build knows: it knows span and shift."),
      "A scope in capitals is none");
  expect(
      Refused(One("kind", "\"\""), "statements[0].kind is not a kind of statement this build knows"), "An empty kind");
  expect(
      Refused(One("kind", "\"" + std::string(33, 'k') + "\""), "statements[0].kind is not a kind"),
      "A kind of 33 letters");
  expect(Refused(One("kind", "\"ON\""), "statements[0].kind is not a kind"), "The kinds are in small letters");
  expect(
      Refused(One("kind", "\"of-f_2\""), "statements[0].kind is \"of-f_2\", a kind"),
      "A word of letters, digits, - and _");
  // An off without a scope, and an on with one.
  expect(Refused(One("scope", "-"), "statements[0].scope is missing"), "An off needs its scope");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": [{\"action\": 1, \"kind\": "
          "\"on\", \"scope\": \"span\", \"side\": \"home\", \"number\": \"17\", \"start_ms\": 1, \"end_ms\": 2, "
          "\"created_utc\": \"2026-12-29T18:04:11Z\"}]}",
          "statements[0].scope stands on a statement of kind on, which has none in what this build knows"),
      "An on with a scope is a meaning this build does not have");
  expect(Refused(One("kind", "5"), "statements[0].kind must be text"), "A kind that is no text");
  expect(Refused(One("kind", "-"), "statements[0].kind is missing"), "A statement without a kind");

  // Each member of a statement, by its place.
  const std::vector<std::tuple<std::string, std::string, std::string>> faults = {
      {"action", "0", "statements[0].action must be a whole number from 1 to"},
      {"action", "-", "statements[0].action is missing"},
      {"action", "1.5", "statements[0].action must be a whole number"},
      {"action", "\"1\"", "statements[0].action must be a whole number"},
      {"side", "\"guest\"", "statements[0].side must be home or away"},
      {"side", "-", "statements[0].side is missing"},
      {"number", "\"117\"", "statements[0].number must be a player's number: one or two digits, or u1 to u9"},
      {"number", "17", "statements[0].number must be text"},
      {"number", "\"u0\"", "statements[0].number must be a player's number"},
      {"start_ms", "-1", "statements[0].start_ms must be a whole number from 0 to 86400000"},
      {"start_ms", "2000", "statements[0].end_ms must be after statements[0].start_ms"},
      {"start_ms", "2001", "statements[0].end_ms must be after statements[0].start_ms"},
      {"end_ms", "86400001", "statements[0].end_ms must be a whole number from 0 to 86400000"},
      {"end_ms", "\"00:00:02\"", "statements[0].end_ms must be a whole number"},
      {"end_ms", "-", "statements[0].end_ms is missing"},
      {"created_utc", "\"yesterday\"", "statements[0].created_utc must be a time written YYYY-MM-DDTHH:MM:SSZ"},
      {"created_utc", "\"2026-12-29 18:04:11\"", "statements[0].created_utc must be a time written"},
      {"created_utc", "-", "statements[0].created_utc is missing"},
  };
  for (const auto& [member, value, says] : faults)
    expect(Refused(One(member, value), says), "A statement's " + member + " written " + value);
  // A text is read up to 1024 bytes before its own rule is asked: one byte more is said as that.
  expect(
      Refused(One("side", "\"" + std::string(1024, 'a') + "\""), "statements[0].side must be home or away"),
      "A side of 1024 bytes meets its rule");
  expect(
      Refused(
          One("side", "\"" + std::string(1025, 'a') + "\""), "statements[0].side must be text of at most 1024 bytes"),
      "One of 1025 bytes is not read");
  expect(ParseCorrections(One("end_ms", "86400000")).ok(), "A statement may end with the day");
  expect(
      ParseCorrections(One("start_ms", "0")).ok() && ParseCorrections(One("start_ms", "1999")).ok(),
      "The edges of a span");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": [{\"action\": 1, \"kind\": "
          "\"on\", \"side\": \"home\", \"number\": \"17\", \"start_ms\": 1, \"end_ms\": 2, \"created_utc\": "
          "\"2026-12-29T18:04:11Z\", \"void\": \"yes\"}]}",
          "statements[0].void must be true or false"),
      "An undone mark that is no truth");

  // The document itself.
  const absl::Status no_json = ParseCorrections("{").status();
  expect(
      absl::IsDataLoss(no_json) && no_json.message().find("is not JSON: ") == 0,
      "A text that is not JSON: " + Said(no_json));
  expect(absl::IsDataLoss(ParseCorrections("").status()), "An empty text");
  expect(Refused("[]", "is not a game's corrections: it is not an object"), "A document that is no object");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v2\", \"statements\": []}",
          "is not a game's corrections this build reads: its schema is hstream-shift-corrections-v2, and this build "
          "reads hstream-shift-corrections-v1"),
      "Another schema is refused by its name");
  expect(
      Refused("{\"statements\": []}", "is not a game's corrections: it has no schema"), "A document without a schema");
  expect(Refused("{\"schema\": 1}", "is not a game's corrections: it has no schema"), "A schema that is a number");
  // A schema's text is repeated only where it is a schema's name: small letters, digits and hyphens, 64 at most.
  const std::string no_name = "is not a game's corrections: its schema is no schema's name";
  const std::string longest(64, 'a');
  expect(Refused("{\"schema\": \"SOMEBODY\"}", no_name), "A schema that is no schema's name is not repeated");
  expect(Refused("{\"schema\": \"\"}", no_name), "An empty schema is no name");
  expect(Refused("{\"schema\": \"some body-v1\"}", no_name), "A schema with a blank inside it");
  expect(Refused("{\"schema\": \"Somebody-v1\"}", no_name), "A schema that begins with a capital");
  expect(Refused("{\"schema\": \"" + longest + "a\"}", no_name), "A schema of 65 letters");
  expect(
      Refused(
          "{\"schema\": \"" + longest + "\"}",
          "is not a game's corrections this build reads: its schema is " + longest + ", and this build reads"),
      "A schema of 64 letters is repeated");
  expect(
      Refused("{\"schema\": \"hstream-shift-corrections-v1\", \"statements\": []}", "revision is missing"),
      "No revision");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 0, \"statements\": []}",
          "revision must be a whole number from 1 to"),
      "A saved document has a revision of 1 or more");
  expect(
      Refused("{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1}", "statements is missing"),
      "No statements");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": {}}",
          "statements must be a list"),
      "Statements that are no list");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": [5]}",
          "statements[0] must be an object"),
      "A statement that is no object");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"clock\": {\"frame_rate\": [60000]}, "
          "\"statements\": []}",
          "clock.frame_rate must be two whole numbers"),
      "A clock is held to the rules of a list's clock");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"clock\": {\"left_offset_ns\": -1}, "
          "\"statements\": []}",
          "clock.left_offset_ns must be a whole number from 0 to"),
      "An offset below zero");

  // The order of the actions, and what was undone.
  const auto two = [](const std::string& first, const std::string& second, const std::string& redo) {
    const auto statement = [](const std::string& action_and_mark) {
      return "{\"action\": " + action_and_mark +
          ", \"kind\": \"on\", \"side\": \"home\", \"number\": \"17\", "
          "\"start_ms\": 1, \"end_ms\": 2, \"created_utc\": \"2026-12-29T18:04:11Z\"}";
    };
    return "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"redo\": " + redo + ", \"statements\": [" +
        statement(first) + ", " + statement(second) + "]}";
  };
  expect(ParseCorrections(two("1", "1", "[]")).ok(), "Two statements of one action");
  expect(ParseCorrections(two("1", "5", "[]")).ok(), "Actions need not follow each other without a gap");
  expect(
      Refused(two("2", "1", "[]"), "statements[1].action must not be below the action before it"),
      "Actions in their order");
  expect(
      ParseCorrections(two("1, \"void\": true", "2", "[1]")).ok(), "An undone action in the list of what was undone");
  expect(
      ParseCorrections(two("1, \"void\": true", "2, \"void\": true", "[2, 1]")).ok(),
      "Two, in the order they were undone");
  expect(
      ParseCorrections(two("1, \"void\": true", "2", "[]")).ok(), "An undone action a redo can no longer bring back");
  expect(
      Refused(two("1", "2", "[1]"), "redo[0] must be an action whose statements are all undone"),
      "An action that is not undone is not in the list");
  expect(
      Refused(two("1, \"void\": true", "1", "[1]"), "redo[0] must be an action whose statements are all undone"),
      "Nor one of which a statement is still applied");
  expect(
      Refused(two("1", "1, \"void\": true", "[1]"), "redo[0] must be an action whose statements are all undone"),
      "Whichever of its statements that is");
  // A count is at most two to the power of 40: a revision, an action, an action of the undone ones.
  const std::string most = "1099511627776", over = "1099511627777";
  expect(ParseCorrections(two(most, most, "[]")).ok(), "The highest action there is");
  expect(
      Refused(two("1", over, "[]"), "statements[1].action must be a whole number from 1 to " + most),
      "An action past the highest");
  expect(
      Refused(two("1", "2", "[" + over + "]"), "redo[0] must be a whole number from 1 to " + most),
      "An undone action past the highest");
  expect(
      ParseCorrections("{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": " + most + ", \"statements\": []}")
          .ok(),
      "The highest revision there is");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": " + over + ", \"statements\": []}",
          "revision must be a whole number from 1 to " + most),
      "A revision past the highest");
  expect(
      Refused(two("1", "2", "[3]"), "redo[0] must be an action whose statements are all undone"),
      "Nor one no statement has");
  expect(
      Refused(
          two("1, \"void\": true", "1, \"void\": true", "[1, 1]"),
          "redo[1] is an action the list of undone actions already holds"),
      "An action is undone once");
  expect(Refused(two("1", "2", "[0]"), "redo[0] must be a whole number from 1 to"), "An action is 1 or more");
  expect(Refused(two("1", "2", "[\"1\"]"), "redo[0] must be a whole number"), "And a number");
  expect(Refused(two("1", "2", "{}"), "redo must be a list"), "The list of undone actions is a list");
}

void Limits() {
  // 4,096 statements, undone ones counted, and a megabyte.
  const auto many = [](size_t count, bool undone) {
    std::string text = "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": [";
    for (size_t i = 0; i < count; ++i)
      text += std::string(i ? "," : "") +
          "{\"action\": 1, \"kind\": \"on\", \"side\": \"home\", \"number\": \"17\", "
          "\"start_ms\": 1, \"end_ms\": 2, \"created_utc\": \"2026-12-29T18:04:11Z\"" +
          (undone ? ", \"void\": true" : "") + "}";
    return text + "]}";
  };
  const auto most = ParseCorrections(many(kMaximumStatements, false));
  expect(most.ok() && most->statements.size() == 4096, "4,096 statements are read: " + Said(most.status()));
  expect(
      Refused(many(kMaximumStatements + 1, false), "statements holds more than 4096 entries"), "One more is refused");
  expect(Refused(many(kMaximumStatements + 1, true), "statements holds more than 4096 entries"), "Undone ones count");
  Corrections built;
  built.revision = 1;
  Statement statement;
  statement.action = 1;
  statement.side = "home";
  statement.number = "17";
  statement.start_ms = 1;
  statement.end_ms = 2;
  statement.created_utc = "2026-12-29T18:04:11Z";
  built.statements.assign(kMaximumStatements, statement);
  expect(ValidateCorrections(built).ok(), "4,096 statements hold");
  built.statements.push_back(statement);
  expect(
      ValidateCorrections(built).message() == "statements holds more than 4096 entries",
      "One more breaks the rule: " + Said(ValidateCorrections(built)));
  built.statements.resize(1);
  built.statements[0].undone = true;
  built.redo.assign(kMaximumStatements + 1, 1);
  expect(
      ValidateCorrections(built).message() == "redo holds more than 4096 entries",
      "The list of undone actions has the same limit: " + Said(ValidateCorrections(built)));
  // The file's size: a megabyte at most, however it is filled.
  std::string large = "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": []";
  large += std::string(kMaximumCorrectionsBytes - large.size() - 1, ' ') + "}";
  expect(large.size() == kMaximumCorrectionsBytes && ParseCorrections(large).ok(), "A megabyte is read");
  expect(Refused(large + " ", "is larger than a game's corrections (1048576 bytes at most)"), "A byte more is refused");
  expect(kMaximumCorrectionsBytes == 1048576 && kMaximumStatements == 4096, "The limits as the document states them");
  // The rules on a structure, where no text stands before them.
  Corrections wrong;
  wrong.revision = -1;
  expect(
      ValidateCorrections(wrong).message().find("revision must be a whole number from 0 to") == 0,
      "A revision below zero");
  wrong.revision = 1;
  wrong.clock.origin_ns = 5;
  wrong.clock.origin_source = "person";
  const std::string origin = "clock states an origin, which is a run's and not the game's";
  expect(ValidateCorrections(wrong).message() == origin, "A clock with an origin: " + Said(ValidateCorrections(wrong)));
  wrong.clock.origin_source.clear();
  expect(ValidateCorrections(wrong).message() == origin, "A clock with an origin and no word of where it is from");
  wrong.clock.origin_ns.reset();
  wrong.clock.origin_source = "person";
  expect(ValidateCorrections(wrong).message() == origin, "A clock that says where an origin is from");
  wrong.clock.origin_source.clear();
  expect(ValidateCorrections(wrong).ok(), "A clock without either");
}

// What a save writes, and when a save is refused.
void Saves() {
  const fs::path game = Scratch() / "game-a";
  fs::create_directories(game);
  same(
      CorrectionsPath(game).string(), (game / "_hockeymon" / "shifts" / "corrections.json").string(), "where they are");

  // A game without the file has no corrections: no statement, revision 0, and nothing to compare a save with.
  auto first = LoadCorrections(CorrectionsPath(game));
  expect(
      first.ok() && first->corrections.revision == 0 && first->corrections.statements.empty() &&
          first->sha256.empty() && !first->document,
      "A game without corrections: " + Said(first.status()));

  // The first save: a new object, which gets the schema and revision 1.
  const auto statement = [](int64_t action, int64_t start_ms) {
    json::Node made = json::Node::Object();
    made.Set("action", json::Node::Whole(action));
    made.Set("kind", json::Node::Text("on"));
    made.Set("side", json::Node::Text("home"));
    made.Set("number", json::Node::Text("17"));
    made.Set("start_ms", json::Node::Whole(start_ms));
    made.Set("end_ms", json::Node::Whole(start_ms + 1000));
    made.Set("created_utc", json::Node::Text("2026-12-29T18:04:11Z"));
    return made;
  };
  json::Node document = json::Node::Object();
  document.Set("schema", json::Node::Text("something else"));
  document.Set("revision", json::Node::Whole(77));
  json::Node statements = json::Node::Array();
  statements.Add(statement(1, 1000));
  document.Set("statements", statements);
  {
    const auto lock = ShiftLock::Take(game, Waiting{});
    expect(lock.ok(), "The lock is taken");
    const absl::Status saved = SaveCorrections(lock->get(), game, *first, document);
    expect(saved.ok(), "A first save: " + Said(saved));
  }
  const std::string saved_text = Slurp(CorrectionsPath(game));
  same(
      saved_text,
      "{\n  \"schema\" : \"hstream-shift-corrections-v1\",\n  \"revision\" : 1,\n  \"statements\" : [\n    {\n"
      "      \"action\" : 1,\n      \"kind\" : \"on\",\n      \"side\" : \"home\",\n      \"number\" : \"17\",\n"
      "      \"start_ms\" : 1000,\n      \"end_ms\" : 2000,\n      \"created_utc\" : \"2026-12-29T18:04:11Z\"\n"
      "    }\n  ]\n}\n",
      "what a first save writes: the save's own schema and revision, whatever the tree said");

  // Two editors load the same file. The first saves; the second is refused and the file is the first's.
  auto one = LoadCorrections(CorrectionsPath(game));
  auto other = LoadCorrections(CorrectionsPath(game));
  expect(
      one.ok() && one->corrections.revision == 1 && one->sha256 == json::Sha256Hex(saved_text) &&
          one->document.IsObject(),
      "The file is loaded with its tree and the hash of its bytes");
  one->document.Member("statements").Add(statement(2, 5000));
  {
    const auto lock = ShiftLock::Take(game, Waiting{});
    expect(SaveCorrections(lock->get(), game, *one, one->document).ok(), "The first editor saves");
    const std::string after = Slurp(CorrectionsPath(game));
    other->document.Member("statements").Add(statement(2, 9000));
    const absl::Status refused = SaveCorrections(lock->get(), game, *other, other->document);
    expect(
        absl::IsAborted(refused) &&
            refused.message() == "Another editor saved these corrections. Reopen before saving.",
        "The second editor is refused: " + Said(refused));
    same(Slurp(CorrectionsPath(game)), after, "and the file is the first editor's");
  }
  const auto second = LoadCorrections(CorrectionsPath(game));
  expect(
      second.ok() && second->corrections.revision == 2 && second->corrections.statements.size() == 2 &&
          second->corrections.statements[1].start_ms == 5000,
      "The revision rose with the save");

  // A file that appeared since a game without one was loaded, and one that went away.
  {
    const auto lock = ShiftLock::Take(game, Waiting{});
    const absl::Status appeared = SaveCorrections(lock->get(), game, *first, document);
    expect(absl::IsAborted(appeared), "A file that appeared since: " + Said(appeared));
    fs::remove(CorrectionsPath(game));
    const absl::Status gone = SaveCorrections(lock->get(), game, *second, second->document);
    expect(absl::IsAborted(gone), "A file that went away since: " + Said(gone));
    expect(!fs::exists(CorrectionsPath(game)), "Nothing is written then");
    // What cannot be read now is no file to compare with: the fault is the reader's.
    fs::create_directory(CorrectionsPath(game));
    expect(
        absl::IsInvalidArgument(SaveCorrections(lock->get(), game, *second, second->document)),
        "A corrections file that is a directory");
    fs::remove(CorrectionsPath(game));
    // Nor is one that is larger than a corrections file may be: said as that, by the document's name.
    Spit(CorrectionsPath(game), std::string(kMaximumCorrectionsBytes + 1, ' '));
    const absl::Status large = SaveCorrections(lock->get(), game, *second, second->document);
    expect(
        large.message().find("is larger than a game's corrections") != std::string::npos,
        "A corrections file that is too large to compare with: " + Said(large));
    fs::remove(CorrectionsPath(game));
    // A tree that breaks a rule is refused where the save would print it, and nothing is written.
    json::Node broken = json::Node::Object();
    broken.Set("statements", json::Node::Text("none"));
    const absl::Status unprinted = SaveCorrections(lock->get(), game, *first, broken);
    expect(
        absl::IsInvalidArgument(unprinted) &&
            unprinted.message() == "the corrections to save: statements must be a list",
        "A save of a tree that is no document: " + Said(unprinted));
    expect(!fs::exists(CorrectionsPath(game)), "Nothing is written for it");
  }

  // The rule by itself: what was loaded against what is there now.
  LoadedCorrections loaded;
  expect(CheckNoCompetingSave(loaded, std::nullopt).ok(), "No file then and none now");
  expect(absl::IsAborted(CheckNoCompetingSave(loaded, std::string(""))), "No file then, an empty one now");
  loaded.sha256 = json::Sha256Hex("abc");
  expect(CheckNoCompetingSave(loaded, std::string("abc")).ok(), "The same bytes");
  expect(absl::IsAborted(CheckNoCompetingSave(loaded, std::string("abd"))), "Other bytes");
  expect(absl::IsAborted(CheckNoCompetingSave(loaded, std::nullopt)), "A file then and none now");

  // Members a later build wrote survive a save: the tree is what is written.
  const std::string later =
      "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 4, \"later\": {\"a\": [1, 2]}, \"statements\": "
      "[{\"action\": 1, \"kind\": \"on\", \"side\": \"home\", \"number\": \"17\", \"start_ms\": 1, \"end_ms\": 2, "
      "\"created_utc\": \"2026-12-29T18:04:11Z\", \"of_a_later_build\": \"kept\"}]}";
  Spit(CorrectionsPath(game), later);
  const auto with_more = LoadCorrections(CorrectionsPath(game));
  expect(with_more.ok(), "A document with members of a later build: " + Said(with_more.status()));
  const auto text = PrintCorrectionsForSave(*with_more, with_more->document);
  expect(text.ok(), "It is written again: " + Said(text.status()));
  if (text.ok()) {
    expect(
        text->find("\"later\" : {") != std::string::npos &&
            text->find("\"of_a_later_build\" : \"kept\"") != std::string::npos,
        "What a later build wrote is kept");
    expect(text->find("\"revision\" : 5") != std::string::npos, "The revision is the next");
    // The members keep their places.
    expect(
        text->find("\"schema\"") < text->find("\"revision\"") && text->find("\"revision\"") < text->find("\"later\""),
        "In their order");
  }
  // A tree that breaks a rule is not written.
  json::Node broken = json::Node::Object();
  broken.Set("statements", json::Node::Text("none"));
  const auto refused = PrintCorrectionsForSave(*with_more, broken);
  expect(
      absl::IsInvalidArgument(refused.status()) &&
          refused.status().message() == "the corrections to save: statements must be a list",
      "A tree that is no document: " + Said(refused.status()));
  for (const json::Node& tree : {json::Node::Array(), json::Node()}) {
    const absl::Status no_object = PrintCorrectionsForSave(*with_more, tree).status();
    expect(
        absl::IsInvalidArgument(no_object) && no_object.message() == "the corrections to save are not an object",
        std::string(tree ? "A tree that is no object: " : "No tree at all: ") + Said(no_object));
  }
  // A save that would pass the statement limit is refused before it is written.
  json::Node full = json::Node::Object();
  json::Node rows = json::Node::Array();
  for (size_t i = 0; i <= kMaximumStatements; ++i)
    rows.Add(statement(1, 1000));
  full.Set("statements", rows);
  expect(
      PrintCorrectionsForSave(LoadedCorrections{}, full).status().message() ==
          "the corrections to save: statements holds more than 4096 entries",
      "A save of 4,097 statements");

  // From a file: a fault carries the file's path.
  Spit(CorrectionsPath(game), One("kind", "\"box\""));
  const auto unknown = LoadCorrections(CorrectionsPath(game));
  expect(
      absl::IsInvalidArgument(unknown.status()) &&
          unknown.status().message().find(CorrectionsPath(game).string() + ": statements[0].kind is \"box\"") == 0,
      "A file with a statement of an unknown kind is refused, by its path: " + Said(unknown.status()));
  Spit(CorrectionsPath(game), "{");
  expect(
      absl::IsDataLoss(LoadCorrections(CorrectionsPath(game)).status()) &&
          LoadCorrections(CorrectionsPath(game))
                  .status()
                  .message()
                  .find(CorrectionsPath(game).string() + ": is not JSON") == 0,
      "A file that is not JSON");
  Spit(CorrectionsPath(game), std::string(kMaximumCorrectionsBytes + 1, ' '));
  expect(
      absl::IsInvalidArgument(LoadCorrections(CorrectionsPath(game)).status()),
      "A file larger than corrections may be");
}

void Clocks() {
  // Members both state are compared; a member only one states is not.
  Clock list;
  list.frame_rate = std::pair<int64_t, int64_t>{60000, 1001};
  list.left_offset_ns = 0;
  list.right_offset_ns = 12'345'678;
  list.first_chapters = {"GX010001.MP4", "GX010002.MP4"};
  list.input_start_times = *json::Parse("{\"GX010001.MP4\": 1.5, \"GX010002.MP4\": \"00:00:02\"}");
  Clock corrections = list;
  bool compared = false;
  expect(CheckSameClock(corrections, list, &compared).ok() && compared, "The same clock");

  // An offset moves by less than a frame when a recording is synchronized anew: 16.683 ms at 59.94 a second.
  corrections.right_offset_ns = 12'345'678 + 16'683'333;
  expect(CheckSameClock(corrections, list, &compared).ok() && compared, "An offset one frame apart is the same clock");
  corrections.right_offset_ns = 12'345'678 + 16'683'334;
  absl::Status differs = CheckSameClock(corrections, list, &compared);
  same(
      Said(differs),
      "FAILED_PRECONDITION: the list is on another clock than the game's corrections were made on: right_offset_ns "
      "is 12345678 in the list and 29029012 in the corrections, 16.683 ms apart, more than one frame of 16.683 ms. "
      "The corrections are not applied to it",
      "an offset a nanosecond more than a frame apart");
  corrections.right_offset_ns = 12'345'678 - 16'683'334;
  expect(absl::IsFailedPrecondition(CheckSameClock(corrections, list, &compared)), "The other way round too");
  corrections = list;
  corrections.left_offset_ns = 20'000'000;
  differs = CheckSameClock(corrections, list, &compared);
  expect(
      absl::IsFailedPrecondition(differs) &&
          differs.message().find("left_offset_ns is 0 in the list and 20000000 in the corrections, 20.000 ms apart") !=
              std::string::npos,
      "The left offset is compared too: " + Said(differs));
  // The frame is the list's where it states its rate, the corrections' otherwise; without one, equal.
  corrections = list;
  corrections.right_offset_ns = 12'345'678 + 30'000'000;
  corrections.frame_rate = std::pair<int64_t, int64_t>{30000, 1001};
  expect(absl::IsFailedPrecondition(CheckSameClock(corrections, list, &compared)), "The list's frame is what counts");
  Clock slow = list;
  slow.frame_rate.reset();
  expect(CheckSameClock(corrections, slow, &compared).ok(), "The corrections' frame where the list states none");
  corrections.frame_rate.reset();
  differs = CheckSameClock(corrections, slow, &compared);
  expect(
      absl::IsFailedPrecondition(differs) &&
          differs.message().find("and neither states a frame rate to allow for") != std::string::npos,
      "Without a frame rate an offset has to be equal: " + Said(differs));
  corrections.right_offset_ns = *slow.right_offset_ns + 1;
  expect(
      absl::IsFailedPrecondition(CheckSameClock(corrections, slow, &compared)),
      "Without a frame rate one nanosecond apart is another clock");
  corrections.right_offset_ns = slow.right_offset_ns;
  expect(CheckSameClock(corrections, slow, &compared).ok() && compared, "Equal offsets without a frame rate");

  // The cameras' first chapters and the source starts: equal, or another recording.
  corrections = list;
  corrections.first_chapters = {"GX010001.MP4", "GX010003.MP4"};
  differs = CheckSameClock(corrections, list, &compared);
  expect(
      absl::IsFailedPrecondition(differs) &&
          differs.message().find("the cameras' first chapters are others") != std::string::npos,
      "Other first chapters: " + Said(differs));
  expect(differs.message().find("GX01") == std::string::npos, "A chapter's name is not repeated");
  corrections.first_chapters = {"GX010001.MP4"};
  expect(absl::IsFailedPrecondition(CheckSameClock(corrections, list, &compared)), "One chapter of two");
  corrections = list;
  for (const char* other :
       {"{\"GX010001.MP4\": 1.5}",
        "{\"GX010001.MP4\": 1.5, \"GX010002.MP4\": \"00:00:03\"}",
        "{\"GX010001.MP4\": 1.6, \"GX010002.MP4\": \"00:00:02\"}",
        "{\"GX010001.MP4\": \"1.5\", \"GX010002.MP4\": \"00:00:02\"}",
        "{\"GX010001.MP4\": 1.5, \"GX010009.MP4\": \"00:00:02\"}",
        // A start that differs in its ninth digit is another start.
        "{\"GX010001.MP4\": 1.50000001, \"GX010002.MP4\": \"00:00:02\"}",
        "{}"}) {
    corrections.input_start_times = *json::Parse(other);
    differs = CheckSameClock(corrections, list, &compared);
    expect(
        absl::IsFailedPrecondition(differs) &&
            differs.message().find("the source starts are others") != std::string::npos,
        std::string("Other source starts: ") + other + ": " + Said(differs));
  }
  corrections.input_start_times = *json::Parse("{\"GX010002.MP4\": \"00:00:02\", \"GX010001.MP4\": 1.50}");
  expect(CheckSameClock(corrections, list, &compared).ok(), "The same starts in another order");

  // A member only one of the two states is not compared; where none is compared, it is said.
  Clock bare;
  expect(CheckSameClock(bare, list, &compared).ok() && !compared, "Corrections that state no clock");
  expect(CheckSameClock(list, bare, &compared).ok() && !compared, "A list that states no clock");
  expect(CheckSameClock(bare, bare, &compared).ok() && !compared, "Neither states one");
  Clock only_left;
  only_left.left_offset_ns = 5;
  Clock only_right;
  only_right.right_offset_ns = 5'000'000'000;
  expect(CheckSameClock(only_left, only_right, &compared).ok() && !compared, "Each states what the other does not");
  for (const auto& [member, set] : std::vector<std::pair<std::string, void (*)(Clock*)>>{
           {"the left offset", [](Clock* clock) { clock->left_offset_ns = 0; }},
           {"the right offset", [](Clock* clock) { clock->right_offset_ns = 12'345'678; }},
           {"the first chapters", [](Clock* clock) { clock->first_chapters = {"GX010001.MP4", "GX010002.MP4"}; }},
           {"the source starts", [](Clock* clock) {
              clock->input_start_times = *json::Parse("{\"GX010001.MP4\": 1.5, \"GX010002.MP4\": \"00:00:02\"}");
            }}}) {
    Clock one;
    set(&one);
    compared = false;
    expect(CheckSameClock(one, list, &compared).ok() && compared, "One member is enough to compare: " + member);
  }
  // A frame rate alone compares nothing.
  Clock rate;
  rate.frame_rate = std::pair<int64_t, int64_t>{30000, 1001};
  expect(CheckSameClock(rate, list, &compared).ok() && !compared, "A frame rate is no member to compare");
}

// A statement as a command makes one: `action` and `undone` are the edit's to give.
Statement Stated(StatementKind kind, const std::string& number, int64_t start_ms, int64_t end_ms) {
  Statement statement;
  statement.action = 99;
  statement.undone = true;
  statement.kind = kind;
  statement.side = "home";
  statement.number = number;
  statement.start_ms = start_ms;
  statement.end_ms = end_ms;
  statement.created_utc = "2026-12-29T18:04:11Z";
  return statement;
}

// What a save of an edited tree writes and what a reader then holds, as an editor's next step begins from it.
LoadedCorrections Saved(const LoadedCorrections& loaded, const json::Node& tree) {
  const auto text = PrintCorrectionsForSave(loaded, tree);
  expect(text.ok(), "The edited corrections print: " + Said(text.status()));
  LoadedCorrections saved;
  if (!text.ok())
    return saved;
  saved.corrections = *ParseCorrections(*text);
  saved.document = *json::Parse(*text);
  saved.sha256 = json::Sha256Hex(*text);
  return saved;
}

// The same corrections with a tree of their own: an edit changes the tree it is given where it stands.
LoadedCorrections Again(const LoadedCorrections& loaded) {
  LoadedCorrections again = loaded;
  again.document = *json::Parse(json::Print(loaded.document));
  return again;
}

// The statements of some corrections on one line: the action, a `-` before an undone one, the kind and the
// player: `1:on 17, -2:off-shift 8`.
std::string Actions(const Corrections& corrections) {
  std::string text;
  for (const Statement& statement : corrections.statements)
    text += (text.empty() ? "" : ", ") + std::string(statement.undone ? "-" : "") + std::to_string(statement.action) +
        ":" +
        (statement.kind == StatementKind::kOn            ? "on"
             : statement.kind == StatementKind::kOffSpan ? "off-span"
                                                         : "off-shift") +
        " " + statement.number;
  return text.empty() ? "none" : text;
}

// A document's text without its revision, which every save raises.
std::string WithoutRevision(const LoadedCorrections& loaded) {
  json::Node tree = *json::Parse(json::Print(loaded.document));
  tree.Remove("revision");
  return json::Print(tree);
}

void Edits() {
  // A game without corrections: the tree an edit begins from holds the two members a save owns, first.
  const LoadedCorrections none;
  json::Node tree = CorrectionsTreeToEdit(none);
  expect(tree.Names() == std::vector<std::string>({"schema", "revision"}), "The tree of no corrections");
  // The first action takes the clock from the list in use, without its origin, which is a run's.
  Clock list_clock;
  list_clock.origin_ns = 300'000'000'000;
  list_clock.origin_source = "launch.start-time-ns";
  list_clock.frame_rate = {60000, 1001};
  list_clock.left_offset_ns = 0;
  list_clock.right_offset_ns = 12345678;
  list_clock.first_chapters = {"GX010001.MP4", "GX010002.MP4"};
  const int64_t first = AppendAction(
      &tree,
      none.corrections,
      {Stated(StatementKind::kOffShift, "17", 2817000, 2889000), Stated(StatementKind::kOn, "71", 2817000, 2889000)},
      list_clock);
  expect(first == 1, "The first action is 1");
  const auto printed = PrintCorrectionsForSave(none, tree);
  expect(printed.ok(), "The first action prints: " + Said(printed.status()));
  if (printed.ok())
    same(
        *printed,
        "{\n  \"schema\" : \"hstream-shift-corrections-v1\",\n  \"revision\" : 1,\n  \"clock\" : {\n    \"frame_rate\" : "
        "[\n      60000,\n      1001\n    ],\n    \"left_offset_ns\" : 0,\n    \"right_offset_ns\" : 12345678,\n    "
        "\"first_chapters\" : [\n      \"GX010001.MP4\",\n      \"GX010002.MP4\"\n    ]\n  },\n  \"redo\" : [],\n  "
        "\"statements\" : [\n    {\n      \"action\" : 1,\n      \"kind\" : \"off\",\n      \"scope\" : \"shift\",\n      "
        "\"side\" : \"home\",\n      \"number\" : \"17\",\n      \"start_ms\" : 2817000,\n      \"end_ms\" : 2889000,\n"
        "      \"created_utc\" : \"2026-12-29T18:04:11Z\"\n    },\n    {\n      \"action\" : 1,\n      \"kind\" : "
        "\"on\",\n      \"side\" : \"home\",\n      \"number\" : \"71\",\n      \"start_ms\" : 2817000,\n      "
        "\"end_ms\" : 2889000,\n      \"created_utc\" : \"2026-12-29T18:04:11Z\"\n    }\n  ]\n}\n",
        "what a first action writes");
  LoadedCorrections saved = Saved(none, tree);
  same(Actions(saved.corrections), "1:off-shift 17, 1:on 71", "the action's statements, in the order given");
  expect(!saved.corrections.statements[0].undone && saved.corrections.redo.empty(), "Applied, and nothing undone");

  // A list whose clock says nothing gives the document no clock.
  json::Node bare = CorrectionsTreeToEdit(none);
  AppendAction(&bare, none.corrections, {Stated(StatementKind::kOffSpan, "8", 1000, 2000)}, Clock{});
  expect(
      !bare.Member("clock") && Saved(none, bare).corrections.statements.size() == 1,
      "No clock from a list that has none");
  same(Actions(Saved(none, bare).corrections), "1:off-span 8", "an off of scope span");
  // An origin alone is nothing a game's corrections keep.
  Clock origin_only;
  origin_only.origin_ns = 5;
  origin_only.origin_source = "person";
  json::Node from_import = CorrectionsTreeToEdit(none);
  AppendAction(&from_import, none.corrections, {Stated(StatementKind::kOn, "8", 1000, 2000)}, origin_only);
  expect(!from_import.Member("clock"), "No clock from a list that states an origin and nothing else");

  // A second action has the next number; members a later build wrote stay where they are.
  tree = CorrectionsTreeToEdit(saved);
  tree.Set("later", json::Node::Text("kept"));
  tree.Member("statements").Element(0).Set("of_a_later_build", json::Node::Whole(7));
  const int64_t second =
      AppendAction(&tree, saved.corrections, {Stated(StatementKind::kOffSpan, "8", 912000, 925000)}, list_clock);
  expect(second == 2, "The second action is 2");
  saved = Saved(saved, tree);
  same(Actions(saved.corrections), "1:off-shift 17, 1:on 71, 2:off-span 8", "two actions");
  expect(saved.corrections.revision == 2, "The revision rose");
  expect(
      saved.document.Member("later").text() == "kept" &&
          saved.document.Member("statements").Element(0).Member("of_a_later_build").whole() == 7,
      "What a later build wrote is kept");
  // The clock the document has is kept as it is: a list that states another offset does not change it, and
  // a member the list has and the document lacks is gained.
  Clock moved = list_clock;
  moved.left_offset_ns = 400;
  moved.input_start_times = *json::Parse("{\"GX010001.MP4\": 12.5}");
  const LoadedCorrections fork = Again(saved);
  tree = CorrectionsTreeToEdit(fork);
  AppendAction(&tree, fork.corrections, {Stated(StatementKind::kOn, "8", 1, 2)}, moved);
  LoadedCorrections gained = Saved(fork, tree);
  expect(
      gained.corrections.clock.left_offset_ns == 0 && gained.corrections.clock.right_offset_ns == 12345678,
      "The document's own offsets stay");
  expect(
      gained.corrections.clock.input_start_times.Member("GX010001.MP4").real() == 12.5,
      "The source starts are gained from the list");
  expect(!gained.corrections.clock.origin_ns, "And still no origin");
  // A document begun against a list without a clock gains the whole clock later.
  LoadedCorrections trusted = Saved(none, bare);
  tree = CorrectionsTreeToEdit(trusted);
  AppendAction(&tree, trusted.corrections, {Stated(StatementKind::kOn, "8", 1, 2)}, list_clock);
  trusted = Saved(trusted, tree);
  expect(
      trusted.corrections.clock.right_offset_ns == 12345678 && trusted.corrections.clock.frame_rate.has_value() &&
          trusted.corrections.clock.first_chapters.size() == 2,
      "A clock gained at the second save");
  // The clock stands before what follows it where the document had none.
  expect(
      trusted.document.Names() == std::vector<std::string>({"schema", "revision", "redo", "statements", "clock"}),
      "A clock that is gained later stands where a new member stands: last");

  // Undo takes back the newest action whose statements are applied; redo brings back what was undone last.
  const std::string before_undo = WithoutRevision(saved);
  tree = CorrectionsTreeToEdit(saved);
  auto undone = UndoAction(&tree, saved.corrections);
  expect(undone.ok() && *undone == 2, "Undo takes back action 2");
  LoadedCorrections after = Saved(saved, tree);
  same(Actions(after.corrections), "1:off-shift 17, 1:on 71, -2:off-span 8", "after one undo");
  expect(after.corrections.redo == std::vector<int64_t>({2}), "And notes it");
  tree = CorrectionsTreeToEdit(after);
  undone = UndoAction(&tree, after.corrections);
  expect(undone.ok() && *undone == 1, "A second undo takes back action 1, both of its statements");
  after = Saved(after, tree);
  same(Actions(after.corrections), "-1:off-shift 17, -1:on 71, -2:off-span 8", "after two undos");
  expect(after.corrections.redo == std::vector<int64_t>({2, 1}), "In the order they were undone");
  tree = CorrectionsTreeToEdit(after);
  const auto nothing = UndoAction(&tree, after.corrections);
  expect(
      absl::IsNotFound(nothing.status()) &&
          nothing.status().message() ==
              "the game's corrections hold no statement that is applied: there is nothing to undo",
      "A third undo has nothing to take back: " + Said(nothing.status()));
  auto redone = RedoAction(&tree, after.corrections);
  expect(redone.ok() && *redone == 1, "Redo brings back what was undone last: action 1");
  after = Saved(after, tree);
  same(Actions(after.corrections), "1:off-shift 17, 1:on 71, -2:off-span 8", "after one redo");
  expect(after.corrections.redo == std::vector<int64_t>({2}), "Action 2 can still be brought back");
  tree = CorrectionsTreeToEdit(after);
  redone = RedoAction(&tree, after.corrections);
  expect(redone.ok() && *redone == 2, "And is");
  after = Saved(after, tree);
  // Two undos and two redos: the document is what it was, but for its revision.
  same(WithoutRevision(after), before_undo, "undo and redo back to the same bytes");
  expect(after.corrections.revision == saved.corrections.revision + 4, "Four saves later");
  tree = CorrectionsTreeToEdit(after);
  const auto no_redo = RedoAction(&tree, after.corrections);
  expect(
      absl::IsNotFound(no_redo.status()) &&
          no_redo.status().message() ==
              "the game's corrections hold no action that was undone and can be brought back: there is nothing to "
              "redo",
      "A redo with nothing undone: " + Said(no_redo.status()));

  // A new action empties the list of undone actions: what was undone stays undone.
  tree = CorrectionsTreeToEdit(after);
  undone = UndoAction(&tree, after.corrections);
  expect(undone.ok() && *undone == 2, "The newest action is taken back again");
  after = Saved(after, tree);
  tree = CorrectionsTreeToEdit(after);
  const int64_t third =
      AppendAction(&tree, after.corrections, {Stated(StatementKind::kOn, "9", 5000, 9000)}, list_clock);
  expect(third == 3, "The action after an undone one has the number after it, not the same");
  after = Saved(after, tree);
  same(Actions(after.corrections), "1:off-shift 17, 1:on 71, -2:off-span 8, 3:on 9", "a new action after an undo");
  expect(after.corrections.redo.empty(), "Nothing is left to bring back");
  tree = CorrectionsTreeToEdit(after);
  expect(absl::IsNotFound(RedoAction(&tree, after.corrections).status()), "So a redo finds nothing");
  // Undo then passes over the undone action to the newest one that is applied.
  undone = UndoAction(&tree, after.corrections);
  expect(undone.ok() && *undone == 3, "Undo takes back the new action");
  after = Saved(after, tree);
  tree = CorrectionsTreeToEdit(after);
  undone = UndoAction(&tree, after.corrections);
  expect(undone.ok() && *undone == 1, "And then action 1, past the one undone before");
  after = Saved(after, tree);
  expect(after.corrections.redo == std::vector<int64_t>({3, 1}), "What can be brought back is those two");

  // A document a hand wrote with one statement of an action undone: undo takes back the rest of it, and the
  // list of undone actions is made where the document has none.
  LoadedCorrections partly;
  const std::string hand =
      "{\"schema\": \"hstream-shift-corrections-v1\", \"revision\": 1, \"statements\": [{\"action\": 4, \"kind\": "
      "\"on\", \"side\": \"home\", \"number\": \"17\", \"start_ms\": 1, \"end_ms\": 2, \"created_utc\": "
      "\"2026-12-29T18:04:11Z\", \"void\": true}, {\"action\": 4, \"kind\": \"on\", \"side\": \"home\", \"number\": "
      "\"18\", \"start_ms\": 1, \"end_ms\": 2, \"created_utc\": \"2026-12-29T18:04:11Z\"}]}";
  partly.corrections = *ParseCorrections(hand);
  partly.document = *json::Parse(hand);
  tree = CorrectionsTreeToEdit(partly);
  undone = UndoAction(&tree, partly.corrections);
  expect(undone.ok() && *undone == 4, "An action that is half undone is undone whole");
  partly = Saved(partly, tree);
  same(Actions(partly.corrections), "-4:on 17, -4:on 18", "both of its statements");
  expect(partly.corrections.redo == std::vector<int64_t>({4}), "And the list of undone actions is made");
  // The action after actions that do not follow each other is one more than the highest.
  tree = CorrectionsTreeToEdit(partly);
  expect(
      AppendAction(&tree, partly.corrections, {Stated(StatementKind::kOn, "9", 1, 2)}, Clock{}) == 5,
      "After 4 comes 5");
}
} // namespace

int main() {
  ::alarm(60);
  Reads();
  Refusals();
  Limits();
  Saves();
  Clocks();
  Edits();
  if (ok)
    std::cout << "shift_corrections_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
