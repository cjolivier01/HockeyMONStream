// Holds the shift solver's front end three ways. To its description: which band's text is a reader's read,
// which looks label the two teams' colour, when a colour model is fitted, whose reads count for a player.
// To arithmetic that can be done by hand: a colour model of one number. And to the program it was ported
// from: the colour model of each made-up game of solver_cases.py comes out as that program's did.
// TheColourArithmetic holds the library's -ffp-contract=off: it works a colour model of three numbers out
// once more, a product and a sum each, and the library's values are those to the bit, which a product fused
// into the sum after it does not give.
// usage: solver_front_test BASELINE.yaml
#include "hstream/src/libs/shifts/SolverFront.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "src/libs/shifts/testdata/SolverCases.h"
#include "yaml-cpp/yaml.h"

namespace {
using namespace hm::shifts;
using namespace hm::shifts::testdata;

int failures = 0;
void Expect(bool ok, const std::string& what) {
  if (ok)
    return;
  std::cerr << "FAILED: " << what << '\n';
  // A test that is wrong all over says so once, and not in a file without end.
  if (++failures >= 200) {
    std::cerr << "200 expectations failed: the test stops here\n";
    std::exit(1);
  }
}
template <class T>
T Take(absl::StatusOr<T> value, const std::string& what) {
  if (!value.ok()) {
    std::cerr << "FAILED: " << what << ": " << value.status().ToString() << '\n';
    std::exit(1);
  }
  return std::move(*value);
}
bool Refuses(const absl::Status& status, absl::StatusCode code, const std::string& words) {
  if (status.code() == code && status.message() == words)
    return true;
  std::cerr << "  answered: " << status.ToString() << '\n';
  return false;
}
bool Near(double a, double b, double tolerance = 1e-9) {
  return std::fabs(a - b) <= tolerance * std::max(1.0, std::fabs(b));
}
const float kNoColour = std::numeric_limits<float>::quiet_NaN();

// An evidence made by hand: instants half a second apart, looks with a colour whose first number is given
// and whose others are nothing, and reads by reader and band.
struct Hand {
  SolverEvidence evidence;
  // A look at instant `k`, which is made if it is not there yet. Its 69 colour numbers are `colour`, 0, 0, ...
  size_t Look(size_t k, float colour = 0.0f, uint64_t track = 1) {
    while (evidence.instant_t.size() <= k)
      evidence.instant_t.push_back(0.25 + 0.5 * static_cast<double>(evidence.instant_t.size()));
    evidence.look_instant.push_back(static_cast<int64_t>(k));
    evidence.look_t.push_back(evidence.instant_t[k]);
    evidence.look_track.push_back(track);
    evidence.look_in_source.push_back(true);
    evidence.look_colour.push_back(colour);
    evidence.look_colour.insert(
        evidence.look_colour.end(), kEvidenceColourValues - 1, std::isnan(colour) ? colour : 0.0f);
    for (auto& column : evidence.reads) {
      column.text.emplace_back();
      column.confidence.push_back(0.0);
    }
    return evidence.looks() - 1;
  }
  void Read(size_t look, const char* reader, const char* band, const char* text, double confidence) {
    SolverBandReads* column = nullptr;
    for (auto& have : evidence.reads)
      if (have.reader == reader && have.band == band)
        column = &have;
    if (!column) {
      evidence.reads.emplace_back();
      column = &evidence.reads.back();
      column->reader = reader;
      column->band = band;
      column->text.assign(evidence.looks(), SolverText());
      column->confidence.assign(evidence.looks(), 0.0);
    }
    column->text[look] = *SolverText::Of(text);
    column->confidence[look] = confidence;
    Know(reader, band);
  }
  void Know(const std::string& reader, const std::string& band) {
    if (!reader.empty() &&
        std::find(evidence.readers.begin(), evidence.readers.end(), reader) == evidence.readers.end())
      evidence.readers.push_back(reader);
    if (!band.empty() && std::find(evidence.bands.begin(), evidence.bands.end(), band) == evidence.bands.end())
      evidence.bands.push_back(band);
  }
};

SolverFrontSettings Settings() {
  SolverFrontSettings settings;
  settings.readers = {"stock"};
  settings.rules = {"torso", "band"};
  settings.min_confidence.pinned = 0.8;
  settings.min_confidence.stock = 0.65;
  settings.colour_ridge = 0.1;
  settings.colour_min_labels = 20;
  settings.colour_temper = 0.5;
  settings.colour_look_cap = 3.0;
  return settings;
}
std::vector<SolverIdentity> Listed(
    std::initializer_list<int> a_skaters,
    std::initializer_list<int> b_skaters,
    std::initializer_list<int> a_goalies = {},
    std::initializer_list<int> b_goalies = {}) {
  SolverRoster roster;
  roster.a.skaters = a_skaters;
  roster.a.goalies = a_goalies;
  roster.b.skaters = b_skaters;
  roster.b.goalies = b_goalies;
  return Take(SolverIdentities(roster), "a roster");
}

// ---- F2: what a read is.

void TheReads() {
  Hand hand;
  for (size_t i = 0; i < 12; ++i)
    hand.Look(i);
  // look, torso text, torso confidence, band text, band confidence; and what the stock reader's read is.
  struct Row {
    const char* torso;
    double torso_confidence;
    const char* band;
    double band_confidence;
    const char* text;
    double confidence;
  };
  const Row rows[] = {
      {"17", 0.9, "18", 0.8, "17", 0.9}, // the surer band: the first
      {"17", 0.8, "18", 0.9, "18", 0.9}, // the surer band: the second
      {"17", 0.8, "18", 0.8, "17", 0.8}, // equally sure: the first listed
      {"", 0.0, "18", 0.3, "18", 0.3}, // nothing in the first band
      {"17", 0.3, "", 0.0, "17", 0.3}, // nothing in the second
      {"", 0.0, "", 0.0, "", 0.0}, // nothing in either
      {"", 0.95, "18", 0.2, "18", 0.2}, // a confidence without a text is none
      {"17", 0.2, "", 0.95, "17", 0.2}, // the same in the second band
      {"", 0.0, "18", 0.0, "", 0.0}, // a text of no confidence does not take nothing's place
      {"17", 0.0, "", 0.0, "17", 0.0}, // but the first band's text stands, whatever its confidence
      {"7", 0.65, "07", 0.65, "7", 0.65}, // texts keep their characters
      {"17", 0.6499, "17", 0.65, "17", 0.65},
  };
  for (size_t i = 0; i < 12; ++i) {
    hand.Read(i, "stock", "torso", rows[i].torso, rows[i].torso_confidence);
    hand.Read(i, "stock", "band", rows[i].band, rows[i].band_confidence);
  }
  SolverFrontSettings settings = Settings();
  auto reads = Take(SolverReadsOf(hand.evidence, settings), "the reads");
  Expect(
      reads.size() == 1 && reads[0].reader == "stock" && reads[0].floor == 0.65, "One reader in use, with its floor");
  Expect(reads[0].text.size() == 12 && reads[0].confidence.size() == 12, "A read a look");
  for (size_t i = 0; i < 12; ++i)
    Expect(
        reads[0].text[i] == *SolverText::Of(rows[i].text) && reads[0].confidence[i] == rows[i].confidence,
        "Look " + std::to_string(i) + ": the surer band's text, the first band's on a tie");
  const bool counts[] = {true, true, true, false, false, false, false, false, false, false, true, true};
  for (size_t i = 0; i < 12; ++i)
    Expect(reads[0].Counts(i) == counts[i], "Look " + std::to_string(i) + " is a read from the floor on");

  // The bands the other way round: a tie goes to the band, and the band's text stands at no confidence.
  settings.rules = {"band", "torso"};
  reads = Take(SolverReadsOf(hand.evidence, settings), "the reads, the band first");
  Expect(reads[0].text[2] == SolverText::OfNumber(18) && reads[0].confidence[2] == 0.8, "Equally sure: the band now");
  Expect(
      reads[0].text[0] == SolverText::OfNumber(17) && reads[0].text[1] == SolverText::OfNumber(18), "The surer still");
  Expect(reads[0].text[8] == SolverText::OfNumber(18) && reads[0].confidence[8] == 0.0, "The first band's text stands");
  Expect(reads[0].text[9].empty() && reads[0].confidence[9] == 0.0, "And the second's does not take its place");
  // No band in use: nothing is read, at no confidence.
  settings.rules = {};
  reads = Take(SolverReadsOf(hand.evidence, settings), "no band");
  bool nothing = reads.size() == 1 && reads[0].text.size() == 12 && reads[0].confidence.size() == 12;
  for (size_t i = 0; nothing && i < 12; ++i)
    nothing = reads[0].text[i].empty() && reads[0].confidence[i] == 0.0 && !reads[0].Counts(i);
  Expect(nothing, "Without a band in use no look is read");
  // One band alone.
  settings.rules = {"band"};
  reads = Take(SolverReadsOf(hand.evidence, settings), "the band alone");
  Expect(
      reads[0].text[0] == SolverText::OfNumber(18) && reads[0].confidence[0] == 0.8 && reads[0].text[4].empty() &&
          reads[0].confidence[7] == 0.0,
      "With one band in use the other is not read");

  // Two readers, each with its own floor, in the settings' order.
  hand.Read(0, "pinned", "band", "44", 0.8);
  hand.Read(1, "pinned", "band", "44", 0.7999);
  settings = Settings();
  settings.readers = {"pinned", "stock"};
  reads = Take(SolverReadsOf(hand.evidence, settings), "two readers");
  Expect(reads.size() == 2 && reads[0].reader == "pinned" && reads[1].reader == "stock", "The readers in order");
  Expect(reads[0].floor == 0.8 && reads[1].floor == 0.65, "Each reader's own floor");
  Expect(reads[0].Counts(0) && !reads[0].Counts(1) && !reads[0].Counts(2), "The second reader's reads");
  Expect(reads[0].text[0] == SolverText::OfNumber(44) && reads[0].text[2].empty(), "And its texts");
  Expect(reads[1].text[0] == SolverText::OfNumber(17), "The stock reader's are as before");
  settings.readers = {"stock", "pinned"};
  reads = Take(SolverReadsOf(hand.evidence, settings), "two readers, the other way");
  Expect(reads[0].reader == "stock" && reads[1].reader == "pinned" && reads[1].floor == 0.8, "The other order");

  // A reader the evidence declares and has no row of reads nothing.
  Hand silent;
  silent.Look(0);
  silent.Read(0, "stock", "band", "17", 0.9);
  silent.Know("pinned", "torso");
  settings = Settings();
  settings.readers = {"pinned", "stock"};
  reads = Take(SolverReadsOf(silent.evidence, settings), "a reader without a row");
  Expect(reads[0].text[0].empty() && reads[0].confidence[0] == 0.0 && !reads[0].Counts(0), "It reads nothing");
  Expect(reads[1].text[0] == SolverText::OfNumber(17) && reads[1].Counts(0), "The other reads");

  // A reader or a band in use that the evidence does not know.
  const auto refused = [&](const SolverEvidence& evidence, const std::string& words) {
    Expect(Refuses(SolverReadsOf(evidence, settings).status(), absl::StatusCode::kFailedPrecondition, words), words);
  };
  Hand one;
  one.Look(0);
  one.Read(0, "stock", "band", "17", 0.9);
  settings = Settings();
  refused(one.evidence, "The evidence has no band torso (it has band)");
  settings.rules = {"band", "legs"};
  refused(one.evidence, "The evidence has no band legs (it has band)");
  settings.rules = {"band"};
  settings.readers = {"pinned", "stock"};
  refused(one.evidence, "The evidence has no reader pinned (it has stock)");
  settings.readers = {"stock", "third"};
  refused(silent.evidence, "The evidence has no reader third (it has stock, pinned)");
  settings.readers = {"stock"};
  refused(SolverEvidence(), "The evidence has no reader stock (it has none)");
  Hand nameless;
  nameless.Know("stock", "");
  refused(nameless.evidence, "The evidence has no band band (it has none)");
  Expect(SolverReadsOf(one.evidence, settings).ok(), "What the evidence knows is taken");
}

// ---- F3: the colour.

// Looks whose colour's first number is `colours[i]`, each read as `texts[i]` by the stock reader in the band.
Hand Coloured(const std::vector<std::pair<const char*, float>>& looks, double confidence = 0.9) {
  Hand hand;
  hand.Know("stock", "band");
  hand.Know("", "torso");
  for (size_t i = 0; i < looks.size(); ++i) {
    hand.Look(i, looks[i].second);
    hand.Read(i, "stock", "band", looks[i].first, confidence);
  }
  return hand;
}

void TheLabels() {
  SolverFrontSettings settings = Settings();
  settings.colour_min_labels = 2;
  // Team A lists 17 and 21 and goalie 30; team B lists 44, 21 and goalie 35. A 7 and a 10 on team A.
  const auto identities = Listed({17, 21, 7, 10}, {44, 21}, {30}, {35});
  // Which reads label: 17 and 30 team A, 44 and 35 team B; not 21 (both list it), not 7 or 10, not 99 (nobody).
  const std::vector<std::pair<const char*, float>> looks = {
      {"17", 1.0f},
      {"30", 3.0f},
      {"44", -1.0f},
      {"35", -3.0f}, // the four labels
      {"21", 50.0f},
      {"7", 50.0f},
      {"10", 50.0f},
      {"99", 50.0f},
      {"", 50.0f},
      {"07", 50.0f},
      {"1", 50.0f},
      {"71", 50.0f}};
  Hand hand = Coloured(looks);
  auto colour = Take(
      SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings),
      "the colour");
  Expect(
      colour.report.labelled_a == 2 && colour.report.labelled_b == 2 && colour.report.fitted,
      "Two looks label each team: a number one team lists and the other does not, a goalie's too");
  Expect(colour.z.size() == looks.size(), "A value a look");

  // By hand: one colour number, team A at 1 and 3, team B at -1 and -3. Its mean is 0 and its deviation
  // sqrt(5); every other number is 0 everywhere and counts for nothing. The discriminant's score of a
  // look at x is 4 x / (1 + ridge * deviation^2).
  const double deviation = std::sqrt(5.0) + 1e-6;
  const auto score = [&](double x) { return 4.0 * x / (1.0 + settings.colour_ridge * deviation * deviation); };
  Expect(Near(colour.z[0], 0.5 * score(1.0), 1e-12), "A look at 1: half its score, " + std::to_string(colour.z[0]));
  Expect(Near(colour.z[2], 0.5 * score(-1.0), 1e-12), "A look at -1: the same below zero");
  Expect(colour.z[1] == 3.0 && colour.z[3] == -3.0, "A look at 3 and one at -3 are kept inside the bound");
  Expect(colour.z[4] == 3.0 && colour.z[8] == 3.0, "A look without a label has its colour's value too");
  Expect(colour.report.agreement_with_labels == 1.0, "Every labelled look lies on its label's side");
  Expect(
      colour.report.chest_lab_a == (std::array<double, 3>{2.0, 0.0, 0.0}) &&
          colour.report.chest_lab_b == (std::array<double, 3>{-2.0, 0.0, 0.0}),
      "The mean chest colour of each team's labelled looks");

  // The scale and the bound.
  settings.colour_temper = 1.0;
  settings.colour_look_cap = 1000.0;
  colour = Take(
      SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings),
      "the colour, at full scale");
  Expect(
      Near(colour.z[0], score(1.0), 1e-12) && Near(colour.z[1], score(3.0), 1e-12) &&
          Near(colour.z[3], score(-3.0), 1e-12) && Near(colour.z[4], score(50.0), 1e-12),
      "At a scale of 1 and a wide bound a look has its score");
  settings.colour_look_cap = 2.0;
  colour = Take(
      SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings),
      "the colour, bounded at 2");
  Expect(
      colour.z[1] == 2.0 && colour.z[3] == -2.0 && colour.z[4] == 2.0 && Near(colour.z[2], -2.0, 1e-12),
      "The bound holds both ways");
  settings.colour_ridge = 1.0;
  settings.colour_look_cap = 1000.0;
  colour = Take(
      SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings),
      "the colour, at a ridge of 1");
  Expect(Near(colour.z[0], 4.0 / (1.0 + deviation * deviation), 1e-12), "A larger ridge, a smaller score");

  // A look read both ways has no label, and one whose colour is not whole has neither label nor value.
  settings = Settings();
  settings.colour_min_labels = 2;
  settings.readers = {"stock", "pinned"};
  Hand both = Coloured(looks);
  both.Read(0, "pinned", "band", "44", 0.9); // the stock reader says 17 of team A, the second one 44 of team B
  both.Read(8, "pinned", "band", "17", 0.9); // only the second reader reads it: a label
  both.Read(4, "pinned", "band", "17", 0.79); // under the second reader's floor: none
  both.Read(2, "pinned", "band", "35", 0.9); // both say team B
  colour = Take(
      SolverColourOf(both.evidence, Take(SolverReadsOf(both.evidence, settings), "reads"), identities, settings),
      "the colour with two readers");
  Expect(
      colour.report.labelled_a == 2 && colour.report.labelled_b == 2,
      "A look read both ways labels neither team, and another reader's read labels as well");
  Expect(
      colour.report.chest_lab_a[0] == 26.5 && colour.report.chest_lab_b[0] == -2.0,
      "Team A's labelled looks are now the ones at 3 and at 50");
  // The other order of the readers gives the same labels.
  settings.readers = {"pinned", "stock"};
  const auto other = Take(
      SolverColourOf(both.evidence, Take(SolverReadsOf(both.evidence, settings), "reads"), identities, settings),
      "the colour, the readers the other way round");
  Expect(
      other.report.labelled_a == 2 && other.report.labelled_b == 2 && other.report.chest_lab_a[0] == 26.5,
      "The readers' order changes no label");

  // A look that two readers read both ways stays unlabelled, whatever a third read of it says.
  {
    settings = Settings();
    settings.colour_min_labels = 2;
    std::vector<SolverReads> three = Take(SolverReadsOf(hand.evidence, settings), "reads");
    three.push_back(three[0]);
    three.push_back(three[0]);
    three[1].text[0] = SolverText::OfNumber(44); // the look at 1: team A's 17, then team B's 44, then team A's 17
    const auto marked = Take(SolverColourOf(hand.evidence, three, identities, settings), "three reads of one look");
    Expect(
        marked.report.labelled_a == 1 && marked.report.labelled_b == 2 && !marked.report.fitted,
        "A look read both ways is not labelled again by a third read");
  }

  settings = Settings();
  settings.colour_min_labels = 2;
  std::vector<std::pair<const char*, float>> holes = looks;
  holes.push_back({"17", kNoColour});
  holes.push_back({"44", kNoColour});
  Hand holed = Coloured(holes);
  // One number of a look's colour missing is enough: the look at 3 loses its last number.
  holed.evidence.look_colour[1 * kEvidenceColourValues + 68] = std::numeric_limits<float>::infinity();
  colour = Take(
      SolverColourOf(holed.evidence, Take(SolverReadsOf(holed.evidence, settings), "reads"), identities, settings),
      "the colour with holes");
  Expect(
      colour.report.labelled_a == 1 && colour.report.labelled_b == 2 && !colour.report.fitted,
      "A look whose colour is not whole labels nobody: team A has one label left, too few");
  for (const double z : colour.z)
    Expect(z == 0.0, "Without a model every look's value is 0");
  Expect(colour.report.agreement_with_labels == 0.0 && colour.report.chest_lab_a[0] == 0.0, "And nothing is reported");
  holed.Read(4, "stock", "band", "17", 0.9); // a second label for team A: the look at 50
  colour = Take(
      SolverColourOf(holed.evidence, Take(SolverReadsOf(holed.evidence, settings), "reads"), identities, settings),
      "the colour with holes, fitted");
  Expect(colour.report.fitted && colour.report.labelled_a == 2, "With two labels a team the model is fitted");
  Expect(
      colour.z[1] == 0.0 && colour.z[12] == 0.0 && colour.z[13] == 0.0, "A look without a whole colour has no value");
  // Team A's labels now lie at 1 and at 50, team B's at -1 and -3: the two sides part half way between
  // the teams' means, at 11.75.
  Expect(colour.z[4] > 0 && colour.z[2] < 0 && colour.z[0] < 0 && colour.z[11] > 0, "The others have");
  // The first look and the first colour number count as the others do.
  holed.evidence.look_colour[0] = kNoColour;
  colour = Take(
      SolverColourOf(holed.evidence, Take(SolverReadsOf(holed.evidence, settings), "reads"), identities, settings),
      "the first look without its first colour number");
  Expect(
      colour.report.labelled_a == 1 && !colour.report.fitted && colour.z[0] == 0.0,
      "The first look, with its first colour number missing, labels nobody");

  // How many labels a team needs: exactly as many is enough.
  settings = Settings();
  for (const int64_t needed : {2, 3}) {
    settings.colour_min_labels = needed;
    colour = Take(
        SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings),
        "the colour at a number of labels");
    Expect(
        colour.report.fitted == (needed == 2), "Two labels a team: fitted where two are needed, not where three are");
  }
  // The smaller team decides.
  std::vector<std::pair<const char*, float>> uneven = looks;
  uneven.push_back({"17", 2.0f});
  Hand lopsided = Coloured(uneven);
  settings.colour_min_labels = 3;
  colour = Take(
      SolverColourOf(
          lopsided.evidence, Take(SolverReadsOf(lopsided.evidence, settings), "reads"), identities, settings),
      "three labels against two");
  Expect(
      colour.report.labelled_a == 3 && colour.report.labelled_b == 2 && !colour.report.fitted,
      "Three labels for one team and two for the other are too few where three are needed");

  // A read under the floor labels nothing.
  settings = Settings();
  settings.colour_min_labels = 2;
  Hand unsure = Coloured(looks, 0.6499);
  colour = Take(
      SolverColourOf(unsure.evidence, Take(SolverReadsOf(unsure.evidence, settings), "reads"), identities, settings),
      "reads under the floor");
  Expect(
      colour.report.labelled_a == 0 && colour.report.labelled_b == 0 && !colour.report.fitted,
      "A text under the reader's floor is no read and labels nothing");
  Hand at_floor = Coloured(looks, 0.65);
  colour = Take(
      SolverColourOf(
          at_floor.evidence, Take(SolverReadsOf(at_floor.evidence, settings), "reads"), identities, settings),
      "reads at the floor");
  Expect(colour.report.labelled_a == 2 && colour.report.fitted, "A text at the floor is a read");

  // Agreement: two labelled looks of four lie on the other side.
  const std::vector<std::pair<const char*, float>> mixed = {
      {"17", 3.0f},
      {"17", 2.0f},
      {"17", 1.0f},
      {"17", -2.5f},
      {"44", -3.0f},
      {"44", -2.0f},
      {"44", -1.0f},
      {"44", 2.5f}};
  Hand crossed = Coloured(mixed);
  colour = Take(
      SolverColourOf(crossed.evidence, Take(SolverReadsOf(crossed.evidence, settings), "reads"), identities, settings),
      "labels on both sides");
  Expect(
      colour.report.fitted && colour.report.agreement_with_labels == 0.75,
      "Six of eight labelled looks lie on their label's side: " + std::to_string(colour.report.agreement_with_labels));
  Expect(
      colour.z[3] < 0 && colour.z[7] > 0 && colour.z[0] > 0 && colour.z[4] < 0, "The two that do not, and two that do");
  Expect(
      colour.report.chest_lab_a[0] == 0.9 && colour.report.chest_lab_b[0] == -0.9,
      "The mean of 3, 2, 1 and -2.5 is 0.875: to one decimal 0.9");

  // A ridge of nothing and colour numbers that never vary: the discriminant has no solution.
  settings.colour_ridge = 0.0;
  Expect(
      Refuses(
          SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings)
              .status(),
          absl::StatusCode::kInvalidArgument,
          "The colour model has no solution: the ridge of its discriminant, colour_ridge, has to be above 0"),
      "Without a ridge a colour number that never varies has no solution");
  Expect(
      Refuses(
          MakeSolverFront(hand.evidence, identities, settings).status(),
          absl::StatusCode::kInvalidArgument,
          "The colour model has no solution: the ridge of its discriminant, colour_ridge, has to be above 0"),
      "And the front end says the same");
  // Wherever the number that never varies stands: here it is the last of the 69, and the 68 before it
  // vary every which way over 40 looks a team. With all 69 varying there is a solution without a ridge.
  {
    Hand wide;
    wide.Know("stock", "band");
    wide.Know("", "torso");
    for (size_t look = 0; look < 80; ++look) {
      wide.Look(look);
      wide.Read(look, "stock", "band", look < 40 ? "17" : "44", 0.9);
      for (size_t j = 0; j < kEvidenceColourValues; ++j) {
        uint64_t x = look * 1000003 + j * 7919 + 12345;
        x ^= x >> 13;
        x *= 0x9E3779B97F4A7C15ull;
        x ^= x >> 29;
        wide.evidence.look_colour[look * kEvidenceColourValues + j] = static_cast<float>(x % 201) - 100.0f;
      }
    }
    SolverFrontSettings ridgeless = Settings();
    ridgeless.colour_ridge = 0.0;
    const auto reads = Take(SolverReadsOf(wide.evidence, ridgeless), "reads");
    const auto varying = SolverColourOf(wide.evidence, reads, identities, ridgeless);
    Expect(varying.ok() && varying->report.fitted, "69 colour numbers that all vary have a solution without a ridge");
    for (size_t look = 0; look < 80; ++look)
      wide.evidence.look_colour[look * kEvidenceColourValues + kEvidenceColourValues - 1] = 7.0f;
    Expect(
        Refuses(
            SolverColourOf(wide.evidence, reads, identities, ridgeless).status(),
            absl::StatusCode::kInvalidArgument,
            "The colour model has no solution: the ridge of its discriminant, colour_ridge, has to be above 0"),
        "The last colour number never varies: no solution without a ridge");
    const auto ridged = SolverColourOf(wide.evidence, reads, identities, Settings());
    Expect(ridged.ok() && ridged->report.fitted, "And one with it");
  }
  // At a scale of 0 every look's value is 0, which is on neither side: of the labelled looks, team B's
  // count as told apart and team A's do not.
  {
    SolverFrontSettings flat = Settings();
    flat.colour_min_labels = 2;
    flat.colour_temper = 0.0;
    const std::vector<std::pair<const char*, float>> three = {
        {"17", 1.0f}, {"17", 3.0f}, {"44", -1.0f}, {"44", -3.0f}, {"44", -2.0f}};
    Hand level = Coloured(three);
    const auto none = Take(
        SolverColourOf(level.evidence, Take(SolverReadsOf(level.evidence, flat), "reads"), identities, flat), "flat");
    bool zero = none.report.fitted;
    for (const double z : none.z)
      zero = zero && z == 0.0;
    Expect(zero, "At a scale of 0 a model is fitted and every value is 0");
    Expect(
        none.report.agreement_with_labels == 0.6,
        "Three of five labelled looks are team B's: " + std::to_string(none.report.agreement_with_labels));
  }
  // Nobody listed: no label, no model.
  settings = Settings();
  settings.colour_min_labels = 1;
  colour = Take(
      SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), {}, settings),
      "nobody listed");
  Expect(
      colour.report.labelled_a == 0 && colour.report.labelled_b == 0 && !colour.report.fitted,
      "Nobody listed: no label");
}

// ---- The front end as a whole, and whose reads are a player's.

// ---- The colour model's arithmetic.

// The colour model of looks whose first three colour numbers vary and whose others are 0, worked out as
// SolverColourOf works it out, each product and each sum by itself and in its order: each number's mean and
// deviation over the labelled looks, in the looks' order; the two teams' means; the scatter about them and
// the ridge; the scatter's Cholesky factor and the direction it gives; the offset; and each look's score,
// times the temper and inside the bound. A number that is 0 for every look has the smallest deviation and a
// standard value of 0 and adds nothing to a sum, so three numbers are the whole model. `team` is 1 for a
// look that labels team A, -1 for team B and 0 for a look without a label.
std::vector<double> ColourByHand(
    const std::vector<std::array<float, 3>>& x,
    const std::vector<int>& team,
    const SolverFrontSettings& settings) {
  constexpr size_t n = 3;
  std::vector<size_t> rows, rows_a, rows_b;
  for (size_t look = 0; look < x.size(); ++look) {
    if (team[look] == 0)
      continue;
    rows.push_back(look);
    (team[look] > 0 ? rows_a : rows_b).push_back(look);
  }
  const double count = static_cast<double>(rows.size());
  double mean[n] = {}, deviation[n] = {};
  for (const size_t look : rows)
    for (size_t j = 0; j < n; ++j)
      mean[j] += static_cast<double>(x[look][j]);
  for (size_t j = 0; j < n; ++j)
    mean[j] /= count;
  for (const size_t look : rows)
    for (size_t j = 0; j < n; ++j) {
      const double off = static_cast<double>(x[look][j]) - mean[j];
      deviation[j] += off * off;
    }
  for (size_t j = 0; j < n; ++j)
    deviation[j] = std::sqrt(deviation[j] / count) + 1e-6;
  const auto standard = [&](size_t look, size_t j) {
    return (static_cast<double>(x[look][j]) - mean[j]) / deviation[j];
  };
  double mean_a[n] = {}, mean_b[n] = {};
  for (const size_t look : rows_a)
    for (size_t j = 0; j < n; ++j)
      mean_a[j] += standard(look, j);
  for (const size_t look : rows_b)
    for (size_t j = 0; j < n; ++j)
      mean_b[j] += standard(look, j);
  for (size_t j = 0; j < n; ++j) {
    mean_a[j] /= static_cast<double>(rows_a.size());
    mean_b[j] /= static_cast<double>(rows_b.size());
  }
  // The scatter, its lower half: team A's looks about team A's mean, then team B's about team B's.
  double m[n][n] = {};
  for (const bool a : {true, false})
    for (const size_t look : a ? rows_a : rows_b) {
      double centred[n];
      for (size_t j = 0; j < n; ++j)
        centred[j] = standard(look, j) - (a ? mean_a[j] : mean_b[j]);
      for (size_t j = 0; j < n; ++j)
        for (size_t k = 0; k <= j; ++k)
          m[j][k] += centred[j] * centred[k];
    }
  for (size_t j = 0; j < n; ++j)
    for (size_t k = 0; k <= j; ++k)
      m[j][k] = m[j][k] / count + (j == k ? settings.colour_ridge : 0.0);
  double direction[n];
  for (size_t j = 0; j < n; ++j)
    direction[j] = mean_a[j] - mean_b[j];
  // The factor, column by column, and the two substitutions.
  for (size_t j = 0; j < n; ++j) {
    double diagonal = m[j][j];
    for (size_t k = 0; k < j; ++k)
      diagonal -= m[j][k] * m[j][k];
    const double root = std::sqrt(diagonal);
    m[j][j] = root;
    for (size_t i = j + 1; i < n; ++i) {
      double value = m[i][j];
      for (size_t k = 0; k < j; ++k)
        value -= m[i][k] * m[j][k];
      m[i][j] = value / root;
    }
  }
  for (size_t i = 0; i < n; ++i) {
    for (size_t k = 0; k < i; ++k)
      direction[i] -= m[i][k] * direction[k];
    direction[i] /= m[i][i];
  }
  for (size_t i = n; i-- > 0;) {
    for (size_t k = i + 1; k < n; ++k)
      direction[i] -= m[k][i] * direction[k];
    direction[i] /= m[i][i];
  }
  double offset = 0.0;
  for (size_t j = 0; j < n; ++j)
    offset += (mean_a[j] + mean_b[j]) * direction[j];
  offset *= -0.5;
  std::vector<double> z(x.size());
  for (size_t look = 0; look < x.size(); ++look) {
    double score = 0.0;
    for (size_t j = 0; j < n; ++j)
      score += standard(look, j) * direction[j];
    score += offset;
    z[look] = std::min(std::max(settings.colour_temper * score, -settings.colour_look_cap), settings.colour_look_cap);
  }
  return z;
}

void TheColourArithmetic() {
  SolverFrontSettings settings = Settings();
  settings.colour_min_labels = 2;
  settings.colour_look_cap = 1000.0;
  const auto identities = Listed({17, 21}, {44, 21});
  // Twelve looks: five read 17, which only team A lists, four read 44, which only team B lists, three read a
  // number both list or nobody does. Their three numbers are whole tenths of a sequence, team A's higher in
  // the first and the third and team B's lower. The sequence was looked for: it is the first of 30,000 on
  // which each of the model's eight products, fused alone into the sum after it, gives some look another
  // value (the factor's two, the two substitutions', the deviation's, the scatter's, the offset's, the
  // score's).
  const std::vector<const char*> text = {"17", "17", "17", "17", "44", "44", "21", "44", "17", "44", "99", "21"};
  SolverCaseRng sequence(10649);
  std::vector<std::array<float, 3>> x;
  std::vector<int> team;
  Hand hand;
  hand.Know("stock", "band");
  hand.Know("", "torso");
  for (size_t i = 0; i < text.size(); ++i) {
    team.push_back(std::string(text[i]) == "17" ? 1 : std::string(text[i]) == "44" ? -1 : 0);
    std::array<float, 3> values;
    for (size_t j = 0; j < 3; ++j)
      values[j] = static_cast<float>(sequence.Below(31) - 15 + (j != 1 ? 12 * team[i] : 0)) / 10.0f;
    x.push_back(values);
    const size_t look = hand.Look(i, values[0]);
    hand.evidence.look_colour[look * kEvidenceColourValues + 1] = values[1];
    hand.evidence.look_colour[look * kEvidenceColourValues + 2] = values[2];
    hand.Read(look, "stock", "band", text[i], 0.9);
  }
  const auto colour = Take(
      SolverColourOf(hand.evidence, Take(SolverReadsOf(hand.evidence, settings), "reads"), identities, settings),
      "a colour model of three numbers");
  const std::vector<double> by_hand = ColourByHand(x, team, settings);
  Expect(
      colour.report.fitted && colour.report.labelled_a == 5 && colour.report.labelled_b == 4,
      "Five looks label team A and four team B");
  bool same = colour.z.size() == by_hand.size(), inside = true;
  for (size_t look = 0; same && look < by_hand.size(); ++look) {
    same = colour.z[look] == by_hand[look];
    inside = inside && std::fabs(by_hand[look]) < settings.colour_look_cap && by_hand[look] != 0.0;
    if (!same)
      std::cerr << "  look " << look << ": " << std::hexfloat << colour.z[look] << " against " << by_hand[look]
                << std::defaultfloat << '\n';
  }
  Expect(same, "Every look's value is the colour model's worked out by hand, to the bit");
  Expect(inside, "And none of them is at the bound or nothing");
}

void TheFront() {
  SolverFrontSettings settings = Settings();
  settings.colour_min_labels = 2;
  const auto identities = Listed({17, 7}, {44, 7});
  // Six instants. Team A's colour is at 1 and 3, team B's at -1 and -3.
  Hand hand;
  hand.Know("stock", "band");
  hand.Know("pinned", "torso");
  const auto look = [&](size_t k, float colour, const char* text, double confidence = 0.9) {
    const size_t at = hand.Look(k, colour);
    hand.Read(at, "stock", "band", text, confidence);
    return at;
  };
  look(0, 1.0f, "17");
  look(0, 3.0f, "17");
  look(1, -1.0f, "44");
  look(1, -3.0f, "44");
  look(2, 2.0f, "7"); // a 7 in team A's colour
  look(2, 2.5f, "7"); // and another at the same instant
  look(3, -2.0f, "7"); // a 7 in team B's colour
  look(4, kNoColour, "7"); // a 7 without a colour
  look(5, 2.0f, "07"); // no 7
  look(5, 2.0f, "7", 0.6); // a 7 under the floor
  const size_t second = look(5, 2.0f, "");
  SolverFront front = Take(MakeSolverFront(hand.evidence, identities, settings), "the front end");
  Expect(
      front.evidence == &hand.evidence && front.identities == identities,
      "The front end knows its evidence and its list");
  Expect(front.fitted() && front.colour.labelled_a == 2 && front.colour.labelled_b == 2, "The colour model is fitted");
  Expect(front.reads.size() == 1 && front.z.size() == hand.evidence.looks(), "One reader, a value a look");
  Expect(
      front.Reader("stock") == &front.reads[0] && !front.Reader("pinned") && !front.Reader(""), "A reader by its name");
  Expect(front.z[4] > 0 && front.z[6] < 0 && front.z[7] == 0.0, "A look's side");

  using Instants = std::vector<int64_t>;
  {
    // The first look counts as the others do.
    Hand single;
    single.Know("stock", "torso");
    single.Read(single.Look(0, 1.0f), "stock", "band", "17", 0.9);
    single.Read(single.Look(3, 1.0f), "stock", "band", "44", 0.9);
    const SolverFront first = Take(MakeSolverFront(single.evidence, identities, settings), "a front end of two looks");
    Expect(
        OwnReadInstants(first, SolverTeam::kA, 17) == Instants({0}) &&
            OwnReadInstants(first, SolverTeam::kA, 44) == Instants({3}),
        "A number read at the first look alone, and one read at the last");
  }
  Expect(OwnReadInstants(front, SolverTeam::kA, 17) == Instants({0}), "Two looks at one instant are one instant");
  Expect(OwnReadInstants(front, SolverTeam::kB, 44) == Instants({1}), "Team B's 44");
  Expect(OwnReadInstants(front, SolverTeam::kB, 17).empty(), "No 17 in team B's colour");
  Expect(OwnReadInstants(front, SolverTeam::kA, 44).empty(), "No 44 in team A's");
  Expect(
      OwnReadInstants(front, SolverTeam::kA, 7) == Instants({2}), "Team A's 7: the look in its colour, at the floor");
  Expect(OwnReadInstants(front, SolverTeam::kB, 7) == Instants({3}), "Team B's 7: the look in its colour");
  Expect(OwnReadInstants(front, SolverTeam::kA, 99).empty(), "Nobody reads 99");
  // The second reader's reads count too, at its own floor.
  hand.Read(second, "pinned", "torso", "7", 0.8);
  hand.Read(7, "pinned", "torso", "17", 0.7999);
  settings.readers = {"stock", "pinned"};
  settings.rules = {"band", "torso"};
  front = Take(MakeSolverFront(hand.evidence, identities, settings), "the front end with two readers");
  Expect(OwnReadInstants(front, SolverTeam::kA, 7) == Instants({2, 5}), "A read by either reader counts");
  Expect(OwnReadInstants(front, SolverTeam::kA, 17) == Instants({0}), "But not one under its reader's floor");
  Expect(front.Reader("pinned") == &front.reads[1], "The second reader by its name");

  // Without a colour model every read of the number counts, for both teams alike.
  settings = Settings();
  settings.colour_min_labels = 3;
  front = Take(MakeSolverFront(hand.evidence, identities, settings), "the front end without a colour model");
  Expect(!front.fitted(), "Two labels a team are too few now");
  Expect(
      OwnReadInstants(front, SolverTeam::kA, 7) == Instants({2, 3, 4}) &&
          OwnReadInstants(front, SolverTeam::kB, 7) == Instants({2, 3, 4}),
      "Every read of 7 counts for both teams' 7");
  Expect(OwnReadInstants(front, SolverTeam::kB, 17) == Instants({0}), "And team B's 17 has team A's reads");

  // A list of players made by hand may hold what no roster gives.
  std::vector<SolverIdentity> wrong = identities;
  wrong.push_back({SolverTeam::kB, 100, false});
  Expect(
      Refuses(
          MakeSolverFront(hand.evidence, wrong, settings).status(),
          absl::StatusCode::kInvalidArgument,
          "The list of players holds the number 100: a number worn is 0 to 99"),
      "A listed number above 99 is refused");
  wrong.back().number = -1;
  Expect(
      Refuses(
          MakeSolverFront(hand.evidence, wrong, settings).status(),
          absl::StatusCode::kInvalidArgument,
          "The list of players holds the number -1: a number worn is 0 to 99"),
      "And one below 0");
  wrong.back().number = 99;
  Expect(MakeSolverFront(hand.evidence, wrong, settings).ok(), "99 is a number");
  wrong.back().number = 0;
  Expect(MakeSolverFront(hand.evidence, wrong, settings).ok(), "And so is 0");

  // What the reads refuse, the front end refuses.
  settings.readers = {"third"};
  Expect(
      Refuses(
          MakeSolverFront(hand.evidence, identities, settings).status(),
          absl::StatusCode::kFailedPrecondition,
          "The evidence has no reader third (it has stock, pinned)"),
      "A reader the evidence does not know is refused by the front end too");
}

// ---- The measured solver's colour model of each made-up game.

void TheMeasuredColour(const SolverFrontSettings& baseline) {
  const auto games = SolverCaseGames();
  std::map<std::string, SolverCaseGame> made;
  for (const auto& entry : games)
    made[entry.first] = MakeSolverCaseGame(entry.second);
  size_t fitted = 0, uneven = 0;
  for (const auto& run : SolverCaseRuns()) {
    const SolverCaseGame& game = made.at(run.game);
    const SolverEvidence view = Take(MakeSolverEvidence(SolverCaseEvidence(game)), run.name + ": the evidence");
    SolverFrontSettings settings = baseline;
    if (run.both)
      settings.readers = {"pinned", "stock"};
    // The identities the measured solver ended with: the skaters of the table, and the roster's goalies.
    std::vector<SolverIdentity> identities;
    for (const auto& row : kSolverCaseSkaters)
      if (run.name == row.run)
        identities.push_back({row.team == 'A' ? SolverTeam::kA : SolverTeam::kB, row.number, false});
    const SolverRoster roster = SolverCaseRoster(run, game);
    for (const int number : roster.a.goalies)
      identities.push_back({SolverTeam::kA, number, true});
    for (const int number : roster.b.goalies)
      identities.push_back({SolverTeam::kB, number, true});
    const SolverFront front = Take(MakeSolverFront(view, identities, settings), run.name + ": the front end");
    const SolverCaseColourRow* row = nullptr;
    for (const auto& have : kSolverCaseColours)
      if (run.name == have.run)
        row = &have;
    if (!row) {
      Expect(false, run.name + ": the table has no colour row");
      continue;
    }
    const auto& report = front.colour;
    Expect(
        report.labelled_a == row->labelled_a && report.labelled_b == row->labelled_b,
        run.name + ": the labelled looks, " + std::to_string(report.labelled_a) + " and " +
            std::to_string(report.labelled_b));
    Expect(report.fitted == row->fitted, run.name + ": whether a model was fitted");
    Expect(
        report.agreement_with_labels == row->agreement,
        run.name + ": the agreement with the labels, " + std::to_string(report.agreement_with_labels));
    for (size_t c = 0; c < 3; ++c)
      Expect(
          report.chest_lab_a[c] == row->chest[c] && report.chest_lab_b[c] == row->chest[3 + c],
          run.name + ": the chest's colour " + std::to_string(c));
    double sum = 0.0, absolute = 0.0;
    for (const double z : front.z) {
      sum += z;
      absolute += std::fabs(z);
    }
    Expect(
        Near(sum, row->z_sum) && Near(absolute, row->z_abs),
        run.name + ": the looks' values, summed " + std::to_string(sum) + " and without sign " +
            std::to_string(absolute));
    for (const auto& skater : kSolverCaseSkaters)
      if (run.name == skater.run)
        Expect(
            static_cast<int64_t>(
                OwnReadInstants(front, skater.team == 'A' ? SolverTeam::kA : SolverTeam::kB, skater.number).size()) ==
                skater.instants,
            run.name + ": the instants that read " + std::string(1, skater.team) + " " + std::to_string(skater.number));
    fitted += report.fitted ? 1 : 0;
    uneven += report.fitted && report.agreement_with_labels < 1.0 ? 1 : 0;
  }
  Expect(
      fitted >= 15 && uneven >= 2, "The games fit a colour model, and two of them one that is not sure of every look");
}

} // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: solver_front_test BASELINE.yaml\n";
    return 2;
  }
  const SolverFrontSettings baseline =
      Take(ResolveSolverFrontSettings(YAML::LoadFile(argv[1])), "the baseline's front block");
  TheReads();
  TheLabels();
  TheColourArithmetic();
  TheFront();
  TheMeasuredColour(baseline);
  if (failures) {
    std::cerr << failures << " expectations failed\n";
    return 1;
  }
  std::cout << "solver_front_test: all expectations hold\n";
  return 0;
}
