#include "hstream/src/libs/shifts/ShiftRoster.h"

#include <algorithm>
#include <set>
#include <utility>

#include "hstream/src/libs/shifts/ShiftGrammar.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftRules.h"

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
constexpr char kWhat[] = "a game's roster";
constexpr const char* kSides[] = {"home", "away"};
constexpr char kHowASideIsWritten[] =
    "a side is written as numbers with commas between them, 64 at most, each one or two digits or u1 to u9 and each "
    "once, g before a goalie's and x before the number of a player who is not dressed: 4,8,17,22,g31,u1,x9";

// A number as another source lists it: one or two digits.
bool IsListedNumber(std::string_view text) {
  return !text.empty() && text.size() <= 2 && Digit(text[0]) && Digit(text.back());
}

RosterPlayer ReadPlayer(const Node& node, const std::string& place, absl::Status* fault) {
  Fields fields(node, place, fault);
  RosterPlayer player;
  player.number = fields.Text("number", kMaximumTextBytes);
  if (const auto role = fields.TextIf("role", kMaximumTextBytes)) {
    // A role this build does not know says something of the player that cannot be passed over.
    if (fields.ok() && *role != "skater" && *role != "goalie")
      fields.Fail("role", "must be skater or goalie");
    player.goalie = *role == "goalie";
  }
  player.dressed = fields.TruthIf("dressed").value_or(true);
  if (const Node known = fields.ObjectIf("known_as")) {
    Fields as(known, place + ".known_as", fault);
    for (const auto& [source, into] :
         {std::pair{"scoresheet", &player.scoresheet}, std::pair{"analyst", &player.analyst}})
      if (const auto number = as.TextIf(source, kMaximumTextBytes)) {
        // A source that lists him under no number says nothing: the member is left out instead.
        if (as.ok() && !IsListedNumber(*number))
          as.Fail(source, "must be a number of one or two digits");
        *into = *number;
      }
  }
  return player;
}

// The roster of a document that is JSON.
absl::StatusOr<Roster> ReadDocument(const Node& document) {
  if (const absl::Status schema = rules::CheckSchema(document, kWhat, kRosterSchema); !schema.ok())
    return schema;
  absl::Status fault;
  Fields top(document, "", &fault);
  Roster roster;
  roster.revision = top.Whole("revision", 1, kMaximumCount);
  roster.own = top.TextIf("own", kMaximumTextBytes).value_or("");
  if (top.ok() && top.Has("own") && !IsSide(roster.own))
    top.Fail("own", "must be home or away");
  Fields teams(top.Object("teams"), "teams", &fault);
  for (const char* side : kSides) {
    const Node team = teams.ObjectIf(side);
    if (!team)
      continue;
    const std::string place = std::string("teams.") + side;
    Fields of_team(team, place, &fault);
    const Node players = of_team.Array("players", kMaximumPlayersASide);
    std::vector<RosterPlayer>& into = std::string(side) == "home" ? roster.home : roster.away;
    for (size_t i = 0; i < players.Size() && fault.ok(); ++i)
      into.push_back(ReadPlayer(players.Element(i), At(place + ".players", i), &fault));
  }
  if (!fault.ok())
    return fault;
  if (const absl::Status rules = ValidateRoster(roster); !rules.ok())
    return rules;
  return roster;
}

// The object a member of an object is, made where the member is none.
Node ObjectMember(Node* object, const std::string& name) {
  Node member = object->Member(name);
  if (!member.IsObject()) {
    member = Node::Object();
    object->Set(name, member);
  }
  return member;
}

// One player's node as a typed side has him.
void Mark(Node* node, const RosterPlayer& player) {
  if (player.goalie)
    node->Set("role", Node::Text("goalie"));
  else
    node->Remove("role");
  if (player.dressed)
    node->Remove("dressed");
  else
    node->Set("dressed", Node::Truth(false));
}
} // namespace

absl::Status ValidateRoster(const Roster& roster) {
  Rules rules;
  rules.Range("revision", roster.revision, 0, kMaximumCount);
  if (!roster.own.empty())
    rules.Side("own", roster.own);
  for (const char* side : kSides) {
    const std::vector<RosterPlayer>& players = roster.side(side);
    const std::string place = std::string("teams.") + side + ".players";
    rules.Limit(place, players.size(), kMaximumPlayersASide);
    std::set<std::string> numbers;
    for (size_t i = 0; i < players.size(); ++i) {
      const RosterPlayer& player = players[i];
      const std::string row = At(place, i);
      rules.Number(row + ".number", player.number);
      rules.Require(numbers.insert(player.number).second, row + ".number", "is a number the side already holds");
      rules.Require(
          player.scoresheet.empty() || IsListedNumber(player.scoresheet),
          row + ".known_as.scoresheet",
          "must be a number of one or two digits");
      rules.Require(
          player.analyst.empty() || IsListedNumber(player.analyst),
          row + ".known_as.analyst",
          "must be a number of one or two digits");
    }
  }
  return rules.status();
}

absl::StatusOr<Roster> ParseRoster(std::string_view text) {
  if (text.size() > kMaximumRosterBytes)
    return absl::InvalidArgumentError(
        std::string("is larger than ") + kWhat + " (" + std::to_string(kMaximumRosterBytes) + " bytes at most)");
  const auto document = json::Parse(text);
  if (!document.ok())
    return absl::DataLossError("is not JSON: " + std::string(document.status().message()));
  return ReadDocument(*document);
}

absl::StatusOr<LoadedRoster> LoadRoster(const std::filesystem::path& file) {
  LoadedRoster loaded;
  const auto text = json::ReadFile(file, kMaximumRosterBytes, kWhat);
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
  auto roster = ReadDocument(*document);
  if (!roster.ok())
    return in(roster.status());
  loaded.roster = std::move(*roster);
  loaded.document = std::move(*document);
  loaded.sha256 = json::Sha256Hex(*text);
  return loaded;
}

absl::Status CheckNoCompetingRosterSave(const LoadedRoster& loaded, const std::optional<std::string>& now) {
  const bool had = !loaded.sha256.empty();
  if (had != now.has_value() || (had && json::Sha256Hex(*now) != loaded.sha256))
    return Refused(
        Refusal::kChangedSinceRead, absl::AbortedError("Another editor saved this roster. Reopen before saving."));
  return absl::OkStatus();
}

absl::StatusOr<std::string> PrintRosterForSave(const LoadedRoster& loaded, const json::Node& edited) {
  if (!edited.IsObject())
    return absl::InvalidArgumentError("the roster to save is not an object");
  // A handle on the same tree: the two members a save owns are set where they stand, or added.
  Node tree = edited;
  tree.Set("schema", Node::Text(kRosterSchema));
  tree.Set("revision", Node::Whole(loaded.roster.revision + 1));
  std::string text = json::Print(tree);
  if (const auto read = ParseRoster(text); !read.ok())
    return absl::InvalidArgumentError("the roster to save: " + std::string(read.status().message()));
  return text;
}

std::string RosterSha256(const Roster& roster) {
  std::string text = "hstream-shift-roster-numbers-v1\n";
  for (const char* side : kSides) {
    std::vector<RosterPlayer> players = roster.side(side);
    std::sort(players.begin(), players.end(), [](const RosterPlayer& left, const RosterPlayer& right) {
      return left.number < right.number;
    });
    for (const RosterPlayer& player : players)
      text += std::string(side) + " " + player.number + (player.goalie ? " goalie" : " skater") +
          (player.dressed ? " dressed\n" : " not-dressed\n");
  }
  return json::Sha256Hex(text);
}

absl::StatusOr<std::vector<RosterPlayer>> ParseRosterSide(std::string_view text) {
  const absl::Status refused = absl::InvalidArgumentError(kHowASideIsWritten);
  std::vector<RosterPlayer> players;
  std::set<std::string> numbers;
  while (!text.empty()) {
    const size_t comma = text.find(',');
    std::string_view entry = text.substr(0, comma);
    // A comma with nothing after it leaves an entry that is none.
    text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
    if (comma != std::string_view::npos && text.empty())
      return refused;
    RosterPlayer player;
    bool goalie = false, scratched = false;
    while (!entry.empty() && (entry[0] == 'g' || entry[0] == 'x')) {
      bool& mark = entry[0] == 'g' ? goalie : scratched;
      if (mark)
        return refused;
      mark = true;
      entry.remove_prefix(1);
    }
    player.number = std::string(entry);
    player.goalie = goalie;
    player.dressed = !scratched;
    if (!IsPlayerNumber(player.number) || !numbers.insert(player.number).second ||
        players.size() >= kMaximumPlayersASide)
      return refused;
    players.push_back(std::move(player));
  }
  return players;
}

std::string PrintRosterSide(const std::vector<RosterPlayer>& players) {
  std::string text;
  for (const RosterPlayer& player : players)
    text +=
        std::string(text.empty() ? "" : ",") + (player.dressed ? "" : "x") + (player.goalie ? "g" : "") + player.number;
  return text;
}

json::Node RosterTreeToEdit(const LoadedRoster& loaded) {
  if (loaded.document)
    return loaded.document;
  // The members a save owns stand first; the save gives them their values.
  Node tree = Node::Object();
  tree.Set("schema", Node::Text(kRosterSchema));
  tree.Set("revision", Node::Whole(0));
  return tree;
}

void SetRosterSide(json::Node* tree, const std::string& side, const std::vector<RosterPlayer>& players) {
  Node teams = ObjectMember(tree, "teams");
  Node team = ObjectMember(&teams, side);
  const Node before = team.Member("players");
  Node after = Node::Array();
  for (const RosterPlayer& player : players) {
    // A player the side held keeps his node, and with it what else the document says of him. The list he
    // stood in is replaced below, so his node ends in one place.
    Node node;
    for (size_t i = 0; i < before.Size() && !node; ++i) {
      const Node number = before.Element(i).Member("number");
      if (number.IsText() && number.text() == player.number)
        node = before.Element(i);
    }
    if (!node) {
      node = Node::Object();
      node.Set("number", Node::Text(player.number));
    }
    Mark(&node, player);
    after.Add(node);
  }
  team.Set("players", after);
}

void SetRosterOwn(json::Node* tree, const std::string& side) {
  tree->Set("own", Node::Text(side));
}

absl::Status CopyRosterOwnSide(json::Node* tree, const std::string& side, const LoadedRoster& other) {
  if (other.roster.own.empty())
    return absl::FailedPreconditionError(
        "the roster to copy from says no own side, so it does not say which of its players are the owner's");
  // The other document's own side as it stands: every member of each player, what another source calls him
  // among them. The other tree is read and not kept, so its nodes end in one place.
  const Node players = other.document.Member("teams").Member(other.roster.own).Member("players");
  Node teams = ObjectMember(tree, "teams");
  Node team = ObjectMember(&teams, side);
  Node copied = Node::Array();
  for (size_t i = 0; i < players.Size(); ++i)
    copied.Add(players.Element(i));
  team.Set("players", copied);
  return absl::OkStatus();
}

absl::Status SetRosterKnownAs(
    json::Node* tree,
    const std::string& source,
    const PlayerKey& player,
    const std::string& other) {
  if (source != "scoresheet" && source != "analyst")
    return absl::InvalidArgumentError(
        "a player is known by another number on the scoresheet or in the analyst's table");
  if (!other.empty() && !IsListedNumber(other))
    return absl::InvalidArgumentError("the number another source lists a player under is one or two digits");
  const std::string who = player.side + ":" + player.number;
  const Node players = tree->Member("teams").Member(player.side).Member("players");
  Node node;
  for (size_t i = 0; i < players.Size(); ++i) {
    const Node row = players.Element(i);
    const Node number = row.Member("number");
    if (number.text() == player.number) {
      node = row;
      continue;
    }
    // One player a number: a source that lists two players under one number says which of them nowhere.
    const Node listed = row.Member("known_as").Member(source);
    if (other != player.number && listed.IsText() && listed.text() == other)
      return absl::FailedPreconditionError(
          "the roster knows " + player.side + ":" + number.text() + " by " + other + " there already, and " + who +
          " cannot be known by the same number");
  }
  if (!node)
    return absl::NotFoundError("the roster's " + player.side + " side holds no number " + player.number);
  if (other.empty() || other == player.number) {
    // Taken away, and with the last of them the member that held them. Where there is none, nothing goes.
    Node known = node.Member("known_as");
    known.Remove(source);
    if (known.Names().empty())
      node.Remove("known_as");
    return absl::OkStatus();
  }
  ObjectMember(&node, "known_as").Set(source, Node::Text(other));
  return absl::OkStatus();
}

} // namespace hm::shifts
