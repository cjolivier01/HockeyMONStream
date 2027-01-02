#include "hstream/src/libs/shifts/ShiftSuggestion.h"

#include <utility>

#include "hstream/src/libs/shifts/ShiftGameEvidence.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftScanSettings.h"
#include "hstream/src/libs/shifts/ShiftSolver.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"

namespace hm::shifts {

std::string GameRosterSuggestion::SideText(size_t side) const {
  return SuggestedSideText(sides[side]);
}

absl::StatusOr<SuggestionSettings> ReadSuggestionSettings(const baseline_config::BaselineConfig& baseline) {
  const auto of_baseline = [&](const absl::Status& fault) {
    return ConfigurationFault(
        Reworded(fault, std::string(fault.message()) + " (the baseline is " + baseline.path.string() + ")"));
  };
  auto solver = ResolveSolverSettings(baseline.values);
  if (!solver.ok())
    return of_baseline(solver.status());
  const auto scan = ResolveScanSettings(baseline.values);
  if (!scan.ok())
    return of_baseline(scan.status());
  SuggestionSettings settings;
  settings.solver = std::move(*solver);
  settings.read_confidence = scan->summary_confidence;
  return settings;
}

absl::StatusOr<SuggestionSettings> ReadSuggestionSettings() {
  const auto baseline = baseline_config::load();
  if (!baseline.ok())
    return ConfigurationFault(baseline.status());
  return ReadSuggestionSettings(*baseline);
}

absl::StatusOr<GameRosterSuggestion> RosterSuggestionOf(
    const Evidence& evidence,
    const Roster& roster,
    const SuggestionSettings& settings) {
  auto made = SuggestGameRoster(evidence, roster, settings.solver);
  if (!made.ok())
    return made.status();
  GameRosterSuggestion suggestion;
  suggestion.found = made->suggestion.found;
  suggestion.first_is = std::move(made->first_is);
  suggestion.sides = std::move(made->suggestion.sides);
  suggestion.numbers_read = NumbersRead(evidence, settings.read_confidence);
  return suggestion;
}

absl::StatusOr<GameRosterSuggestion> ReadRosterSuggestion(
    const std::filesystem::path& game,
    const std::string& list,
    const std::optional<int64_t>& run,
    const SuggestionSettings& settings) {
  const auto found = FindGameEvidence(game, list, run);
  if (!found.ok())
    return found.status();
  const auto roster = LoadRoster(RosterPath(game));
  if (!roster.ok())
    return roster.status();
  const auto evidence = ReadEvidence(found->file);
  if (!evidence.ok())
    return evidence.status();
  auto suggestion = RosterSuggestionOf(*evidence, roster->roster, settings);
  if (!suggestion.ok())
    return suggestion.status();
  suggestion->evidence_name = found->name;
  return suggestion;
}

json::Node RosterSuggestionDocument(const GameRosterSuggestion& suggestion) {
  using json::Node;
  Node document = Node::Object();
  document.Set("version", Node::Whole(kRosterSuggestionVersion));
  document.Set("evidence", Node::Text(suggestion.evidence_name));
  document.Set("found", Node::Truth(suggestion.found));
  document.Set("first_is", Node::Text(suggestion.first_is));
  Node sides = Node::Array(), texts = Node::Array();
  for (size_t side = 0; side < suggestion.sides.size(); ++side) {
    Node numbers = Node::Array();
    for (const SolverSuggestedNumber& suggested : suggestion.sides[side]) {
      Node number = Node::Object();
      number.Set("number", Node::Whole(suggested.number));
      number.Set("sightings", Node::Whole(suggested.sightings));
      number.Set("minutes", Node::Whole(suggested.minutes));
      numbers.Add(number);
    }
    sides.Add(numbers);
    texts.Add(Node::Text(suggestion.SideText(side)));
  }
  document.Set("sides", sides);
  document.Set("texts", texts);
  Node read = Node::Array();
  for (const ReadNumber& number : suggestion.numbers_read) {
    Node row = Node::Object();
    row.Set("text", Node::Text(number.text));
    row.Set("looks", Node::Whole(number.looks));
    read.Add(row);
  }
  document.Set("numbers_read", read);
  return document;
}

} // namespace hm::shifts
