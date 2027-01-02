#include "hstream/src/libs/shifts/SolverFront.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"

namespace hm::shifts {
namespace {

constexpr size_t kColours = kEvidenceColourValues;
// What is added to a colour number's standard deviation, so that a number that never varies divides.
constexpr double kSmallestDeviation = 1e-6;
// Where the chest's lightness and its two colour axes stand among a look's colour numbers.
constexpr std::array<size_t, 3> kChestLab = {0, 2, 3};

absl::Status Unknown(const char* what, const std::string& name, const std::vector<std::string>& known) {
  return absl::FailedPreconditionError(absl::StrCat(
      "The evidence has no ", what, " ", name, " (it has ", known.empty() ? "none" : absl::StrJoin(known, ", "), ")"));
}
bool Knows(const std::vector<std::string>& known, const std::string& name) {
  return std::find(known.begin(), known.end(), name) != known.end();
}

// Solves a x = b for a symmetric matrix that is positive definite, by its Cholesky factor. `a` holds the
// matrix row by row, of which the part at and below the diagonal is read, and is overwritten; `b` becomes x.
// False for a matrix that is not positive definite.
bool SolveSymmetric(std::vector<double>* a, std::vector<double>* b) {
  const size_t n = b->size();
  std::vector<double>& m = *a;
  for (size_t j = 0; j < n; ++j) {
    double diagonal = m[j * n + j];
    for (size_t k = 0; k < j; ++k)
      diagonal -= m[j * n + k] * m[j * n + k];
    if (!(diagonal > 0))
      return false;
    const double root = std::sqrt(diagonal);
    m[j * n + j] = root;
    for (size_t i = j + 1; i < n; ++i) {
      double value = m[i * n + j];
      for (size_t k = 0; k < j; ++k)
        value -= m[i * n + k] * m[j * n + k];
      m[i * n + j] = value / root;
    }
  }
  std::vector<double>& x = *b;
  for (size_t i = 0; i < n; ++i) {
    for (size_t k = 0; k < i; ++k)
      x[i] -= m[i * n + k] * x[k];
    x[i] /= m[i * n + i];
  }
  for (size_t i = n; i-- > 0;) {
    for (size_t k = i + 1; k < n; ++k)
      x[i] -= m[k * n + i] * x[k];
    x[i] /= m[i * n + i];
  }
  return true;
}

} // namespace

absl::StatusOr<std::vector<SolverReads>> SolverReadsOf(
    const SolverEvidence& evidence,
    const SolverFrontSettings& settings) {
  for (const auto& reader : settings.readers)
    if (!Knows(evidence.readers, reader))
      return Unknown("reader", reader, evidence.readers);
  for (const auto& rule : settings.rules)
    if (!Knows(evidence.bands, rule))
      return Unknown("band", rule, evidence.bands);
  // F2. Per reader and look, the text of the band the reader is surest of.
  const size_t looks = evidence.looks();
  std::vector<SolverReads> all;
  for (const auto& reader : settings.readers) {
    SolverReads reads;
    reads.reader = reader;
    reads.floor = settings.min_confidence.Of(reader);
    reads.text.assign(looks, SolverText());
    reads.confidence.assign(looks, 0.0);
    bool first = true;
    for (const auto& rule : settings.rules) {
      const SolverBandReads* band = evidence.Reads(reader, rule);
      for (size_t look = 0; look < looks; ++look) {
        const SolverText text = band ? band->text[look] : SolverText();
        const double confidence = text.empty() ? 0.0 : band->confidence[look];
        // The first band's text stands until a later band is surer.
        if (first || confidence > reads.confidence[look]) {
          reads.text[look] = text;
          reads.confidence[look] = confidence;
        }
      }
      first = false;
    }
    all.push_back(std::move(reads));
  }
  return all;
}

absl::StatusOr<SolverColour> SolverColourOf(
    const SolverEvidence& evidence,
    const std::vector<SolverReads>& reads,
    const std::vector<SolverIdentity>& identities,
    const SolverFrontSettings& settings) {
  const size_t looks = evidence.looks();
  SolverColour colour;
  colour.z.assign(looks, 0.0);

  // F3. The two-digit numbers one team lists, as skater or goalie, and the other does not.
  std::array<std::array<bool, 100>, 2> worn{};
  for (const auto& identity : identities) {
    if (identity.number < 0 || identity.number > 99)
      return absl::InvalidArgumentError(
          absl::StrCat("The list of players holds the number ", identity.number, ": a number worn is 0 to 99"));
    worn[static_cast<size_t>(identity.team)][static_cast<size_t>(identity.number)] = true;
  }
  const auto only = [&worn](size_t team, SolverText text) {
    // A text worth 11 or more has two characters and no zero in front; 10 is not a number the readers are
    // trusted on.
    return text.value() >= 11 && worn[team][static_cast<size_t>(text.value())] &&
        !worn[1 - team][static_cast<size_t>(text.value())];
  };
  // 1 for team A, -1 for team B, 2 for a look read both ways.
  std::vector<int8_t> label(looks, 0);
  for (const auto& reader : reads)
    for (size_t team = 0; team < 2; ++team) {
      const int8_t sign = team == 0 ? 1 : -1;
      for (size_t look = 0; look < looks; ++look) {
        if (!reader.Counts(look) || !only(team, reader.text[look]))
          continue;
        if (label[look] == -sign)
          label[look] = 2;
        else if (label[look] == 0)
          label[look] = sign;
      }
    }

  const float* x = evidence.look_colour.data();
  std::vector<bool> whole(looks, true);
  for (size_t look = 0; look < looks; ++look)
    for (size_t j = 0; j < kColours; ++j)
      if (!std::isfinite(x[look * kColours + j]))
        whole[look] = false;
  // The labelled looks, in the looks' order; and each team's among them.
  std::vector<size_t> rows, rows_a, rows_b;
  for (size_t look = 0; look < looks; ++look) {
    if (!whole[look] || (label[look] != 1 && label[look] != -1))
      continue;
    rows.push_back(look);
    (label[look] == 1 ? rows_a : rows_b).push_back(look);
  }
  colour.report.labelled_a = static_cast<int64_t>(rows_a.size());
  colour.report.labelled_b = static_cast<int64_t>(rows_b.size());
  if (std::min(colour.report.labelled_a, colour.report.labelled_b) < settings.colour_min_labels)
    return colour;

  // Each colour number's mean and deviation over the labelled looks.
  const double count = static_cast<double>(rows.size());
  std::vector<double> mean(kColours, 0.0), deviation(kColours, 0.0);
  for (const size_t look : rows)
    for (size_t j = 0; j < kColours; ++j)
      mean[j] += static_cast<double>(x[look * kColours + j]);
  for (size_t j = 0; j < kColours; ++j)
    mean[j] /= count;
  for (const size_t look : rows)
    for (size_t j = 0; j < kColours; ++j) {
      const double off = static_cast<double>(x[look * kColours + j]) - mean[j];
      deviation[j] += off * off;
    }
  for (size_t j = 0; j < kColours; ++j)
    deviation[j] = std::sqrt(deviation[j] / count) + kSmallestDeviation;
  const auto standard = [&](size_t look, size_t j) {
    return (static_cast<double>(x[look * kColours + j]) - mean[j]) / deviation[j];
  };

  // The two teams' means, and the scatter of each team's looks about its own mean.
  std::vector<double> mean_a(kColours, 0.0), mean_b(kColours, 0.0);
  for (const size_t look : rows_a)
    for (size_t j = 0; j < kColours; ++j)
      mean_a[j] += standard(look, j);
  for (const size_t look : rows_b)
    for (size_t j = 0; j < kColours; ++j)
      mean_b[j] += standard(look, j);
  for (size_t j = 0; j < kColours; ++j) {
    mean_a[j] /= static_cast<double>(rows_a.size());
    mean_b[j] /= static_cast<double>(rows_b.size());
  }
  std::vector<double> scatter(kColours * kColours, 0.0), centred(kColours);
  const auto add = [&](const std::vector<size_t>& rows, const std::vector<double>& centre) {
    for (const size_t look : rows) {
      for (size_t j = 0; j < kColours; ++j)
        centred[j] = standard(look, j) - centre[j];
      for (size_t j = 0; j < kColours; ++j)
        for (size_t k = 0; k <= j; ++k)
          scatter[j * kColours + k] += centred[j] * centred[k];
    }
  };
  add(rows_a, mean_a);
  add(rows_b, mean_b);
  for (size_t j = 0; j < kColours; ++j)
    for (size_t k = 0; k <= j; ++k)
      scatter[j * kColours + k] = scatter[j * kColours + k] / count + (j == k ? settings.colour_ridge : 0.0);
  std::vector<double> direction(kColours);
  for (size_t j = 0; j < kColours; ++j)
    direction[j] = mean_a[j] - mean_b[j];
  if (!SolveSymmetric(&scatter, &direction))
    return absl::InvalidArgumentError(
        "The colour model has no solution: the ridge of its discriminant, colour_ridge, has to be above 0");
  double offset = 0.0;
  for (size_t j = 0; j < kColours; ++j)
    offset += (mean_a[j] + mean_b[j]) * direction[j];
  offset *= -0.5;

  for (size_t look = 0; look < looks; ++look) {
    if (!whole[look])
      continue;
    double score = 0.0;
    for (size_t j = 0; j < kColours; ++j)
      score += standard(look, j) * direction[j];
    score += offset;
    colour.z[look] =
        std::min(std::max(settings.colour_temper * score, -settings.colour_look_cap), settings.colour_look_cap);
  }
  colour.report.fitted = true;
  double agree = 0.0;
  for (const size_t look : rows_a)
    agree += colour.z[look] > 0 ? 1.0 : 0.0;
  for (const size_t look : rows_b)
    agree += colour.z[look] > 0 ? 0.0 : 1.0;
  colour.report.agreement_with_labels = RoundDecimals(agree / count, 4);
  for (size_t c = 0; c < kChestLab.size(); ++c) {
    double sum_a = 0.0, sum_b = 0.0;
    for (const size_t look : rows_a)
      sum_a += static_cast<double>(x[look * kColours + kChestLab[c]]);
    for (const size_t look : rows_b)
      sum_b += static_cast<double>(x[look * kColours + kChestLab[c]]);
    colour.report.chest_lab_a[c] = RoundDecimals(sum_a / static_cast<double>(rows_a.size()), 1);
    colour.report.chest_lab_b[c] = RoundDecimals(sum_b / static_cast<double>(rows_b.size()), 1);
  }
  return colour;
}

const SolverReads* SolverFront::Reader(std::string_view name) const {
  for (const auto& reader : reads)
    if (reader.reader == name)
      return &reader;
  return nullptr;
}

absl::StatusOr<SolverFront> MakeSolverFront(
    const SolverEvidence& evidence,
    std::vector<SolverIdentity> identities,
    const SolverFrontSettings& settings) {
  SolverFront front;
  front.evidence = &evidence;
  front.identities = std::move(identities);
  auto reads = SolverReadsOf(evidence, settings);
  if (!reads.ok())
    return reads.status();
  front.reads = std::move(*reads);
  auto colour = SolverColourOf(evidence, front.reads, front.identities, settings);
  if (!colour.ok())
    return colour.status();
  front.z = std::move(colour->z);
  front.colour = colour->report;
  return front;
}

std::vector<int64_t> OwnReadInstants(const SolverFront& front, SolverTeam team, int number) {
  const SolverText text = SolverText::OfNumber(number);
  const SolverEvidence& evidence = *front.evidence;
  std::vector<int64_t> instants;
  for (size_t look = 0; look < evidence.looks(); ++look) {
    bool read = false;
    for (const auto& reader : front.reads)
      read = read || (reader.Counts(look) && reader.text[look] == text);
    if (!read)
      continue;
    if (front.fitted() && !(team == SolverTeam::kA ? front.z[look] > 0 : front.z[look] < 0))
      continue;
    // The looks stand in the order of their instants.
    if (instants.empty() || instants.back() != evidence.look_instant[look])
      instants.push_back(evidence.look_instant[look]);
  }
  return instants;
}

} // namespace hm::shifts
