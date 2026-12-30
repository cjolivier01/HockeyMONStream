#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverSettings.h"

// The front end the shift solver's three decoders share: what a read is, and which of the two teams a
// look's sweater is. Nothing here knows a decoder. docs/shift-detection.md, "The solver".
namespace hm::shifts {

// One reader's reads, a look each: of the bands in use, the text the reader is surest of.
struct SolverReads {
  std::string reader;
  // The confidence from which a text is a read.
  double floor = 0;
  std::vector<SolverText> text;
  // 0 where the text is nothing.
  std::vector<double> confidence;

  // Whether the look is a read of its text by this reader.
  bool Counts(size_t look) const {
    return confidence[look] >= floor;
  }
};
// The reads of each reader in use, in the settings' order. For each reader and look: the bands in the
// settings' order, a band's confidence being 0 where its text is nothing, and a later band's text taking
// the place of an earlier one's only with a larger confidence. FailedPrecondition names a reader or a band
// in use that the evidence does not know.
absl::StatusOr<std::vector<SolverReads>> SolverReadsOf(
    const SolverEvidence& evidence,
    const SolverFrontSettings& settings);

// What the colour model was fitted on and how well it tells its own labels apart.
struct SolverColourReport {
  // The looks with a whole colour whose read is a two-digit number that only team A lists, and only B.
  int64_t labelled_a = 0, labelled_b = 0;
  // Whether each team had enough of them for a model. Without one, colour says nothing.
  bool fitted = false;
  // The share of the labelled looks the model puts on their label's side, to four decimals.
  double agreement_with_labels = 0;
  // The mean chest colour of each team's labelled looks: lightness and the two colour axes, to one decimal.
  std::array<double, 3> chest_lab_a{}, chest_lab_b{};
};
struct SolverColour {
  // Per look, the log-odds that its sweater is team A's and not team B's, scaled and bounded; 0 where the
  // look has no whole colour and where no model was fitted.
  std::vector<double> z;
  SolverColourReport report;
};
// A look is labelled A where a read of it, by a reader in use, is a two-digit number that team A lists as
// skater or goalie and team B does not; B likewise; a look labelled both ways has no label. The model is a
// linear discriminant on the 69 colour numbers, each standardised over the labelled looks.
// InvalidArgument for a listed number that is not 0 to 99, and where the discriminant has no solution, which
// a ridge above 0 rules out.
absl::StatusOr<SolverColour> SolverColourOf(
    const SolverEvidence& evidence,
    const std::vector<SolverReads>& reads,
    const std::vector<SolverIdentity>& identities,
    const SolverFrontSettings& settings);

// Evidence, reads and colour for one list of identities. It is made again whenever the list changes: the
// colour's labels depend on who is listed.
struct SolverFront {
  // The evidence it was made of, which has to outlive it.
  const SolverEvidence* evidence = nullptr;
  std::vector<SolverIdentity> identities;
  std::vector<SolverReads> reads;
  std::vector<double> z;
  SolverColourReport colour;

  bool fitted() const {
    return colour.fitted;
  }
  // The reads of the reader of that name; nullptr where it is not in use.
  const SolverReads* Reader(std::string_view name) const;
};
absl::StatusOr<SolverFront> MakeSolverFront(
    const SolverEvidence& evidence,
    std::vector<SolverIdentity> identities,
    const SolverFrontSettings& settings);

// The instants at which a look of the team's colour reads the number: a read by any reader in use, on a
// look whose log-odds lie on the team's side of 0. Without a colour model every such read counts. Ascending.
std::vector<int64_t> OwnReadInstants(const SolverFront& front, SolverTeam team, int number);

} // namespace hm::shifts
