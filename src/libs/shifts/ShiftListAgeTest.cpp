// Whether a list is old: what would make a list now, held to what a solve records; the three answers that
// cost nothing, each with its unknown; the check of a list against the evidence the game holds; and the
// sentences `list` says of them. The test is given the bundled baseline. Every game is made up: the list is a
// solve of one of the solver's made-up games.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftEvidence.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftListAge.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftShown.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/SolverModel.h"
#include "hstream/src/libs/shifts/SolverSettings.h"
#include "hstream/src/libs/shifts/SolverVote.h"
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

fs::path Scratch() {
  const char* root = std::getenv("TEST_TMPDIR");
  std::string pattern = (root && *root ? fs::path(root) : fs::temp_directory_path()) / "shift-list-age-XXXXXX";
  if (!::mkdtemp(pattern.data()))
    throw std::runtime_error("cannot make a scratch directory");
  return pattern;
}

// The three answers that cost nothing, as one text: `same other unknown`.
std::string Three(const ListChecks::Made& made) {
  return std::string(MadeWithName(made.solver)) + " " + MadeWithName(made.settings) + " " + MadeWithName(made.scanner);
}

// A list solved now from one of the solver's made-up games, its evidence stated as a scan of this build
// states it.
ShiftList SolvedNow(const SolverSettings& settings, const std::string& scanner_version) {
  const auto game = testdata::MakeSolverCaseGame(testdata::SolverCaseGames().at("same_twice"));
  Evidence evidence = testdata::SolverCaseEvidence(game);
  evidence.meta[evidence_key::kGameId] = "game-a";
  evidence.meta[evidence_key::kRunId] = "00000000-0000-4000-8000-000000000001";
  evidence.meta[evidence_key::kDatabaseName] = "game-a_telemetry-3.db";
  evidence.meta[evidence_key::kRunSamples] = "100";
  evidence.meta[evidence_key::kOriginNs] = "0";
  evidence.meta[evidence_key::kOriginSource] = "person";
  if (!scanner_version.empty())
    evidence.meta[evidence_key::kScannerVersion] = scanner_version;
  Roster roster;
  for (const auto& entry : game.truth) {
    RosterPlayer player;
    player.number = std::to_string(entry.first.second);
    (entry.first.first == 'A' ? roster.home : roster.away).push_back(player);
  }
  const auto model = LoadSolverModel(settings.model);
  expect(model.ok(), "the baseline's model loads: " + Said(model.status()));
  SolveRequest request;
  request.created_utc = "2027-01-01T00:00:00Z";
  request.evidence_name = "shifts-3.evidence";
  request.evidence_sha256 = std::string(64, 'e');
  const auto solved = SolveToList(evidence, roster, settings, *model, request);
  expect(solved.ok(), "the made-up game solves: " + Said(solved.status()));
  if (!solved.ok())
    std::exit(1);
  return solved->list;
}

void Now(const fs::path& baseline_file, SolverSettings* settings, ListMadeNow* now) {
  hm::baseline_config::BaselineConfig baseline;
  baseline.path = baseline_file;
  baseline.values = YAML::LoadFile(baseline_file.string());
  const auto solver = ResolveSolverSettings(baseline.values);
  expect(solver.ok(), "the baseline's solver section resolves");
  if (!solver.ok())
    std::exit(1);
  *settings = *solver;
  const auto read = ReadMadeNow(baseline);
  expect(read.ok(), "what would make a list now is read from the baseline: " + Said(read.status()));
  if (!read.ok())
    std::exit(1);
  *now = *read;
  // This build's solver and scanner, and the hash a solve records of the section.
  same(now->solver, kSolverVersion, "the solver's version");
  same(now->parameters_sha256, json::Sha256Hex(solver->text), "the hash of the solver's section");
  expect(now->scanner == 1, "the scanner's number is the one its version ends in");
  same(kScannerVersion, "scan-1", "and its version is");
  const ListMadeNow direct = MadeNow(*solver);
  expect(
      direct.solver == now->solver && direct.parameters_sha256 == now->parameters_sha256 &&
          direct.scanner == now->scanner,
      "a section that was resolved gives the same as the baseline it came from");

  // A baseline that lacks the section: a fault of the configuration, with the baseline's file.
  hm::baseline_config::BaselineConfig empty;
  empty.path = "/made-up/baseline.yaml";
  const auto none = ReadMadeNow(empty);
  expect(
      !none.ok() && IsConfigurationFault(none.status()) && AnswerClassOf(none.status()) == AnswerClass::kConfiguration,
      "a baseline without the solver's keys is a fault of the configuration: " + Said(none.status()));
  same(
      std::string(none.status().message()),
      std::string(ResolveSolverSettings(empty.values).status().message()) + " (the baseline is /made-up/baseline.yaml)",
      "the fault is the resolver's, with the baseline's file");

  // The baseline this process uses gives the same, and what its load refuses is a fault of the configuration
  // in the load's words.
  const auto own = ReadMadeNow();
  expect(
      own.ok() && own->solver == now->solver && own->parameters_sha256 == now->parameters_sha256 &&
          own->scanner == now->scanner,
      "the process's baseline gives the same: " + Said(own.status()));
  const std::string before = std::getenv("HM_CONFIG_ROOT") ? std::getenv("HM_CONFIG_ROOT") : "";
  ::setenv("HM_CONFIG_ROOT", "/nowhere/no-configuration-here", 1);
  const auto refused = ReadMadeNow();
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
}

void Free(const SolverSettings& settings, const ListMadeNow& now) {
  // A list solved now is not old: each of the three is what a solve records.
  const ShiftList list = SolvedNow(settings, kScannerVersion);
  expect(list.source.generator.has_value(), "a solve records what made it");
  same(Three(MadeWithOf(list, now)), "same same same", "a list solved now");
  expect(!MadeWithOf(list, now).evidence, "the evidence is not asked by the three that cost nothing");

  // Each of the three by itself.
  ListMadeNow other = now;
  other.solver = "solve-0";
  same(Three(MadeWithOf(list, other)), "other same same", "another solver");
  other = now;
  other.parameters_sha256 = std::string(64, '0');
  same(Three(MadeWithOf(list, other)), "same other same", "other settings");
  other = now;
  other.scanner = 2;
  same(Three(MadeWithOf(list, other)), "same same other", "another scanner");
  same(Three(MadeWithOf(SolvedNow(settings, "scan-2"), now)), "same same other", "evidence another scanner read");

  // Unknown is an answer, and it is not old: a list that does not record the thing, and a caller that does
  // not say what it is now.
  same(Three(MadeWithOf(SolvedNow(settings, ""), now)), "same same unknown", "evidence that states no scanner");
  ShiftList imported = list;
  imported.source.generator.reset();
  same(Three(MadeWithOf(imported, now)), "unknown unknown unknown", "a list that records nothing of what made it");
  ShiftList older = list;
  older.source.generator->revision.clear();
  same(Three(MadeWithOf(older, now)), "unknown same same", "a list that records no solver");
  older = list;
  older.source.generator->parameters_sha256.clear();
  same(Three(MadeWithOf(older, now)), "same unknown same", "a list that records no settings");
  same(Three(MadeWithOf(list, ListMadeNow{})), "unknown unknown unknown", "nobody says what is now");
  ListMadeNow partly = now;
  partly.scanner.reset();
  same(Three(MadeWithOf(list, partly)), "same same unknown", "nobody says which scanner is now");
  // This build alone, with no solver section at hand: the solver and the scanner as with one, and no hash,
  // so the settings are unknown and not other.
  const ListMadeNow build = MadeNowOfBuild();
  expect(
      build.solver == now.solver && build.scanner == now.scanner && build.parameters_sha256.empty(),
      "the build alone says its solver and its scanner and no hash of a section");
  same(Three(MadeWithOf(list, build)), "same unknown same", "a list held to the build alone");
  same(Three(MadeWithOf(SolvedNow(settings, "scan-2"), build)), "same unknown other", "and to its scanner");
  same(MadeWithName(MadeWith::kUnknown), "unknown", "the word of unknown");
  same(MadeWithName(MadeWith::kSame), "same", "the word of the same");
  same(MadeWithName(MadeWith::kOther), "other", "the word of another");

  // `CheckList` answers the three where it is told what is now, and says nothing of them where it is not.
  const EffectiveList effective = EffectiveShifts(list, Corrections{}, CorrectionSettings{});
  other = now;
  other.solver = "solve-0";
  ListChecks checks = CheckList(list, effective, nullptr, VideoSettings{}, ReviewSettings{}, &other);
  same(Three(checks.made_with), "other same same", "the checks of a list of another solver");
  expect(!checks.made_with.evidence, "the checks never ask the evidence by themselves");
  const ListChecks unasked = CheckList(list, effective, nullptr, VideoSettings{}, ReviewSettings{});
  same(Three(unasked.made_with), "unknown unknown unknown", "checks that were not told what is now");

  // The sentences, in their order, for what is another and for nothing else.
  const ShownTimes times = TimesOf(list);
  const auto sentences = [&](const ListChecks::Made& made) {
    ListChecks asked;
    asked.made_with = made;
    std::string text;
    for (const std::string& line : CheckSentences(asked, list, times))
      text += line + "\n";
    return text;
  };
  ListChecks::Made all;
  all.solver = all.settings = all.scanner = MadeWith::kOther;
  all.evidence = MadeWith::kOther;
  same(
      sentences(all),
      "this list was solved by another version of the solver than this one: solved now, it may differ\n"
      "the solver's settings changed since this list was solved with them\n"
      "this list's evidence was read by another version of the scan than this one: scanned now, it may differ\n"
      "the game's evidence is not the one this list was solved from: it was scanned anew since\n",
      "the four sentences of a list that is old");
  for (const MadeWith quiet : {MadeWith::kSame, MadeWith::kUnknown}) {
    ListChecks::Made none;
    none.solver = none.settings = none.scanner = quiet;
    none.evidence = quiet;
    same(sentences(none), "", std::string("a list that is ") + MadeWithName(quiet) + " says nothing");
  }
  ListChecks::Made one;
  one.settings = MadeWith::kOther;
  same(sentences(one), "the solver's settings changed since this list was solved with them\n", "one of the four");
  // After what the list was made from, before the roster's questions.
  ListChecks ordered;
  ordered.roster_changed = true;
  ordered.made_with.solver = MadeWith::kOther;
  ordered.without_shift.push_back({"home", "99"});
  const std::vector<std::string> lines = CheckSentences(ordered, list, times);
  expect(
      lines.size() == 3 && lines[0] == "the roster's numbers changed since this list was made with them" &&
          lines[1].rfind("this list was solved by another version of the solver", 0) == 0 &&
          lines[2] == "home:99 is on the roster and has no shift",
      "where the sentences stand among the checks");
}

void OfEvidence(const fs::path& root, const SolverSettings& settings) {
  const fs::path game = root / "game-a";
  const fs::path shifts = ShiftDirectory(game);
  fs::create_directories(shifts);
  ShiftList list = SolvedNow(settings, kScannerVersion);
  const auto answer = [&] {
    const auto made = CheckListEvidence(game, list);
    return made.ok() ? std::string(MadeWithName(*made)) : Said(made.status());
  };
  // The game holds no file of the name the list records: there is nothing to hold the list to.
  same(answer(), "unknown", "a game without the list's evidence");
  // The file the list was solved from, by its bytes' hash.
  const std::string bytes = "the bytes of a made-up evidence file";
  std::ofstream(shifts / "shifts-3.evidence", std::ios::binary) << bytes;
  list.source.evidence->sha256 = json::Sha256Hex(bytes);
  same(answer(), "same", "the evidence the list was solved from");
  // Another file under the name: a scan anew.
  std::ofstream(shifts / "shifts-3.evidence", std::ios::binary) << bytes << " and one byte more";
  same(answer(), "other", "evidence that was scanned anew");
  // A list that records too little.
  ShiftList less = list;
  less.source.evidence->sha256.clear();
  expect(CheckListEvidence(game, less).ok() && *CheckListEvidence(game, less) == MadeWith::kUnknown, "no hash");
  less = list;
  less.source.evidence->name.clear();
  expect(CheckListEvidence(game, less).ok() && *CheckListEvidence(game, less) == MadeWith::kUnknown, "no name");
  less = list;
  less.source.evidence.reset();
  expect(CheckListEvidence(game, less).ok() && *CheckListEvidence(game, less) == MadeWith::kUnknown, "no record");
  // A file that cannot be read is a failure, not an answer.
  fs::remove(shifts / "shifts-3.evidence");
  fs::create_directories(shifts / "shifts-3.evidence");
  const auto unread = CheckListEvidence(game, list);
  expect(!unread.ok() && absl::IsUnknown(unread.status()), "evidence that is a directory: " + Said(unread.status()));
}
} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: shift_list_age_test BASELINE\n";
    return 2;
  }
  const fs::path root = Scratch();
  SolverSettings settings;
  ListMadeNow now;
  Now(argv[1], &settings, &now);
  Free(settings, now);
  OfEvidence(root, settings);
  fs::remove_all(root);
  if (ok)
    std::cout << "shift_list_age_test passed\n";
  return ok ? 0 : 1;
}
