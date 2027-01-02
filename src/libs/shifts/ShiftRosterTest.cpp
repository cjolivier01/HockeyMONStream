// A game's roster as a document: what is read, what is refused and by which member, the limits, the hash a
// list records, a side as a person types it, the edits a command makes and what they keep, what a save
// writes and when a save is refused. Every game and number is made up.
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

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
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
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-roster-XXXXXX";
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
  "schema": "hstream-shift-roster-v1",
  "revision": 3,
  "own": "home",
  "teams": {
    "home": {"players": [
      {"number": "4"}, {"number": "8"}, {"number": "17"},
      {"number": "22", "known_as": {"scoresheet": "52"}},
      {"number": "31", "role": "goalie", "known_as": {"analyst": "1"}},
      {"number": "u1"},
      {"number": "9", "dressed": false}
    ]},
    "away": {"players": [{"number": "12"}, {"number": "27"}, {"number": "35", "role": "goalie"}]}
  }
}
)";
// What a list records of it, worked out apart from this library: the SHA-256 of the line
// `hstream-shift-roster-numbers-v1` and then one line `SIDE NUMBER ROLE dressed|not-dressed` a player, home
// before away and a side's players by their number as text.
constexpr char kExampleHash[] = "989eee3a64e7d44debaadc577bb9aae5bcde1807243d129b8d661b41215e52e2";
constexpr char kEmptyHash[] = "2acebe26557b1c7a9a842682a016f7e87beef1f73b9988af57da2c7fcdec3402";

// A roster whose home side is these players, each written as a JSON object.
std::string Home(const std::string& players, const std::string& more = "") {
  return "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1" + more +
      ", \"teams\": {\"home\": {\"players\": [" + players + "]}}}";
}

bool Refused(const std::string& text, const std::string& says) {
  const auto read = ParseRoster(text);
  const bool refused = absl::IsInvalidArgument(read.status()) && read.status().message().find(says) == 0;
  if (!refused)
    std::cerr << "  (it said: " << Said(read.status()) << ")\n";
  return refused;
}

// A side as its players are typed, for a comparison in one line.
std::string Side(const std::vector<RosterPlayer>& players) {
  return PrintRosterSide(players);
}

void Reads() {
  const auto read = ParseRoster(kExample);
  expect(read.ok(), "The example is read: " + Said(read.status()));
  if (!read.ok())
    return;
  expect(read->revision == 3 && read->own == "home", "Its revision and its own side");
  same(Side(read->home), "4,8,17,22,g31,u1,x9", "its home side, in the document's order");
  same(Side(read->away), "12,27,g35", "its away side");
  expect(read->home[3].scoresheet == "52" && read->home[3].analyst.empty(), "A scoresheet's number for 22");
  expect(
      read->home[4].analyst == "1" && read->home[4].scoresheet.empty() && read->home[4].goalie, "An analyst's for 31");
  expect(!read->home[6].dressed && read->home[5].dressed && !read->home[5].goalie, "A scratch, and a player like most");
  expect(&read->side("home") == &read->home && &read->side("away") == &read->away, "A side by its name");
  expect(ValidateRoster(*read).ok(), "What is read holds");

  // The least document: no own side, no side at all.
  const auto bare = ParseRoster("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": {}}");
  expect(
      bare.ok() && bare->own.empty() && bare->home.empty() && bare->away.empty() && bare->revision == 1,
      "The least document: " + Said(bare.status()));
  // A side without players is allowed: its numbers are taken from what was read.
  const auto empty = ParseRoster(
      "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 2, \"own\": \"away\", \"teams\": {\"home\": "
      "{\"players\": []}, \"away\": {\"players\": [{\"number\": \"07\"}, {\"number\": \"7\"}, {\"number\": \"00\"}]}}}");
  expect(empty.ok() && empty->home.empty() && Side(empty->away) == "07,7,00", "An empty side: " + Said(empty.status()));
  // A role and a dressed mark that say what a player without them is.
  const auto stated = ParseRoster(Home("{\"number\": \"5\", \"role\": \"skater\", \"dressed\": true}"));
  expect(stated.ok() && !stated->home[0].goalie && stated->home[0].dressed, "A skater who is dressed, said so");
  // The same number on both sides is two players.
  expect(
      ParseRoster("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": {\"home\": {\"players\": "
                  "[{\"number\": \"8\"}]}, \"away\": {\"players\": [{\"number\": \"8\"}]}}}")
          .ok(),
      "A number both sides wear");
  // Members of a later build are passed over, wherever they stand.
  expect(
      ParseRoster(Home("{\"number\": \"5\", \"later\": [1], \"known_as\": {\"league\": \"55\"}}", ", \"later\": {}"))
          .ok(),
      "Members this build does not know");
  expect(
      ParseRoster("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": {\"home\": {\"players\": [], "
                  "\"later\": 1}, \"third\": {\"players\": 5}}}")
          .ok(),
      "A member of a side, and a third team, of a later build");
  // A whole number may be written as a real.
  expect(
      ParseRoster("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 4.0, \"teams\": {}}")->revision == 4, "4.0");
  // A game without the file has no roster.
  const Roster none;
  expect(none.revision == 0 && none.own.empty() && ValidateRoster(none).ok(), "No roster");
}

void Refusals() {
  // The document itself.
  const absl::Status no_json = ParseRoster("{").status();
  expect(absl::IsDataLoss(no_json) && no_json.message().find("is not JSON: ") == 0, "Not JSON: " + Said(no_json));
  expect(absl::IsDataLoss(ParseRoster("").status()), "An empty text");
  expect(Refused("[]", "is not a game's roster: it is not an object"), "A document that is no object");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-roster-v2\", \"teams\": {}}",
          "is not a game's roster this build reads: its schema is hstream-shift-roster-v2, and this build reads "
          "hstream-shift-roster-v1"),
      "Another schema is refused by its name");
  expect(
      Refused("{\"schema\": \"hstream-shift-corrections-v1\"}", "is not a game's roster this build reads"),
      "A game's corrections are no roster");
  expect(Refused("{\"teams\": {}}", "is not a game's roster: it has no schema"), "No schema");
  expect(Refused("{\"schema\": \"hstream-shift-roster-v1\", \"teams\": {}}", "revision is missing"), "No revision");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 0, \"teams\": {}}",
          "revision must be a whole number from 1 to 1099511627776"),
      "A saved roster has a revision of 1 or more");
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1099511627777, \"teams\": {}}",
          "revision must be a whole number from 1 to 1099511627776"),
      "A revision past the highest");
  expect(
      ParseRoster("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1099511627776, \"teams\": {}}").ok(),
      "The highest revision there is");
  expect(Refused("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1}", "teams is missing"), "No teams");
  expect(
      Refused("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": []}", "teams must be an object"),
      "Teams that are a list");
  for (const std::string own : {"\"guest\"", "\"\"", "\"Home\"", "\"home \""})
    expect(
        Refused(
            "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"own\": " + own + ", \"teams\": {}}",
            "own must be home or away"),
        "An own side written " + own);
  expect(
      Refused(
          "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"own\": 1, \"teams\": {}}", "own must be text"),
      "An own side that is a number");
  expect(
      ParseRoster("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"own\": \"away\", \"teams\": {}}")
              ->own == "away",
      "Away as the own side");
  // A side.
  const auto side = [](const std::string& value) {
    return "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": {\"away\": " + value + "}}";
  };
  expect(Refused(side("[]"), "teams.away must be an object"), "A side that is a list");
  expect(Refused(side("{}"), "teams.away.players is missing"), "A side without its players");
  expect(Refused(side("{\"players\": {}}"), "teams.away.players must be a list"), "Players that are no list");
  expect(
      Refused(side("{\"players\": [\"12\"]}"), "teams.away.players[0] must be an object"), "A player that is a text");

  // Each member of a player, by its place.
  const std::string number = "teams.home.players[0].number must be a player's number: one or two digits, or u1 to u9";
  const std::vector<std::pair<std::string, std::string>> faults = {
      {"{}", "teams.home.players[0].number is missing"},
      {"{\"number\": 17}", "teams.home.players[0].number must be text"},
      {"{\"number\": \"117\"}", number},
      {"{\"number\": \"\"}", number},
      {"{\"number\": \"u0\"}", number},
      {"{\"number\": \"g31\"}", number},
      {"{\"number\": \"17 SOMEBODY\"}", number},
      {"{\"number\": \"17\", \"role\": \"coach\"}", "teams.home.players[0].role must be skater or goalie"},
      {"{\"number\": \"17\", \"role\": \"Goalie\"}", "teams.home.players[0].role must be skater or goalie"},
      {"{\"number\": \"17\", \"role\": \"\"}", "teams.home.players[0].role must be skater or goalie"},
      {"{\"number\": \"17\", \"role\": 1}", "teams.home.players[0].role must be text"},
      {"{\"number\": \"17\", \"dressed\": \"no\"}", "teams.home.players[0].dressed must be true or false"},
      {"{\"number\": \"17\", \"dressed\": 0}", "teams.home.players[0].dressed must be true or false"},
      {"{\"number\": \"17\", \"known_as\": \"52\"}", "teams.home.players[0].known_as must be an object"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": 52}}",
       "teams.home.players[0].known_as.scoresheet must be text"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"\"}}",
       "teams.home.players[0].known_as.scoresheet must be a number of one or two digits"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"u1\"}}",
       "teams.home.players[0].known_as.scoresheet must be a number of one or two digits"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"123\"}}",
       "teams.home.players[0].known_as.scoresheet must be a number of one or two digits"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"5a\"}}",
       "teams.home.players[0].known_as.scoresheet must be a number of one or two digits"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"a5\"}}",
       "teams.home.players[0].known_as.scoresheet must be a number of one or two digits"},
      {"{\"number\": \"17\", \"known_as\": {\"analyst\": \"SOMEBODY\"}}",
       "teams.home.players[0].known_as.analyst must be a number of one or two digits"},
      {"{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"52\", \"analyst\": 1}}",
       "teams.home.players[0].known_as.analyst must be text"},
  };
  for (const auto& [player, says] : faults)
    expect(Refused(Home(player), says), "A player written " + player);
  expect(
      ParseRoster(Home("{\"number\": \"17\", \"known_as\": {\"scoresheet\": \"5\", \"analyst\": \"05\"}}")).ok(),
      "One digit and two as another source's number");
  expect(ParseRoster(Home("{\"number\": \"17\", \"known_as\": {}}")).ok(), "Known as nothing else");
  // A number is once on its side; the fault names the second.
  expect(
      Refused(
          Home("{\"number\": \"17\"}, {\"number\": \"8\"}, {\"number\": \"17\", \"role\": \"goalie\"}"),
          "teams.home.players[2].number is a number the side already holds"),
      "A number twice on a side");
  expect(ParseRoster(Home("{\"number\": \"7\"}, {\"number\": \"07\"}")).ok(), "7 and 07 are two numbers");
  // The first fault is the one that is said.
  expect(
      Refused(Home("{\"number\": \"x\"}, {\"number\": \"y\"}"), "teams.home.players[0].number"),
      "Of two faults the first is said");
}

void Limits() {
  const auto many = [](size_t count) {
    // Numbers 00 to 63 and, past them, u1 on: all different up to 73.
    std::string players;
    for (size_t i = 0; i < count; ++i) {
      const std::string number = i < 64 ? std::to_string(100 + i).substr(1) : "u" + std::to_string(i - 63);
      players += std::string(i ? "," : "") + "{\"number\": \"" + number + "\"}";
    }
    return players;
  };
  const auto most = ParseRoster(Home(many(kMaximumPlayersASide)));
  expect(most.ok() && most->home.size() == 64, "64 players a side are read: " + Said(most.status()));
  expect(Refused(Home(many(kMaximumPlayersASide + 1)), "teams.home.players holds more than 64 entries"), "One more");
  Roster built;
  built.revision = 1;
  for (size_t i = 0; i < kMaximumPlayersASide; ++i)
    built.away.push_back({std::to_string(100 + i).substr(1)});
  expect(ValidateRoster(built).ok(), "64 players hold");
  built.away.push_back({"u1"});
  expect(
      ValidateRoster(built).message() == "teams.away.players holds more than 64 entries",
      "One more breaks the rule: " + Said(ValidateRoster(built)));
  // The file's size: 64 KiB at most, however it is filled.
  std::string large = "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": {}";
  large += std::string(kMaximumRosterBytes - large.size() - 1, ' ') + "}";
  expect(large.size() == kMaximumRosterBytes && ParseRoster(large).ok(), "64 KiB are read");
  expect(Refused(large + " ", "is larger than a game's roster (65536 bytes at most)"), "A byte more is refused");
  expect(kMaximumRosterBytes == 65536 && kMaximumPlayersASide == 64, "The limits as the document states them");

  // The rules on a structure, where no text stands before them.
  Roster wrong;
  wrong.revision = -1;
  expect(ValidateRoster(wrong).message().find("revision must be a whole number from 0 to") == 0, "A revision below 0");
  wrong.revision = 1;
  wrong.own = "guest";
  expect(ValidateRoster(wrong).message() == "own must be home or away", "An own side that is none");
  wrong.own = "away";
  wrong.home = {{"17"}, {"u9"}, {"17"}};
  expect(
      ValidateRoster(wrong).message() == "teams.home.players[2].number is a number the side already holds",
      "A number twice: " + Said(ValidateRoster(wrong)));
  wrong.home = {{"17"}, {"170"}};
  expect(
      ValidateRoster(wrong).message().find("teams.home.players[1].number must be a player's number") == 0,
      "A number that is none");
  wrong.home = {{"17"}};
  wrong.home[0].scoresheet = "u1";
  expect(
      ValidateRoster(wrong).message() ==
          "teams.home.players[0].known_as.scoresheet must be a number of one or two digits",
      "A scoresheet's number that is none");
  wrong.home[0].scoresheet = "52";
  wrong.home[0].analyst = "111";
  expect(
      ValidateRoster(wrong).message() == "teams.home.players[0].known_as.analyst must be a number of one or two digits",
      "An analyst's number that is none");
  wrong.home[0].analyst = "1";
  expect(ValidateRoster(wrong).ok(), "And the roster that holds");
}

void Hash() {
  const Roster example = *ParseRoster(kExample);
  same(RosterSha256(example), kExampleHash, "the example's hash");
  same(RosterSha256(Roster{}), kEmptyHash, "the hash of no roster");
  // What another source calls a player, the own side, the revision and the order the numbers were typed in
  // leave it as it is.
  Roster other = example;
  other.home[0].scoresheet = "44";
  other.home[1].analyst = "9";
  other.own = "away";
  other.revision = 77;
  std::swap(other.home[0], other.home[6]);
  std::swap(other.away[0], other.away[2]);
  same(RosterSha256(other), kExampleHash, "the hash with other numbers of other sources, another own side and order");
  // Every number, role and dressed mark changes it, and so does the side a player is on.
  const auto changed = [&](const std::string& what, void (*change)(Roster*)) {
    Roster roster = example;
    change(&roster);
    expect(RosterSha256(roster) != kExampleHash, what + " changes the hash");
  };
  changed("A number more", [](Roster* roster) { roster->home.push_back({"44"}); });
  changed("A number less", [](Roster* roster) { roster->away.pop_back(); });
  changed("Another number", [](Roster* roster) { roster->home[0].number = "5"; });
  changed("A goalie who is none", [](Roster* roster) { roster->home[4].goalie = false; });
  changed("A skater who is a goalie", [](Roster* roster) { roster->home[0].goalie = true; });
  changed("A scratch who plays", [](Roster* roster) { roster->home[6].dressed = true; });
  changed("A player who does not", [](Roster* roster) { roster->away[0].dressed = false; });
  changed("A player on the other side", [](Roster* roster) {
    roster->away.push_back(roster->home[0]);
    roster->home.erase(roster->home.begin());
  });
  // The two sides are told apart also where one is empty.
  Roster home_only, away_only;
  home_only.home = {{"17"}};
  away_only.away = {{"17"}};
  expect(RosterSha256(home_only) != RosterSha256(away_only), "17 at home is not 17 away");
}

void Typed() {
  const std::string how =
      "a side is written as numbers with commas between them, 64 at most, each one or two digits or u1 to u9 and each "
      "once, g before a goalie's and x before the number of a player who is not dressed: 4,8,17,22,g31,u1,x9";
  const auto parsed = ParseRosterSide("4,8,17,22,g31,u1,x9");
  expect(parsed.ok() && parsed->size() == 7, "The example's side: " + Said(parsed.status()));
  if (parsed.ok()) {
    expect((*parsed)[4].goalie && (*parsed)[4].dressed && (*parsed)[4].number == "31", "g marks a goalie");
    expect(
        !(*parsed)[6].goalie && !(*parsed)[6].dressed && (*parsed)[6].number == "9", "x a player who is not dressed");
    expect(!(*parsed)[0].goalie && (*parsed)[0].dressed, "A number alone is a skater who plays");
    same(Side(*parsed), "4,8,17,22,g31,u1,x9", "a side printed as it was typed");
  }
  expect(ParseRosterSide("").ok() && ParseRosterSide("")->empty(), "An empty text is a side without players");
  for (const std::string text : {"4", "07,7,00", "u1,u9", "g1", "x1", "xg31", "gx31", "gu1", "xu2", "99"}) {
    const auto side = ParseRosterSide(text);
    expect(side.ok(), "A side written " + text + ": " + Said(side.status()));
  }
  // Both marks in either order are one player, printed x first.
  same(Side(*ParseRosterSide("gx31")), "xg31", "a goalie who is not dressed");
  expect((*ParseRosterSide("xg31"))[0].goalie && !(*ParseRosterSide("xg31"))[0].dressed, "Both marks");
  for (const std::string text :
       {" 4",     "4 ",    "4, 8", "4,,8", "4,",  ",4",    ",",   "gg31", "xx9", "gxg1", "g",
        "x",      "117",   "u0",   "u10",  "4,4", "07,07", "G31", "X9",   "4;8", "4.8",  "four",
        "g31,31", "x9,g9", "-4",   "+4",   "4\n", "u",     "1u",  "g,4",  "4,x"}) {
    const auto side = ParseRosterSide(text);
    expect(
        absl::IsInvalidArgument(side.status()) && side.status().message() == how,
        "A side written [" + text + "] is refused: " + Said(side.status()));
  }
  // 64 numbers are a side, and one more is none.
  std::string most;
  for (int i = 0; i < 64; ++i)
    most += std::string(i ? "," : "") + std::to_string(100 + i).substr(1);
  expect(ParseRosterSide(most).ok() && ParseRosterSide(most)->size() == 64, "64 numbers");
  expect(absl::IsInvalidArgument(ParseRosterSide(most + ",u1").status()), "65 numbers");
  same(Side({}), "", "no players printed");
}

// A loaded roster of a text, as LoadRoster gives one of a file.
LoadedRoster Loaded(const std::string& text) {
  LoadedRoster loaded;
  loaded.roster = *ParseRoster(text);
  loaded.document = *json::Parse(text);
  loaded.sha256 = json::Sha256Hex(text);
  return loaded;
}

void Edits() {
  // A game without a roster: the first side makes the document.
  LoadedRoster none;
  json::Node tree = RosterTreeToEdit(none);
  expect(
      tree.Names() == std::vector<std::string>({"schema", "revision"}),
      "The tree of no roster holds the two members a save owns, first");
  SetRosterSide(&tree, "home", *ParseRosterSide("4,g31,x9"));
  auto text = PrintRosterForSave(none, tree);
  expect(text.ok(), "A first roster prints: " + Said(text.status()));
  if (text.ok()) {
    same(
        *text,
        "{\n  \"schema\" : \"hstream-shift-roster-v1\",\n  \"revision\" : 1,\n  \"teams\" : {\n    \"home\" : {\n      "
        "\"players\" : [\n        {\n          \"number\" : \"4\"\n        },\n        {\n          \"number\" : \"31\",\n"
        "          \"role\" : \"goalie\"\n        },\n        {\n          \"number\" : \"9\",\n          \"dressed\" : "
        "false\n        }\n      ]\n    }\n  }\n}\n",
        "the first roster's bytes");
    const auto read = ParseRoster(*text);
    expect(read.ok() && read->revision == 1 && Side(read->home) == "4,g31,x9" && read->away.empty(), "Read back");
  }

  // A loaded roster: a side typed again keeps what the document says of a player whose number stays, in the
  // order typed, takes the others away and sets or removes the two marks.
  LoadedRoster example = Loaded(kExample);
  tree = RosterTreeToEdit(example);
  expect(json::Print(tree) == json::Print(example.document), "The tree of a loaded roster is its document");
  tree.Set("later", json::Node::Text("kept"));
  tree.Member("teams").Member("home").Set("colour", json::Node::Text("kept too"));
  tree.Member("teams").Member("home").Member("players").Element(3).Set("later", json::Node::Whole(5));
  SetRosterSide(&tree, "home", *ParseRosterSide("g22,31,17,x4,44"));
  text = PrintRosterForSave(example, tree);
  expect(text.ok(), "The edited roster prints: " + Said(text.status()));
  if (text.ok()) {
    const auto read = ParseRoster(*text);
    expect(read.ok() && read->revision == 4 && read->own == "home", "The next revision, the own side as it was");
    if (read.ok()) {
      same(Side(read->home), "g22,31,17,x4,44", "the side as it was typed again");
      same(Side(read->away), "12,27,g35", "the other side as it was");
      expect(read->home[0].scoresheet == "52" && read->home[1].analyst == "1", "What other sources call 22 and 31");
    }
    const json::Node saved = *json::Parse(*text);
    const json::Node players = saved.Member("teams").Member("home").Member("players");
    expect(saved.Member("later").text() == "kept", "A member of a later build stays");
    expect(saved.Member("teams").Member("home").Member("colour").text() == "kept too", "And one of a side");
    expect(players.Element(0).Member("later").whole() == 5, "And one of a player whose number stays");
    expect(
        players.Element(0).Member("role").text() == "goalie" && !players.Element(1).Member("role"),
        "A goalie's mark is set, and removed from a player who is none any more");
    expect(
        players.Element(3).Member("dressed").IsTruth() && !players.Element(3).Member("dressed").truth() &&
            !players.Element(2).Member("dressed"),
        "A scratch is marked, and a player who plays has no mark");
    expect(players.Size() == 5 && players.Element(4).Names() == std::vector<std::string>({"number"}), "A new player");
  }
  // A scratch who plays again loses the mark.
  example = Loaded(kExample);
  tree = RosterTreeToEdit(example);
  SetRosterSide(&tree, "home", *ParseRosterSide("9"));
  expect(
      !tree.Member("teams").Member("home").Member("players").Element(0).Member("dressed"),
      "The mark of a scratch goes when he is typed without it");
  // A side nobody had is made; an empty one stays a side.
  SetRosterSide(&tree, "away", {});
  expect(ParseRoster(*PrintRosterForSave(example, tree))->away.empty(), "A side typed empty has no players");
  expect(tree.Member("teams").Member("away").Member("players").IsArray(), "And is still a list");

  // The own side.
  example = Loaded(kExample);
  tree = RosterTreeToEdit(example);
  SetRosterOwn(&tree, "away");
  expect(ParseRoster(*PrintRosterForSave(example, tree))->own == "away", "The own side set");
  json::Node fresh = RosterTreeToEdit(none);
  SetRosterOwn(&fresh, "home");
  // A roster that says its own side and no team is none: a save needs the teams.
  expect(
      PrintRosterForSave(none, fresh).status().message() == "the roster to save: teams is missing",
      "An own side alone is no roster: " + Said(PrintRosterForSave(none, fresh).status()));
  SetRosterSide(&fresh, "home", {});
  expect(PrintRosterForSave(none, fresh).ok(), "With a side it is one");

  // The own side of another game's roster, copied to a side of this game's: the owner's players, wherever
  // they stand there, with what the other document says of each.
  const LoadedRoster season = Loaded(kExample);
  LoadedRoster here = Loaded(
      "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 8, \"own\": \"away\", \"teams\": {\"home\": {\"players\": "
      "[{\"number\": \"90\"}]}, \"away\": {\"players\": [{\"number\": \"91\"}]}}}");
  tree = RosterTreeToEdit(here);
  expect(CopyRosterOwnSide(&tree, "away", season).ok(), "The season's players are copied");
  const auto copied = ParseRoster(*PrintRosterForSave(here, tree));
  expect(copied.ok(), "The copy holds: " + Said(copied.status()));
  if (copied.ok()) {
    same(Side(copied->away), "4,8,17,22,g31,u1,x9", "the other game's home side as this game's away side");
    same(Side(copied->home), "90", "this game's other side as it was");
    expect(copied->away[3].scoresheet == "52" && copied->own == "away" && copied->revision == 9, "With their members");
  }
  // The other roster has to say which side is the owner's.
  LoadedRoster no_own = Loaded(
      "{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"teams\": {\"home\": "
      "{\"players\": [{\"number\": \"5\"}]}}}");
  json::Node untouched = RosterTreeToEdit(here);
  const std::string before = json::Print(untouched);
  const absl::Status refused = CopyRosterOwnSide(&untouched, "home", no_own);
  expect(
      absl::IsFailedPrecondition(refused) &&
          refused.message() ==
              "the roster to copy from says no own side, so it does not say which of its players are the owner's",
      "A roster without an own side is not copied from: " + Said(refused));
  expect(json::Print(untouched) == before, "And nothing is changed");
  // An own side the other roster does not list is a side without players.
  const LoadedRoster empty_own =
      Loaded("{\"schema\": \"hstream-shift-roster-v1\", \"revision\": 1, \"own\": \"away\", \"teams\": {}}");
  json::Node emptied = RosterTreeToEdit(Loaded(kExample));
  expect(CopyRosterOwnSide(&emptied, "home", empty_own).ok(), "An own side without players is copied");
  expect(emptied.Member("teams").Member("home").Member("players").Size() == 0, "As no players");

  // What a save refuses to print.
  expect(
      PrintRosterForSave(none, json::Node::Array()).status().message() == "the roster to save is not an object",
      "A tree that is no object");
  expect(absl::IsInvalidArgument(PrintRosterForSave(none, json::Node()).status()), "No tree at all");
  json::Node twice = RosterTreeToEdit(none);
  SetRosterSide(&twice, "home", {{"17"}, {"17"}});
  expect(
      PrintRosterForSave(none, twice).status().message() ==
          "the roster to save: teams.home.players[1].number is a number the side already holds",
      "A tree that breaks a rule: " + Said(PrintRosterForSave(none, twice).status()));
  json::Node heavy = RosterTreeToEdit(none);
  SetRosterSide(&heavy, "home", {});
  heavy.Set("later", json::Node::Text(std::string(kMaximumRosterBytes, 'a')));
  expect(
      PrintRosterForSave(none, heavy).status().message() ==
          "the roster to save: is larger than a game's roster (65536 bytes at most)",
      "A tree larger than a roster: " + Said(PrintRosterForSave(none, heavy).status()));
  // A save sets the schema and the revision whatever the tree says of them.
  json::Node stale =
      *json::Parse("{\"schema\": \"something-else\", \"revision\": 500, \"teams\": {\"home\": {\"players\": []}}}");
  const auto fixed = PrintRosterForSave(example, stale);
  expect(fixed.ok() && ParseRoster(*fixed)->revision == 4, "The schema and the revision are the save's");
}

void Saves() {
  const fs::path game = Scratch() / "game-a";
  fs::create_directories(game);
  const fs::path file = RosterPath(game);
  expect(file == game / "_hockeymon" / "shifts" / "roster.json", "Where a game's roster is: " + file.string());
  // A game without the file has no roster, and that is no fault.
  auto loaded = LoadRoster(file);
  expect(loaded.ok() && loaded->roster.revision == 0 && loaded->sha256.empty() && !loaded->document, "No roster yet");
  auto lock = ShiftLock::Take(game, Waiting{});
  expect(lock.ok(), "The shift lock: " + Said(lock.status()));
  if (!lock.ok() || !loaded.ok())
    return;
  json::Node tree = RosterTreeToEdit(*loaded);
  SetRosterSide(&tree, "home", *ParseRosterSide("4,8,g31"));
  SetRosterOwn(&tree, "home");
  expect(SaveRoster(lock->get(), game, *loaded, tree).ok(), "The first save");
  loaded = LoadRoster(file);
  expect(
      loaded.ok() && loaded->roster.revision == 1 && loaded->roster.own == "home" &&
          Side(loaded->roster.home) == "4,8,g31" && loaded->sha256 == json::Sha256Hex(Slurp(file)),
      "What was saved is read: " + Said(loaded.status()));
  // A second save from what was read gives the next revision.
  tree = RosterTreeToEdit(*loaded);
  SetRosterSide(&tree, "away", *ParseRosterSide("12"));
  expect(SaveRoster(lock->get(), game, *loaded, tree).ok(), "The second save");
  const std::string second = Slurp(file);
  expect(ParseRoster(second)->revision == 2 && Side(ParseRoster(second)->away) == "12", "Revision 2");
  // A save from what is no longer the file is refused, and writes nothing.
  const std::string words = "Another editor saved this roster. Reopen before saving.";
  absl::Status status = SaveRoster(lock->get(), game, *loaded, tree);
  expect(absl::IsAborted(status) && status.message() == words, "A save over another's is refused: " + Said(status));
  expect(Slurp(file) == second, "And the file is as the other left it");
  // So is one that began without a file where there is one now, and one whose file is gone.
  status = SaveRoster(lock->get(), game, LoadedRoster{}, tree);
  expect(absl::IsAborted(status) && status.message() == words, "A first save where a roster appeared: " + Said(status));
  loaded = LoadRoster(file);
  fs::remove(file);
  status = SaveRoster(lock->get(), game, *loaded, RosterTreeToEdit(*loaded));
  expect(absl::IsAborted(status) && !fs::exists(file), "A save of a roster that was removed: " + Said(status));
  // A file that cannot be read when the save looks at it again is that failure, not another editor's save.
  Spit(file, second);
  loaded = LoadRoster(file);
  Spit(file, second + std::string(kMaximumRosterBytes, ' '));
  status = SaveRoster(lock->get(), game, *loaded, RosterTreeToEdit(*loaded));
  expect(
      !status.ok() && !absl::IsAborted(status) && status.message().find("a game's roster") != std::string::npos,
      "A roster that grew past what is read: " + Said(status));
  // The rule alone, as an editor that holds a document asks it.
  LoadedRoster held = Loaded(kExample);
  expect(CheckNoCompetingRosterSave(held, std::string(kExample)).ok(), "The file as it was loaded");
  expect(absl::IsAborted(CheckNoCompetingRosterSave(held, std::string(kExample) + " ")), "One byte more");
  expect(absl::IsAborted(CheckNoCompetingRosterSave(held, std::nullopt)), "No file any more");
  expect(CheckNoCompetingRosterSave(LoadedRoster{}, std::nullopt).ok(), "No file then and none now");
  expect(absl::IsAborted(CheckNoCompetingRosterSave(LoadedRoster{}, std::string("{}"))), "A file where none was");

  // A file that cannot be read as a roster is said with its path, and a save over it does not happen.
  Spit(file, "{\"schema\": \"hstream-shift-roster-v9\"}");
  const auto other = LoadRoster(file);
  expect(
      absl::IsInvalidArgument(other.status()) &&
          other.status().message() ==
              file.string() +
                  ": is not a game's roster this build reads: its schema is hstream-shift-roster-v9, and "
                  "this build reads hstream-shift-roster-v1",
      "A roster of another schema: " + Said(other.status()));
  Spit(file, "{\"schema\"");
  const auto damaged = LoadRoster(file);
  expect(
      absl::IsDataLoss(damaged.status()) && damaged.status().message().find(file.string() + ": is not JSON: ") == 0,
      "A damaged roster: " + Said(damaged.status()));
  Spit(file, std::string(kMaximumRosterBytes + 1, ' '));
  const auto large = LoadRoster(file);
  expect(
      absl::IsInvalidArgument(large.status()) &&
          large.status().message() == file.string() + " is larger than a game's roster (65536 bytes at most)",
      "A roster that is too large: " + Said(large.status()));
  // A save that breaks a rule writes nothing.
  fs::remove(file);
  json::Node twice = RosterTreeToEdit(LoadedRoster{});
  SetRosterSide(&twice, "home", {{"17"}, {"17"}});
  status = SaveRoster(lock->get(), game, LoadedRoster{}, twice);
  expect(
      absl::IsInvalidArgument(status) && !fs::exists(file),
      "A roster that breaks a rule is not saved: " + Said(status));
}

// What another source calls a player: said, said again, taken away, and what that leaves as it was.
void KnownAs() {
  const LoadedRoster example = Loaded(kExample);
  json::Node tree = RosterTreeToEdit(example);
  const auto known = [&](const char* source, const char* side, const char* number, const char* other) {
    return Said(SetRosterKnownAs(&tree, source, {side, number}, other));
  };
  // What the document then says of a player's two other numbers, `scoresheet/analyst`.
  const auto of = [&](const char* side, const char* number) -> std::string {
    const auto text = PrintRosterForSave(example, tree);
    const auto read = text.ok() ? ParseRoster(*text) : absl::StatusOr<Roster>(text.status());
    if (!read.ok())
      return Said(read.status());
    for (const RosterPlayer& player : read->side(side))
      if (player.number == number)
        return player.scoresheet + "/" + player.analyst;
    return "no such player";
  };
  same(known("scoresheet", "home", "17", "71"), "OK", "A number a scoresheet lists a player under");
  same(of("home", "17"), "71/", "It is in the document");
  same(known("scoresheet", "home", "22", "25"), "OK", "Another number for a player who had one");
  same(known("analyst", "home", "22", "2"), "OK", "And a second source beside it");
  same(of("home", "22"), "25/2", "Both");
  same(known("analyst", "away", "35", "1"), "OK", "The other side may use a number this side uses");
  same(of("away", "35"), "/1", "The other side's player");
  same(known("analyst", "home", "4", "25"), "OK", "A number of one source may be another player's in the other");
  same(known("scoresheet", "home", "u1", "07"), "OK", "A sweater without a number has one on a scoresheet");
  same(of("home", "u1"), "07/", "With its zero");
  // The hash a list records of the roster it was made with is of the numbers worn, and is as it was: what a
  // source calls a player makes no list look stale. The document's other members are as they were too.
  const auto text = PrintRosterForSave(example, tree);
  expect(text.ok(), "The roster prints: " + Said(text.status()));
  if (text.ok()) {
    const auto read = ParseRoster(*text);
    expect(read.ok() && read->revision == 4 && read->own == "home", "The next revision, the own side as it was");
    if (read.ok()) {
      same(RosterSha256(*read), kExampleHash, "the hash a list records, after six numbers of other sources");
      same(Side(read->home), "4,8,17,22,g31,u1,x9", "the home side as it was");
      same(Side(read->away), "12,27,g35", "the away side as it was");
    }
  }
  // Taken away: with no number, and with the number he wears, which a source that says nothing lists him
  // under anyway. The member goes, and with the last of them the object that held it.
  same(known("scoresheet", "home", "17", ""), "OK", "Taken away with no number");
  same(of("home", "17"), "/", "Gone");
  expect(
      !tree.Member("teams").Member("home").Member("players").Element(2).Member("known_as"), "And its object with it");
  same(known("analyst", "home", "31", "31"), "OK", "Taken away with the number worn");
  same(of("home", "31"), "/", "Gone too");
  same(known("scoresheet", "home", "22", ""), "OK", "One of a player's two");
  same(of("home", "22"), "/2", "The other stays");
  // What is not there is taken away without a fault and without a change.
  const std::string before = json::Print(tree);
  same(known("scoresheet", "home", "8", ""), "OK", "Nothing to take away");
  same(known("analyst", "home", "17", "17"), "OK", "Nor here");
  expect(json::Print(tree) == before, "The tree is as it was");
  // A member a later build wrote beside the two stays, and keeps the object.
  json::Node later =
      RosterTreeToEdit(Loaded(Home("{\"number\": \"5\", \"known_as\": {\"league\": \"55\", \"scoresheet\": \"6\"}}")));
  expect(SetRosterKnownAs(&later, "scoresheet", {"home", "5"}, "").ok(), "Taken away beside a later member");
  const json::Node kept = later.Member("teams").Member("home").Member("players").Element(0).Member("known_as");
  expect(kept.Names() == std::vector<std::string>({"league"}) && kept.Member("league").text() == "55", "It stays");

  // A player is listed as he is worn where another player is listed under that number, too: it is said of
  // the one, and nothing is asked of the other.
  same(known("scoresheet", "home", "4", "8"), "OK", "4 is listed as 8, a number another player wears");
  same(known("scoresheet", "home", "8", "8"), "OK", "And 8 as he is worn");
  same(of("home", "8"), "/", "Which is no entry");
  same(of("home", "4"), "8/25", "The other keeps his");
  same(known("scoresheet", "home", "4", ""), "OK", "Taken away again");

  // What is refused, and changes nothing.
  const std::string unchanged = json::Print(tree);
  same(
      known("scoresheet", "home", "99", "9"),
      "NOT_FOUND: the roster's home side holds no number 99",
      "A player the side does not hold");
  same(
      known("scoresheet", "away", "17", "9"),
      "NOT_FOUND: the roster's away side holds no number 17",
      "The other side's");
  same(
      known("league", "home", "17", "9"),
      "INVALID_ARGUMENT: a player is known by another number on the scoresheet or in the analyst's table",
      "A source that is neither");
  for (const char* other : {"u1", "123", "5a", "a", " 5", "-1"})
    same(
        known("scoresheet", "home", "17", other),
        "INVALID_ARGUMENT: the number another source lists a player under is one or two digits",
        std::string("A number that is none: ") + other);
  // One player a number in one source: 22 is 2 in the analyst's table, so 8 is not.
  same(
      known("analyst", "home", "8", "2"),
      "FAILED_PRECONDITION: the roster knows home:22 by 2 there already, and home:8 cannot be known by the same number",
      "A number another player of the side has in that source");
  same(known("analyst", "home", "22", "2"), "OK", "The player who has it may be given it again");
  expect(json::Print(tree) == unchanged, "A refusal changes nothing");
  // A game without a roster holds no player to speak of.
  json::Node none = RosterTreeToEdit(LoadedRoster{});
  same(
      Said(SetRosterKnownAs(&none, "scoresheet", {"home", "17"}, "9")),
      "NOT_FOUND: the roster's home side holds no number 17",
      "No roster");
}
} // namespace

int main() {
  Reads();
  Refusals();
  Limits();
  Hash();
  Typed();
  Edits();
  Saves();
  KnownAs();
  if (ok)
    std::cout << "shift_roster_test passed\n";
  return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
