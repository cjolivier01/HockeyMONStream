#include "hstream/src/libs/shifts/SolverSuggest.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include "hstream/src/libs/shifts/SolverFront.h"
#include "hstream/src/libs/shifts/SolverLineup.h"
#include "hstream/src/libs/shifts/SolverPresence.h"

namespace hm::shifts {
namespace {

constexpr size_t kColours = kEvidenceColourValues;
// Added to a colour number's spread before it divides, so that a number every look shares divides by
// something.
constexpr double kLeastSpread = 1e-6;
// The direction is found by multiplying again and again: it stops when no part of it moves by this much,
// and after this many turns at the latest.
constexpr double kDirectionSettled = 1e-13;
constexpr int kMostDirectionTurns = 10000;

// The whole number of times `by` goes into `value`, as the measured program divides: exactly, not by the
// quotient's rounding. `by` is above 0.
double WholeTimes(double value, double by) {
  const double left = std::fmod(value, by);
  double times = (value - left) / by;
  if (left < 0)
    times -= 1.0;
  const double whole = std::floor(times);
  return times - whole > 0.5 ? whole + 1.0 : whole;
}

// The direction in which rows of `kColours` numbers, each column with a mean of 0, vary most, as far as
// multiplying finds it: a vector of length 1 that begins as the scatter's widest column and is multiplied
// by the scatter again and again, until no part of it moves or its turns are through, and is then turned
// so that its largest part is above 0. Such a vector turns to the direction the scatter stretches most
// among those its start has a part in. That is the direction the rows vary most in unless the widest
// column stands across that one, or so nearly that the multiplying ends before the vector has turned. It
// takes a coincidence in the scatter, which is not to be expected of colours measured from pictures; a
// made-up game can have one. The plainest is a widest number that varies with no other: every other part
// of its column is 0, the multiplying never leaves the column, and the column's own direction is returned
// whether or not the rows vary more in another. All zeros for rows that do not vary.
std::vector<double> WidestDirection(const std::vector<double>& centred, size_t rows) {
  std::vector<double> scatter(kColours * kColours, 0.0);
  for (size_t row = 0; row < rows; ++row) {
    const double* z = centred.data() + row * kColours;
    for (size_t a = 0; a < kColours; ++a)
      for (size_t b = a; b < kColours; ++b)
        scatter[a * kColours + b] += z[a] * z[b];
  }
  size_t widest = 0;
  for (size_t a = 0; a < kColours; ++a) {
    for (size_t b = 0; b < a; ++b)
      scatter[a * kColours + b] = scatter[b * kColours + a];
    if (scatter[a * kColours + a] > scatter[widest * kColours + widest])
      widest = a;
  }
  // Begun from the scatter's widest column. Where that column stands across the direction that is looked
  // for, the multiplying does not find it: the function's head says when.
  std::vector<double> direction(
      scatter.begin() + static_cast<int64_t>(widest * kColours),
      scatter.begin() + static_cast<int64_t>((widest + 1) * kColours));
  const auto unit = [](std::vector<double>* v) {
    double square = 0.0;
    for (const double x : *v)
      square += x * x;
    const double length = std::sqrt(square);
    if (!(length > 0))
      return false;
    for (double& x : *v)
      x /= length;
    return true;
  };
  if (!unit(&direction))
    return std::vector<double>(kColours, 0.0);
  std::vector<double> next(kColours);
  for (int turn = 0; turn < kMostDirectionTurns; ++turn) {
    for (size_t a = 0; a < kColours; ++a) {
      double sum = 0.0;
      for (size_t b = 0; b < kColours; ++b)
        sum += scatter[a * kColours + b] * direction[b];
      next[a] = sum;
    }
    if (!unit(&next))
      return std::vector<double>(kColours, 0.0);
    double moved = 0.0;
    for (size_t a = 0; a < kColours; ++a)
      moved = std::max(moved, std::fabs(next[a] - direction[a]));
    direction = next;
    if (moved < kDirectionSettled)
      break;
  }
  size_t largest = 0;
  for (size_t a = 0; a < kColours; ++a)
    if (std::fabs(direction[a]) > std::fabs(direction[largest]))
      largest = a;
  if (direction[largest] < 0)
    for (double& x : direction)
      x = -x;
  return direction;
}

// The mean of each column over the rows of one group.
std::vector<double> GroupMean(
    const std::vector<double>& rows,
    const std::vector<bool>& group,
    bool which,
    size_t* count) {
  std::vector<double> mean(kColours, 0.0);
  *count = 0;
  for (size_t row = 0; row < group.size(); ++row) {
    if (group[row] != which)
      continue;
    ++*count;
    for (size_t c = 0; c < kColours; ++c)
      mean[c] += rows[row * kColours + c];
  }
  for (double& value : mean)
    value /= static_cast<double>(*count);
  return mean;
}

// The squared distance of a row from a mean, the squares added as the measured program's array library
// adds a row.
double SquaredDistance(const double* row, const std::vector<double>& mean) {
  double squares[kColours];
  for (size_t c = 0; c < kColours; ++c) {
    const double apart = row[c] - mean[c];
    squares[c] = apart * apart;
  }
  return LineupSum(squares, kColours);
}

// Rows split in two groups by their colour: begun from the side of their mean each lies on along the
// direction they vary most in, as `WidestDirection` finds it, then each to the nearer of the two groups'
// means, until nothing changes or a group is empty, for `rounds` rounds at most. True is the second group.
std::vector<bool> TwoGroups(const std::vector<double>& rows, size_t count, int64_t rounds) {
  std::vector<double> mean(kColours, 0.0);
  for (size_t row = 0; row < count; ++row)
    for (size_t c = 0; c < kColours; ++c)
      mean[c] += rows[row * kColours + c];
  for (double& value : mean)
    value /= static_cast<double>(count);
  std::vector<double> centred(rows.size());
  for (size_t row = 0; row < count; ++row)
    for (size_t c = 0; c < kColours; ++c)
      centred[row * kColours + c] = rows[row * kColours + c] - mean[c];
  const std::vector<double> direction = WidestDirection(centred, count);
  std::vector<bool> group(count, false);
  for (size_t row = 0; row < count; ++row) {
    double along = 0.0;
    for (size_t c = 0; c < kColours; ++c)
      along += centred[row * kColours + c] * direction[c];
    group[row] = along > 0;
  }
  for (int64_t round = 0; round < rounds; ++round) {
    size_t first = 0, second = 0;
    const std::vector<double> mean_first = GroupMean(rows, group, false, &first);
    const std::vector<double> mean_second = GroupMean(rows, group, true, &second);
    if (first == 0 || second == 0)
      break;
    std::vector<bool> next(count);
    for (size_t row = 0; row < count; ++row)
      next[row] = SquaredDistance(rows.data() + row * kColours, mean_second) <
          SquaredDistance(rows.data() + row * kColours, mean_first);
    if (next == group)
      break;
    group = std::move(next);
  }
  return group;
}

} // namespace

absl::StatusOr<SolverSuggestion> SuggestRoster(
    const SolverEvidence& evidence,
    const SolverFrontSettings& front_settings,
    const SolverSuggestSettings& settings,
    const std::vector<int>* known) {
  // The stock reader alone, from the suggestion's own confidence on.
  SolverFrontSettings reading = front_settings;
  reading.readers = {kSolverStockReader};
  reading.min_confidence.stock = settings.confidence;
  auto reads = SolverReadsOf(evidence, reading);
  if (!reads.ok())
    return reads.status();
  const size_t looks = evidence.looks();
  SolverFront front;
  front.evidence = &evidence;
  front.reads = std::move(*reads);
  front.z.assign(looks, 0.0);
  SolverPresenceSettings chaining;
  chaining.chain_gap_s = settings.chain_gap_s;
  chaining.contest_margin_s = settings.contest_margin_s;
  const SolverSightings sightings = PresenceSightings(front, chaining);
  const size_t count = sightings.size();

  // 1. The sightings that count; and each read's look, in the sightings' order: a sighting's reads stand
  // together, by time.
  const SolverReads& stock = front.reads[0];
  std::vector<size_t> read_look;
  for (size_t look = 0; look < looks; ++look)
    if (stock.Counts(look) && !stock.text[look].empty())
      read_look.push_back(look);
  std::stable_sort(read_look.begin(), read_look.end(), [&](size_t a, size_t b) {
    return std::make_pair(evidence.look_track[a], stock.text[a].value()) <
        std::make_pair(evidence.look_track[b], stock.text[b].value());
  });
  std::vector<size_t> read_sighting;
  for (size_t s = 0; s < count; ++s)
    read_sighting.insert(read_sighting.end(), static_cast<size_t>(sightings.reads[s]), s);
  if (read_sighting.size() != read_look.size())
    return absl::InternalError("The sightings of the roster suggestion do not hold its reads");
  std::vector<bool> usable(count);
  for (size_t s = 0; s < count; ++s)
    usable[s] = sightings.Usable(s) && sightings.reads[s] >= settings.min_reads;

  // 2. The two sides, from the colours of the looks that are surest to show a number that is worn.
  std::vector<bool> whole(looks);
  for (size_t look = 0; look < looks; ++look) {
    whole[look] = true;
    for (size_t c = 0; c < kColours; ++c)
      whole[look] = whole[look] && std::isfinite(evidence.look_colour[look * kColours + c]);
  }
  std::vector<size_t> sure;
  for (size_t i = 0; i < read_look.size(); ++i)
    if (usable[read_sighting[i]] && IsTwoDigitNumber(sightings.number[read_sighting[i]]) && whole[read_look[i]])
      sure.push_back(read_look[i]);
  SolverSuggestion suggestion;
  if (static_cast<int64_t>(sure.size()) < settings.min_looks)
    return suggestion;
  suggestion.found = true;
  // Each colour number's mean and spread over those looks.
  std::vector<double> mean(kColours, 0.0), spread(kColours, 0.0);
  for (const size_t look : sure)
    for (size_t c = 0; c < kColours; ++c)
      mean[c] += static_cast<double>(evidence.look_colour[look * kColours + c]);
  for (double& value : mean)
    value /= static_cast<double>(sure.size());
  for (const size_t look : sure)
    for (size_t c = 0; c < kColours; ++c) {
      const double apart = static_cast<double>(evidence.look_colour[look * kColours + c]) - mean[c];
      spread[c] += apart * apart;
    }
  for (double& value : spread)
    value = std::sqrt(value / static_cast<double>(sure.size())) + kLeastSpread;
  const auto standard = [&](size_t look, double* row) {
    for (size_t c = 0; c < kColours; ++c)
      row[c] = (static_cast<double>(evidence.look_colour[look * kColours + c]) - mean[c]) / spread[c];
  };
  std::vector<double> rows(sure.size() * kColours);
  for (size_t i = 0; i < sure.size(); ++i)
    standard(sure[i], rows.data() + i * kColours);
  const std::vector<bool> group = TwoGroups(rows, sure.size(), settings.rounds);
  size_t in_first = 0, in_second = 0;
  const std::vector<double> mean_first = GroupMean(rows, group, false, &in_first);
  const std::vector<double> mean_second = GroupMean(rows, group, true, &in_second);

  // 3. Every look with a whole colour to the nearer mean: 1 the second side, 0 the first, -1 no side. With
  // an empty group there is one side, the first.
  std::vector<int> look_side(looks, -1);
  for (size_t look = 0; look < looks; ++look) {
    if (!whole[look])
      continue;
    double row[kColours];
    standard(look, row);
    look_side[look] =
        in_first > 0 && in_second > 0 && SquaredDistance(row, mean_second) < SquaredDistance(row, mean_first) ? 1 : 0;
  }
  std::vector<int64_t> on_second(count, 0), with_side(count, 0);
  for (size_t i = 0; i < read_look.size(); ++i) {
    on_second[read_sighting[i]] += look_side[read_look[i]] == 1;
    with_side[read_sighting[i]] += look_side[read_look[i]] >= 0;
  }
  std::vector<int> side(count, -1);
  for (size_t s = 0; s < count; ++s) {
    const double share = with_side[s] > 0 ? static_cast<double>(on_second[s]) / static_cast<double>(with_side[s]) : 0.5;
    side[s] = share >= settings.side_share ? 1 : share <= 1 - settings.side_share ? 0 : -1;
  }

  // 4. Each side's numbers.
  for (const int which : {0, 1}) {
    // A number's counting sightings on this side, and the numbers each tracker id shows there.
    std::map<int, std::vector<size_t>> of_number;
    std::map<uint64_t, std::set<int>> on_track;
    for (size_t s = 0; s < count; ++s) {
      if (!usable[s] || side[s] != which)
        continue;
      of_number[sightings.number[s]].push_back(s);
      on_track[sightings.track[s]].insert(sightings.number[s]);
    }
    // By falling count, then by rising number.
    std::vector<int> numbers;
    for (const auto& entry : of_number)
      numbers.push_back(entry.first);
    std::stable_sort(
        numbers.begin(), numbers.end(), [&](int a, int b) { return of_number[a].size() > of_number[b].size(); });
    for (const int number : numbers) {
      const std::vector<size_t>& own = of_number[number];
      const int64_t seen = static_cast<int64_t>(own.size());
      std::set<int64_t> minutes;
      for (const size_t s : own)
        minutes.insert(static_cast<int64_t>(WholeTimes(sightings.t0[s], 60.0)));
      const bool weak = !IsTwoDigitNumber(number);
      if (seen < (weak ? settings.weak_min_sightings : settings.min_sightings) ||
          static_cast<int64_t>(minutes.size()) < (weak ? settings.weak_min_minutes : settings.min_minutes))
        continue;
      // The sightings of it on whose ids a number stands that the side shows more often.
      std::map<int, int64_t> shared;
      for (const size_t s : own)
        for (const int other : on_track[sightings.track[s]])
          if (other != number && static_cast<int64_t>(of_number[other].size()) > seen)
            ++shared[other];
      int64_t most = 0;
      for (const auto& entry : shared)
        most = std::max(most, entry.second);
      if (most > 0 && static_cast<double>(most) >= settings.max_shared * static_cast<double>(seen))
        continue;
      suggestion.sides[static_cast<size_t>(which)].push_back({number, seen, static_cast<int64_t>(minutes.size())});
    }
  }
  if (known) {
    // The side that holds more of the known numbers is the known team's, and stands first. Where both hold
    // as many, the known numbers say nothing of the two, which stay in their order.
    const auto held = [&](size_t which) {
      int64_t hits = 0;
      for (const SolverSuggestedNumber& row : suggestion.sides[which])
        hits += std::find(known->begin(), known->end(), row.number) != known->end();
      return hits;
    };
    const int64_t first = held(0), second = held(1);
    if (second > first)
      std::swap(suggestion.sides[0], suggestion.sides[1]);
    suggestion.known_first = first != second;
  }
  return suggestion;
}

} // namespace hm::shifts
