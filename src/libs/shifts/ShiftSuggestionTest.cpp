// A roster from a run's evidence, as a value a program reads: the settings it is made with, the value held to
// the solver's own suggestion and to the numbers a scan read, the document `roster --suggest --json` prints,
// and the reading of a game's evidence by its run's number or by its list's name. The test is given the
// bundled baseline. Every game is made up: the evidence is one of the solver's made-up games.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftGameEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftNumbersRead.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftScanSettings.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftSuggestion.h"
#include "hstream/src/libs/shifts/SolverSettings.h"
#include "src/libs/shifts/testdata/SolverCases.h"
#include "yaml-cpp/yaml.h"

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
std::string WordOf(const absl::Status& status) {
  const auto word = RefusalOf(status);
  return word ? RefusalWord(*word) : "none";
}

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-suggestion-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}

std::vector<std::string> Listed(const fs::path& directory) {
  std::vector<std::string> names;
  if (fs::exists(directory))
    for (const auto& entry : fs::recursive_directory_iterator(directory))
      names.push_back(entry.path().lexically_relative(directory).string());
  std::sort(names.begin(), names.end());
  return names;
}

// A complete evidence file of a made-up run that holds no look, published as a scan publishes one.
void MakeEmptyEvidence(const fs::path& file) {
  fs::create_directories(file.parent_path());
  const fs::path work = file.string() + ".work", part = file.string() + ".part";
  const EvidenceMeta binding = {
      {evidence_key::kRunId, "00000000-0000-4000-8000-000000000001"},
      {evidence_key::kGameId, "game-a"},
      {evidence_key::kDatabaseName, "game-a_telemetry-3.db"},
      {evidence_key::kArchiveName, "game-a-program_4k_output-with-audio-3.mp4"},
      // The reader and the bands a suggestion asks an evidence for.
      {"reader.stock", "made-up"},
      {"band.band", "made-up"},
      {"band.torso", "made-up"},
  };
  auto writer = EvidenceWriter::Open(work, binding);
  expect(writer.ok(), "a work file opens: " + Said(writer.status()));
  if (!writer.ok())
    return;
  expect((*writer)->WriteTracks({}, {}, {}).ok(), "its tracks are written");
  expect((*writer)->Complete().ok(), "it is completed");
  writer->reset();
  const absl::Status published = PublishEvidence(work, part, file);
  expect(published.ok(), "it is published: " + Said(published));
  fs::remove(work);
}

std::string Numbers(const std::vector<SolverSuggestedNumber>& numbers) {
  std::string text;
  for (const SolverSuggestedNumber& number : numbers)
    text += std::to_string(number.number) + ":" + std::to_string(number.sightings) + ":" +
        std::to_string(number.minutes) + " ";
  return text;
}
std::string Read(const std::vector<ReadNumber>& numbers) {
  std::string text;
  for (const ReadNumber& number : numbers)
    text += number.text + ":" + std::to_string(number.looks) + " ";
  return text;
}

// ---- The settings.

SuggestionSettings Settings(const fs::path& baseline_file) {
  hm::baseline_config::BaselineConfig baseline;
  baseline.path = baseline_file;
  baseline.values = YAML::LoadFile(baseline_file.string());
  const auto settings = ReadSuggestionSettings(baseline);
  expect(settings.ok(), "the bundled baseline gives the settings: " + Said(settings.status()));
  const auto solver = ResolveSolverSettings(baseline.values);
  const auto scan = ResolveScanSettings(baseline.values);
  expect(solver.ok() && scan.ok(), "the baseline's two sections resolve");
  if (!settings.ok() || !solver.ok() || !scan.ok())
    std::exit(1);
  same(settings->solver.text, solver->text, "the solver's section is the baseline's");
  expect(
      settings->read_confidence == scan->summary_confidence && settings->read_confidence > 0,
      "the confidence a read counts from is the scan's summary confidence");

  // A baseline that lacks a key: refused by the key's name with the baseline's file, as a fault of the
  // configuration, whichever of the two sections lacks it.
  hm::baseline_config::BaselineConfig empty;
  empty.path = "/made-up/baseline.yaml";
  const auto none = ReadSuggestionSettings(empty);
  expect(
      !none.ok() && IsConfigurationFault(none.status()) && AnswerClassOf(none.status()) == AnswerClass::kConfiguration,
      "a baseline without the solver's keys is a fault of the configuration: " + Said(none.status()));
  same(
      std::string(none.status().message()),
      std::string(ResolveSolverSettings(empty.values).status().message()) + " (the baseline is /made-up/baseline.yaml)",
      "the fault is the resolver's, with the baseline's file");
  hm::baseline_config::BaselineConfig half;
  half.path = "/made-up/baseline.yaml";
  half.values = YAML::Clone(baseline.values);
  half.values["shifts"].remove("scan");
  const auto no_scan = ReadSuggestionSettings(half);
  expect(
      !no_scan.ok() && IsConfigurationFault(no_scan.status()),
      "a baseline without the scan's keys is a fault of the configuration: " + Said(no_scan.status()));
  same(
      std::string(no_scan.status().message()),
      std::string(ResolveScanSettings(half.values).status().message()) + " (the baseline is /made-up/baseline.yaml)",
      "the fault is the scan's resolver's, with the baseline's file");

  // The baseline this process uses gives the same, and what its load refuses is a fault of the configuration
  // in the load's words.
  const auto own = ReadSuggestionSettings();
  expect(
      own.ok() && own->solver.text == settings->solver.text && own->read_confidence == settings->read_confidence,
      "the process's baseline gives the same: " + Said(own.status()));
  const std::string before = std::getenv("HM_CONFIG_ROOT") ? std::getenv("HM_CONFIG_ROOT") : "";
  ::setenv("HM_CONFIG_ROOT", "/nowhere/no-configuration-here", 1);
  const auto refused = ReadSuggestionSettings();
  const auto loaded = hm::baseline_config::load();
  expect(
      !refused.ok() && !loaded.ok() && IsConfigurationFault(refused.status()) &&
          AnswerClassOf(refused.status()) == AnswerClass::kConfiguration,
      "a configuration directory that is not there is a fault of the configuration: " + Said(refused.status()));
  same(
      std::string(refused.status().message()),
      std::string(loaded.status().message()),
      "in the words of the baseline's load");
  if (before.empty())
    ::unsetenv("HM_CONFIG_ROOT");
  else
    ::setenv("HM_CONFIG_ROOT", before.c_str(), 1);
  return *settings;
}

// ---- The value, held to what it is made of.

// A roster that lists these numbers as one side's skaters.
Roster RosterOf(const std::string& side, const std::vector<SolverSuggestedNumber>& numbers) {
  Roster roster;
  for (const SolverSuggestedNumber& number : numbers) {
    RosterPlayer player;
    player.number = std::to_string(number.number);
    (side == "home" ? roster.home : roster.away).push_back(player);
  }
  return roster;
}

void Value(const SuggestionSettings& settings) {
  size_t found = 0;
  for (const auto& [name, options] : testdata::SolverCaseGames()) {
    const Evidence evidence = testdata::SolverCaseEvidence(testdata::MakeSolverCaseGame(options));
    for (int which = 0; which < 3; ++which) {
      // A roster that lists nobody, then the first suggested side as home, then as away.
      Roster roster;
      const auto nobody = SuggestGameRoster(evidence, Roster{}, settings.solver);
      if (!nobody.ok())
        continue;
      if (which > 0) {
        if (nobody->suggestion.sides[0].empty())
          continue;
        roster = RosterOf(which == 1 ? "home" : "away", nobody->suggestion.sides[0]);
      }
      const auto direct = SuggestGameRoster(evidence, roster, settings.solver);
      const auto made = RosterSuggestionOf(evidence, roster, settings);
      expect(made.ok() == direct.ok(), name + ": the value is made where the solver suggests");
      if (!made.ok() || !direct.ok())
        continue;
      const std::string of = name + ", roster " + std::to_string(which);
      expect(made->found == direct->suggestion.found, of + ": whether two sides were found");
      same(made->first_is, direct->first_is, of + ": which side the first is");
      for (size_t side = 0; side < 2; ++side) {
        same(Numbers(made->sides[side]), Numbers(direct->suggestion.sides[side]), of + ": a side's numbers");
        same(made->SideText(side), SuggestedSideText(direct->suggestion.sides[side]), of + ": a side as it is typed");
      }
      same(Read(made->numbers_read), Read(NumbersRead(evidence, settings.read_confidence)), of + ": the numbers read");
      expect(made->evidence_name.empty(), of + ": an evidence the caller read has no file's name");
      if (which == 0)
        expect(made->first_is.empty(), of + ": a roster that lists nobody says nothing of the first side");
      if (which > 0 && made->found)
        same(made->first_is, which == 1 ? "home" : "away", of + ": the side the roster lists is the first");
      found += made->found && !made->sides[0].empty() && !made->sides[1].empty() && !made->numbers_read.empty();
    }
  }
  expect(found >= 3, "some of the made-up games suggest two sides with numbers: " + std::to_string(found));

  // What the solver refuses of a roster is the suggestion's refusal, with its word.
  const Evidence evidence =
      testdata::SolverCaseEvidence(testdata::MakeSolverCaseGame(testdata::SolverCaseGames().at("two_lines")));
  Roster clashing;
  clashing.home = {{"7"}, {"07"}};
  const auto refused = RosterSuggestionOf(evidence, clashing, settings);
  same(WordOf(refused.status()), "roster-numbers-clash", "a roster with two numbers of one value");
  same(
      Said(refused.status()),
      Said(SuggestGameRoster(evidence, clashing, settings.solver).status()),
      "and it is the solver's refusal");
}

// ---- The document.

void Document(const SuggestionSettings& settings) {
  const Evidence evidence =
      testdata::SolverCaseEvidence(testdata::MakeSolverCaseGame(testdata::SolverCaseGames().at("two_lines")));
  auto made = RosterSuggestionOf(evidence, Roster{}, settings);
  expect(made.ok() && made->found, "the made-up game suggests two sides: " + Said(made.status()));
  if (!made.ok())
    return;
  made->evidence_name = "shifts-3.evidence";
  made->first_is = "away";
  const json::Node document = RosterSuggestionDocument(*made);
  const auto parsed = json::Parse(json::Print(document));
  expect(parsed.ok(), "the document is JSON: " + Said(parsed.status()));
  if (!parsed.ok())
    return;
  std::string names;
  for (const std::string& name : parsed->Names())
    names += name + " ";
  same(names, "version evidence found first_is sides texts numbers_read ", "the document's members, in their order");
  expect(parsed->Member("version").IsWhole() && parsed->Member("version").whole() == 1, "its version is 1");
  expect(kRosterSuggestionVersion == 1, "and that is the header's");
  same(parsed->Member("evidence").text(), "shifts-3.evidence", "the evidence's name");
  expect(parsed->Member("found").IsTruth() && parsed->Member("found").truth(), "two sides were found");
  same(parsed->Member("first_is").text(), "away", "which side the first is");
  const json::Node sides = parsed->Member("sides"), texts = parsed->Member("texts");
  expect(sides.IsArray() && sides.Size() == 2 && texts.IsArray() && texts.Size() == 2, "two sides and two texts");
  for (size_t side = 0; side < 2 && side < sides.Size() && side < texts.Size(); ++side) {
    const json::Node numbers = sides.Element(side);
    expect(numbers.IsArray() && numbers.Size() == made->sides[side].size(), "a side holds each of its numbers");
    for (size_t i = 0; i < numbers.Size() && i < made->sides[side].size(); ++i) {
      const json::Node number = numbers.Element(i);
      std::string members;
      for (const std::string& name : number.Names())
        members += name + " ";
      same(members, "number sightings minutes ", "a number's members");
      expect(
          number.Member("number").whole() == made->sides[side][i].number &&
              number.Member("sightings").whole() == made->sides[side][i].sightings &&
              number.Member("minutes").whole() == made->sides[side][i].minutes,
          "a number with its sightings and its minutes");
    }
    same(texts.Element(side).text(), made->SideText(side), "a side as `--set` takes it");
    expect(!texts.Element(side).text().empty(), "and the side has numbers");
  }
  const json::Node read = parsed->Member("numbers_read");
  expect(read.IsArray() && read.Size() == made->numbers_read.size() && read.Size() > 0, "every number read");
  for (size_t i = 0; i < read.Size() && i < made->numbers_read.size(); ++i) {
    std::string members;
    for (const std::string& name : read.Element(i).Names())
      members += name + " ";
    same(members, "text looks ", "a read number's members");
    expect(
        read.Element(i).Member("text").text() == made->numbers_read[i].text &&
            read.Element(i).Member("looks").whole() == made->numbers_read[i].looks,
        "a read number with its looks");
  }

  // Nothing found: the same members, two empty sides, two empty texts.
  GameRosterSuggestion nothing;
  nothing.evidence_name = "shifts-3.evidence";
  const json::Node empty = RosterSuggestionDocument(nothing);
  same(
      json::Print(empty),
      "{\n  \"version\" : 1,\n  \"evidence\" : \"shifts-3.evidence\",\n  \"found\" : false,\n  \"first_is\" : \"\",\n"
      "  \"sides\" : [\n    [],\n    []\n  ],\n  \"texts\" : [\n    \"\",\n    \"\"\n  ],\n  \"numbers_read\" : []\n}\n",
      "the document of a suggestion that found nothing");
}

// ---- A game's evidence, by its run's number and by its list's name.

void OfAGame(const fs::path& root, const SuggestionSettings& settings) {
  const fs::path game = root / "game-a";
  fs::create_directories(game);
  const fs::path shifts = ShiftDirectory(game);
  const std::string how = ": `hstream-shifts scan` reads a run's numbers into one";

  // No evidence: by nothing, by a run's number, by a list's name.
  auto made = ReadRosterSuggestion(game, "", std::nullopt, settings);
  same(Said(made.status()), "NOT_FOUND: " + game.string() + " has no evidence" + how, "a game without evidence");
  same(WordOf(made.status()), "no-evidence", "and its word");
  made = ReadRosterSuggestion(game, "shifts-3", std::nullopt, settings);
  same(
      Said(made.status()),
      "NOT_FOUND: " + game.string() + " has no evidence shifts-3.evidence" + how,
      "a game without the evidence of a list's name");
  same(WordOf(made.status()), "no-evidence", "and its word");
  expect(!fs::exists(game / "_hockeymon"), "a suggestion that is refused makes nothing in the game");

  // Two runs' evidence, and an import's name that stands in the directory.
  MakeEmptyEvidence(shifts / "shifts-3.evidence");
  MakeEmptyEvidence(shifts / "shifts--frame135-8.evidence");
  std::ofstream(shifts / "imported-a.evidence") << "x";
  fs::create_directories(shifts / "shifts-9.evidence");
  const std::vector<std::string> before = Listed(game);

  // By the list's name: the file of that name, whichever other runs the game holds, and whatever run is named
  // beside it.
  for (const auto& [named, run, file] :
       {std::tuple{"shifts-3", std::optional<int64_t>(), "shifts-3.evidence"},
        std::tuple{"shifts--frame135-8", std::optional<int64_t>(), "shifts--frame135-8.evidence"},
        std::tuple{"shifts--frame135-8", std::optional<int64_t>(3), "shifts--frame135-8.evidence"},
        std::tuple{"", std::optional<int64_t>(3), "shifts-3.evidence"},
        std::tuple{"", std::optional<int64_t>(8), "shifts--frame135-8.evidence"}}) {
    const auto found = FindGameEvidence(game, named, run);
    expect(found.ok(), std::string("the evidence of ") + named + " is found: " + Said(found.status()));
    if (!found.ok())
      continue;
    same(found->name, file, "its name");
    same(found->file.string(), (shifts / file).string(), "its file");
    same(found->list_name, std::string(file).substr(0, std::string(file).size() - 9), "the list of its run");
    const auto suggestion = ReadRosterSuggestion(game, named, run, settings);
    expect(suggestion.ok(), std::string("the suggestion of ") + file + ": " + Said(suggestion.status()));
    if (suggestion.ok()) {
      same(suggestion->evidence_name, file, "the suggestion names its evidence");
      expect(
          !suggestion->found && suggestion->numbers_read.empty() && suggestion->first_is.empty(),
          "evidence without a look suggests nothing");
    }
  }
  // Without a name and a number two runs are one too many, as for a solve.
  made = ReadRosterSuggestion(game, "", std::nullopt, settings);
  expect(
      absl::IsFailedPrecondition(made.status()) && !RefusalOf(made.status()),
      "two runs and neither a name nor a number: " + Said(made.status()));
  // A name that is no list's is refused in `list`'s words; an import's, a list's whose evidence is not there
  // and one that is no file have no evidence.
  const std::string not_a_name =
      "INVALID_ARGUMENT: a list is named imported-NAME, or shifts with its run's label and number, such as "
      "shifts-3; what was given is neither";
  for (const char* named : {"shifts-3.evidence", "Shifts-3", "3", "shifts 3", "../shifts-3"})
    same(Said(FindGameEvidence(game, named, std::nullopt).status()), not_a_name, std::string("the name ") + named);
  for (const char* named : {"imported-a", "shifts-4", "shifts-9", "shifts--frame135-3"}) {
    const auto none = FindGameEvidence(game, named, std::nullopt);
    same(
        Said(none.status()),
        "NOT_FOUND: " + game.string() + " has no evidence " + named + ".evidence" + how,
        std::string("the name ") + named);
    same(WordOf(none.status()), "no-evidence", std::string("the word of the name ") + named);
  }

  // What the roster's read refuses is the suggestion's answer, and a roster that reads is taken: one that
  // lists a side says which side the first is only where two sides were found.
  std::ofstream(shifts / "roster.json") << "not a roster";
  made = ReadRosterSuggestion(game, "shifts-3", std::nullopt, settings);
  expect(absl::IsDataLoss(made.status()), "a roster that is no JSON: " + Said(made.status()));
  fs::remove(shifts / "roster.json");
  // Evidence that does not read.
  made = ReadRosterSuggestion(game, "", std::optional<int64_t>(9), settings);
  expect(!made.ok() && !RefusalOf(made.status()), "evidence that is a directory: " + Said(made.status()));

  same(
      [&] {
        std::string names;
        for (const std::string& name : Listed(game))
          names += name + " ";
        return names;
      }(),
      [&] {
        std::string names;
        for (const std::string& name : before)
          names += name + " ";
        return names;
      }(),
      "a suggestion writes nothing into the game and leaves no lock");
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_suggestion_test BASELINE\n";
    return 2;
  }
  const fs::path root = Scratch();
  const SuggestionSettings settings = Settings(argv[1]);
  Value(settings);
  Document(settings);
  OfAGame(root, settings);
  fs::remove_all(root);
  if (ok)
    std::cout << "shift_suggestion_test passed\n";
  return ok ? 0 : 1;
}
