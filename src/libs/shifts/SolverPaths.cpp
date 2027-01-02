#include "hstream/src/libs/shifts/SolverPaths.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <tuple>
#include <utility>

namespace hm::shifts {
namespace {

// A look belongs to the segment of its id whose time span holds its time, to within this many seconds.
constexpr double kLookSlack = 0.051;
// A look that falls into a cut goes to the nearer of the two segments beside it, if that one is nearer
// than this many seconds.
constexpr double kLookReach = 0.26;
// The rows of a window of standing still span at least this share of the window's length; and one window
// is tried every so many rows of an id.
constexpr double kParkSpanShare = 0.8;
constexpr size_t kParkStride = 5;
// The posterior from which a segment is a listed player when a discovered number's looks are explained.
constexpr double kNamed = 0.5;
// A message a node sent its parent is not divided out below this.
constexpr double kSmallestMessage = 1e-300;
// The readers' places in a table of weights.
constexpr size_t kPinned = 0, kStock = 1;
// How many samples or ids of the tracks pass between two questions whether the solve is stopped.
constexpr size_t kAskEvery = 1024;

bool Stopped(const SolverCancelled& cancelled) {
  return cancelled && cancelled();
}

// The number a text spells the way a roster spells it, or -1: one digit, or two of which the first is no 0.
// 07 spells none, and neither does nothing, whose value is 0.
int NumberOf(SolverText text) {
  return text.length() == 1 || text.value() >= 10 ? text.value() : -1;
}

// Whether a weak number shares a digit with a two-digit number: a one-digit number is one of its digits;
// 10 has the same digit in the same place.
bool SharesDigit(int weak, int number) {
  if (weak < 10)
    return weak == number / 10 || weak == number % 10;
  return number / 10 == 1 || number % 10 == 0;
}

// One past the run of equal values that begins at `first`.
template <class T>
size_t RunEnd(const std::vector<T>& values, size_t first) {
  return static_cast<size_t>(
      std::find_if(
          values.begin() + static_cast<int64_t>(first),
          values.end(),
          [&](const T& value) { return value != values[first]; }) -
      values.begin());
}

// A look's tier with a reader: 2 from the sure confidence, 1 from the reader's floor, else 0. And for the
// stock reader, whether the confidence lies below the floor and at or above the least one that counts.
struct Tiers {
  const SolverReads* reader[2] = {nullptr, nullptr};
  std::vector<uint8_t> tier[2];
  std::vector<bool> stock_low; // a look each where the stock reader is in use
};
Tiers TiersOf(const SolverFront& front, const SolverPathsSettings& settings) {
  Tiers tiers;
  tiers.reader[kPinned] = front.Reader(kSolverPinnedReader);
  tiers.reader[kStock] = front.Reader(kSolverStockReader);
  const size_t looks = front.evidence->looks();
  for (const size_t r : {kPinned, kStock}) {
    if (!tiers.reader[r])
      continue;
    const SolverReads& reads = *tiers.reader[r];
    tiers.tier[r].resize(looks);
    for (size_t look = 0; look < looks; ++look)
      tiers.tier[r][look] = static_cast<uint8_t>(
          (reads.confidence[look] >= reads.floor ? 1 : 0) + (reads.confidence[look] >= settings.conf_hi ? 1 : 0));
  }
  if (tiers.reader[kStock]) {
    const SolverReads& stock = *tiers.reader[kStock];
    tiers.stock_low.resize(looks);
    for (size_t look = 0; look < looks; ++look)
      tiers.stock_low[look] = stock.confidence[look] >= settings.conf_min_stock && stock.confidence[look] < stock.floor;
  }
  return tiers;
}

using Weights = std::array<std::array<SolverReadWeight, 100>, 2>;

// A number without a weight has the weights 0.
double WeightAt(const SolverReadWeight& weight, uint8_t tier) {
  if (tier == 0)
    return 0.0;
  return tier == 2 ? weight.sure : weight.floor;
}

// The columns of each number: an identity's column is its place among the identities, plus one.
std::array<std::vector<size_t>, 100> ColumnsOf(const std::vector<SolverIdentity>& identities) {
  std::array<std::vector<size_t>, 100> columns;
  for (size_t x = 0; x < identities.size(); ++x)
    columns[static_cast<size_t>(identities[x].number)].push_back(x + 1);
  return columns;
}

// Adds each look's evidence to its segment's row: for the number a reader gives, the larger of the two
// readers' weights for it, and more where both give it. Counts the looks that read a column's number.
void AddReads(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const Tiers& tiers,
    const Weights& weights,
    const SolverPathsSettings& settings,
    const SolverModel::Paths& model,
    size_t columns,
    std::vector<double>* evidence,
    std::vector<int32_t>* reads) {
  const auto columns_of = ColumnsOf(front.identities);
  const size_t looks = front.evidence->looks();
  for (size_t look = 0; look < looks; ++look) {
    const int64_t segment = segments.look_segment[look];
    if (segment < 0)
      continue;
    // What each reader gives: a number and its weight. A reader that is not in use, or that gives no
    // number, weighs 0.
    int number[2] = {-1, -1};
    double weight[2] = {0.0, 0.0};
    for (const size_t r : {kPinned, kStock}) {
      if (!tiers.reader[r])
        continue;
      number[r] = NumberOf(tiers.reader[r]->text[look]);
      if (number[r] >= 0)
        weight[r] = WeightAt(weights[r][static_cast<size_t>(number[r])], tiers.tier[r][look]);
    }
    // The stock reader's two-digit numbers count from below its floor, at a weight of their own. (One that
    // nobody wears has no column to count in.)
    if (IsTwoDigitNumber(number[kStock]) && tiers.stock_low[look])
      weight[kStock] = std::max(weight[kStock], settings.w2_stock_min);
    // Without a weight there is no read, and so for a number nobody gave.
    const auto add = [&](int of, double w) {
      if (!(w > 0))
        return;
      for (const size_t column : columns_of[static_cast<size_t>(of)]) {
        const size_t at = static_cast<size_t>(segment) * columns + column;
        (*evidence)[at] += w;
        if (reads)
          ++(*reads)[at];
      }
    };
    if (number[kPinned] == number[kStock]) {
      const bool both = weight[kPinned] > 0 && weight[kStock] > 0;
      add(number[kPinned], std::max(weight[kPinned], weight[kStock]) + (both ? model.w2_agree : 0.0));
    } else {
      add(number[kPinned], weight[kPinned]);
      add(number[kStock], weight[kStock]);
    }
  }
}

// From the summed weights of a segment's reads to the logarithm of its evidence for each column, up to a
// constant a segment: the reads' weights bounded, colour for the column's team, and standing still against
// a skater. Nobody of the roster has no read and no team and is no skater: his column stays 0.
void Emissions(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const std::vector<double>& colour,
    const SolverPathsSettings& settings,
    size_t columns,
    std::vector<double>* evidence) {
  for (size_t segment = 0; segment < segments.size(); ++segment)
    for (size_t column = 1; column < columns; ++column) {
      const SolverIdentity& identity = front.identities[column - 1];
      double& value = (*evidence)[segment * columns + column];
      value = std::min(value, settings.w_segment_cap) +
          0.5 * colour[segment] * (identity.team == SolverTeam::kA ? 1.0 : -1.0);
      if (!identity.goalie)
        value -= settings.park_penalty * segments.parked[segment];
    }
}

// One pass: the reads at these weights, the emissions, the posteriors.
std::vector<double> Pass(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const Tiers& tiers,
    const Weights& weights,
    const std::vector<double>& colour,
    const std::vector<double>& prior,
    const SolverPathsSettings& settings,
    const SolverModel::Paths& model,
    std::vector<int32_t>* reads) {
  const size_t columns = prior.size();
  std::vector<double> evidence(segments.size() * columns, 0.0);
  AddReads(front, segments, tiers, weights, settings, model, columns, &evidence, reads);
  Emissions(front, segments, colour, settings, columns, &evidence);
  ChainPosteriors(&evidence, columns, segments.parent, segments.stay, prior, segments.order);
  return evidence;
}

// T15: where each stay begins and ends. Only a stay at the probability to extend is moved: its start to
// the faceoff when it is first seen soon after one, its end to the whistle, or to shortly after the next
// team-mate who came on on the fly.
void ExtendStays(
    const SolverFront& front,
    const SolverPathsSettings& settings,
    std::vector<std::vector<SolverPathStay>>* stays) {
  const SolverClock& clock = front.evidence->clock;
  const auto& play = clock.stretches();
  // The times of each team's entries on the fly, by play stretch.
  std::map<std::pair<SolverTeam, int64_t>, std::vector<double>> entries;
  for (size_t x = 0; x < stays->size(); ++x)
    for (auto& stay : (*stays)[x]) {
      stay.start = stay.first;
      stay.end = stay.last;
      const auto place = clock.Where(stay.first);
      if (!(stay.p >= settings.extend_min) || !place.inside)
        continue;
      const double faceoff = play[static_cast<size_t>(place.stretch)].start;
      if (stay.first - faceoff <= settings.snap_start_s)
        stay.start = faceoff - 0.5;
      else
        entries[{front.identities[x].team, place.stretch}].push_back(stay.first);
    }
  for (auto& entry : entries)
    std::sort(entry.second.begin(), entry.second.end());
  for (size_t x = 0; x < stays->size(); ++x)
    for (auto& stay : (*stays)[x]) {
      const auto place = clock.Where(stay.last);
      if (!(stay.p >= settings.extend_min) || !place.inside)
        continue;
      const double whistle = play[static_cast<size_t>(place.stretch)].end;
      stay.end = whistle + 0.5;
      const auto team = entries.find({front.identities[x].team, place.stretch});
      if (team == entries.end())
        continue;
      // The earliest entry that comes late enough after the stay was last seen.
      for (const double t : team->second)
        if (t > stay.last + settings.exit_entry_after_s) {
          stay.end = std::min(whistle + 0.5, std::max(stay.last, t + settings.exit_lag_s));
          break;
        }
    }
}

} // namespace

absl::StatusOr<SolverPathSegments> CutPathSegments(
    const SolverEvidence& evidence,
    const SolverPathsSettings& settings,
    const SolverCancelled& cancelled) {
  const size_t rows = evidence.tracks();
  const auto& box = evidence.track_box;

  // T1. Contacts: two boxes of one sample that overlap enough are both in contact.
  std::vector<bool> touching(rows, false);
  size_t asked = 0;
  for (size_t first = 0; first < rows;) {
    const size_t past = RunEnd(evidence.track_sample, first);
    for (size_t i = first; i < past; ++i)
      for (size_t k = i + 1; k < past; ++k) {
        const double across =
            std::min(box[i].left + box[i].width, box[k].left + box[k].width) - std::max(box[i].left, box[k].left);
        const double down =
            std::min(box[i].top + box[i].height, box[k].top + box[k].height) - std::max(box[i].top, box[k].top);
        const double shared = std::max(across, 0.0) * std::max(down, 0.0);
        if (shared / (box[i].width * box[i].height + box[k].width * box[k].height - shared) >= settings.iou_cut) {
          touching[i] = true;
          touching[k] = true;
        }
      }
    first = past;
    if (++asked % kAskEvery == 0 && Stopped(cancelled))
      return SolverStopped();
  }

  // The rows by id and then by their step of the ten-a-second grid, rows of one step in their own order.
  // No row of an evidence lies before the row before it (MakeSolverEvidence refuses one that does), so these
  // are each id's rows in the order of their times, by which T4 finds where a window ends.
  std::vector<int64_t> step(rows);
  for (size_t i = 0; i < rows; ++i)
    step[i] = static_cast<int64_t>(RoundHalfEven(evidence.track_t[i] / kSolverTrackStep));
  std::vector<size_t> order(rows);
  std::iota(order.begin(), order.end(), size_t{0});
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    return evidence.track_id[a] != evidence.track_id[b] ? evidence.track_id[a] < evidence.track_id[b]
                                                        : step[a] < step[b];
  });
  std::vector<uint64_t> id(rows);
  std::vector<double> t(rows), played(rows);
  for (size_t i = 0; i < rows; ++i) {
    id[i] = evidence.track_id[order[i]];
    t[i] = evidence.track_t[order[i]];
    played[i] = evidence.clock.Played(t[i]);
  }

  // T4. Standing still: a window of an id, mostly in play, in which its centre and its feet stay inside a
  // share of its height.
  std::vector<bool> parked(rows, false);
  std::vector<double> heights;
  asked = 0;
  for (size_t first = 0; first < rows;) {
    const size_t past = RunEnd(id, first);
    for (size_t i = first; i < past; i += kParkStride) {
      // One past the id's last row inside the window that begins at row i.
      const size_t end = static_cast<size_t>(
          std::upper_bound(
              t.begin() + static_cast<int64_t>(first),
              t.begin() + static_cast<int64_t>(past),
              t[i] + settings.park_window_s) -
          t.begin());
      const double span = t[end - 1] - t[i];
      if (span < kParkSpanShare * settings.park_window_s ||
          played[end - 1] - played[i] < settings.park_play_share * span)
        continue;
      const auto centre = [&](size_t row) { return box[order[row]].left + box[order[row]].width / 2; };
      const auto feet = [&](size_t row) { return box[order[row]].top + box[order[row]].height; };
      double left = centre(i), right = centre(i), top = feet(i), bottom = feet(i);
      heights.clear();
      for (size_t row = i; row < end; ++row) {
        left = std::min(left, centre(row));
        right = std::max(right, centre(row));
        top = std::min(top, feet(row));
        bottom = std::max(bottom, feet(row));
        heights.push_back(box[order[row]].height);
      }
      std::sort(heights.begin(), heights.end());
      const size_t count = heights.size();
      const double median = count % 2 ? heights[count / 2] : (heights[count / 2 - 1] + heights[count / 2]) / 2.0;
      if (std::max(right - left, bottom - top) < settings.park_range_bh * median)
        std::fill(parked.begin() + static_cast<int64_t>(i), parked.begin() + static_cast<int64_t>(end), true);
    }
    first = past;
    if (++asked % kAskEvery == 0 && Stopped(cancelled))
      return SolverStopped();
  }

  // T2. Runs: the contact rows, and the rows between two contact rows of one id that lie close together.
  std::vector<bool> in_contact(rows);
  for (size_t i = 0; i < rows; ++i)
    in_contact[i] = touching[order[i]];
  std::vector<bool> run = in_contact;
  const int64_t merge = static_cast<int64_t>(RoundHalfEven(settings.contact_merge_s / kSolverTrackStep));
  // From the first contact row on, each contact row with the contact row before it; the first with itself,
  // between which nothing lies.
  size_t before = static_cast<size_t>(std::find(in_contact.begin(), in_contact.end(), true) - in_contact.begin());
  for (size_t i = before; i < rows; ++i) {
    if (!in_contact[i])
      continue;
    if (id[i] == id[before] && step[order[i]] - step[order[before]] <= merge)
      std::fill(run.begin() + static_cast<int64_t>(before), run.begin() + static_cast<int64_t>(i), true);
    before = i;
  }

  // T3. A segment begins at an id's first row and wherever the run changes. T5: its parent is the id's
  // segment before it.
  SolverPathSegments segments;
  std::vector<double> parked_rows, play_rows;
  for (size_t i = 0; i < rows; ++i) {
    const bool first_of_id = i == 0 || id[i] != id[i - 1];
    if (first_of_id || run[i] != run[i - 1]) {
      segments.id.push_back(id[i]);
      segments.rows.push_back(0);
      segments.contact.push_back(run[i]);
      segments.t0.push_back(t[i]);
      segments.t1.push_back(t[i]);
      segments.parent.push_back(first_of_id ? -1 : static_cast<int64_t>(segments.size()) - 2);
      parked_rows.push_back(0.0);
      play_rows.push_back(0.0);
    }
    ++segments.rows.back();
    segments.t1.back() = t[i];
    parked_rows.back() += parked[i] ? 1.0 : 0.0;
    play_rows.back() += evidence.clock.InPlay(t[i]) ? 1.0 : 0.0;
  }
  const size_t count = segments.size();
  for (size_t v = 0; v < count; ++v) {
    segments.parked.push_back(parked_rows[v] / std::max(play_rows[v], 1.0));
    segments.stay.push_back(
        segments.parent[v] < 0    ? 0.0
            : segments.contact[v] ? settings.p_stay_into
                                  : settings.p_stay_out);
  }
  segments.order.resize(count);
  std::iota(segments.order.begin(), segments.order.end(), size_t{0});
  std::stable_sort(segments.order.begin(), segments.order.end(), [&](size_t a, size_t b) {
    return segments.t0[a] < segments.t0[b];
  });

  // T6. Looks to segments.
  const size_t looks = evidence.looks();
  segments.look_segment.assign(looks, -1);
  if (count == 0)
    return segments;
  std::vector<size_t> index(count);
  std::iota(index.begin(), index.end(), size_t{0});
  for (size_t look = 0; look < looks; ++look) {
    const uint64_t track = evidence.look_track[look];
    const double time = evidence.look_t[look];
    // The last segment that begins, in the order of id and time, at or before the look's time and slack.
    const auto after = std::upper_bound(index.begin(), index.end(), look, [&](size_t, size_t v) {
      return track != segments.id[v] ? track < segments.id[v] : time + kLookSlack < segments.t0[v];
    });
    const size_t at = after == index.begin() ? 0 : static_cast<size_t>(after - index.begin()) - 1;
    if (segments.id[at] == track && time <= segments.t1[at] + kLookSlack) {
      segments.look_segment[look] = static_cast<int64_t>(at);
    } else {
      // The look falls into a cut: the nearer of that segment and the next, if it is the id's and near.
      double nearest = kLookReach;
      for (const size_t v : {at, std::min(at + 1, count - 1)}) {
        if (segments.id[v] != track)
          continue;
        const double away = std::min(std::fabs(time - segments.t0[v]), std::fabs(time - segments.t1[v]));
        if (away < nearest) {
          nearest = away;
          segments.look_segment[look] = static_cast<int64_t>(v);
        }
      }
    }
  }
  return segments;
}

void ChainPosteriors(
    std::vector<double>* evidence,
    size_t columns,
    const std::vector<int64_t>& parent,
    const std::vector<double>& stay,
    const std::vector<double>& prior,
    const std::vector<size_t>& order) {
  std::vector<double>& rows = *evidence;
  const size_t nodes = parent.size();
  // What a node says of each identity, at and below it: first its own evidence, the largest as 1.
  for (size_t v = 0; v < nodes; ++v) {
    double* row = rows.data() + v * columns;
    const double largest = row[FirstMaximum(row, columns)];
    for (size_t x = 0; x < columns; ++x)
      row[x] = std::exp(row[x] - largest);
  }
  // A node's message to its parent: the parent's identity kept, or one drawn anew.
  std::vector<double> message(columns);
  const auto tell = [&](size_t v) {
    const double* row = rows.data() + v * columns;
    double drawn = 0.0;
    for (size_t x = 0; x < columns; ++x)
      drawn += prior[x] * row[x];
    for (size_t x = 0; x < columns; ++x)
      message[x] = stay[v] * row[x] + (1.0 - stay[v]) * drawn;
  };
  // Upward, children before parents.
  for (size_t i = order.size(); i-- > 0;) {
    const size_t v = order[i];
    double* row = rows.data() + v * columns;
    double sum = 0.0;
    for (size_t x = 0; x < columns; ++x)
      sum += row[x];
    if (sum > 0)
      for (size_t x = 0; x < columns; ++x)
        row[x] /= sum;
    if (parent[v] < 0)
      continue;
    tell(v);
    double* above = rows.data() + static_cast<size_t>(parent[v]) * columns;
    for (size_t x = 0; x < columns; ++x)
      above[x] *= message[x];
  }
  // Downward, parents before children: a row becomes its node's posterior, and a child reads its parent's.
  std::vector<double> predicted(columns);
  for (const size_t v : order) {
    double* row = rows.data() + v * columns;
    if (parent[v] < 0) {
      predicted = prior;
    } else {
      // The parent's belief without what this node told it.
      tell(v);
      const double* above = rows.data() + static_cast<size_t>(parent[v]) * columns;
      double sum = 0.0;
      for (size_t x = 0; x < columns; ++x) {
        predicted[x] = above[x] / std::max(message[x], kSmallestMessage);
        sum += predicted[x];
      }
      for (size_t x = 0; x < columns; ++x)
        predicted[x] = stay[v] * (sum > 0 ? predicted[x] / sum : prior[x]) + (1.0 - stay[v]) * prior[x];
    }
    double sum = 0.0;
    for (size_t x = 0; x < columns; ++x) {
      row[x] *= predicted[x];
      sum += row[x];
    }
    for (size_t x = 0; x < columns; ++x)
      row[x] = sum > 0 ? row[x] / sum : prior[x];
  }
}

absl::StatusOr<SolverPathBeliefs> InferPathIdentities(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const SolverPathsSettings& settings,
    const SolverModel::Paths& model,
    const SolverCancelled& cancelled) {
  const SolverEvidence& evidence = *front.evidence;
  const size_t looks = evidence.looks(), count = segments.size();
  SolverPathBeliefs beliefs;
  beliefs.columns = front.identities.size() + 1;
  const size_t columns = beliefs.columns;

  // T9. The prior: nobody of the roster, and the identities alike.
  std::vector<double> prior(columns, settings.p_other);
  for (size_t x = 1; x < columns; ++x)
    prior[x] = (1.0 - settings.p_other) / static_cast<double>(columns - 1);
  // A segment's colour: the log-odds of its looks inside the picture, summed and bounded.
  beliefs.colour.assign(count, 0.0);
  for (size_t look = 0; look < looks; ++look)
    if (segments.look_segment[look] >= 0)
      beliefs.colour[static_cast<size_t>(segments.look_segment[look])] +=
          evidence.look_in_source[look] ? front.z[look] : 0.0;
  for (double& colour : beliefs.colour)
    colour = std::min(std::max(colour, -settings.colour_segment_cap), settings.colour_segment_cap);

  // T7, T8. The first table: the two-digit numbers of the identities, each reader in use.
  const Tiers tiers = TiersOf(front, settings);
  std::array<bool, 100> listed{};
  for (const auto& identity : front.identities) {
    const size_t number = static_cast<size_t>(identity.number);
    listed[number] = true;
    if (!IsTwoDigitNumber(identity.number))
      continue;
    if (tiers.reader[kPinned])
      beliefs.weights[kPinned][number] = {true, model.w2_pinned[0], model.w2_pinned[1]};
    if (tiers.reader[kStock])
      beliefs.weights[kStock][number] = {true, model.w2_stock[0], model.w2_stock[1]};
  }

  // T11, the first pass: which bodies are surely somebody of a two-digit number.
  std::vector<int> sure(looks, 0);
  {
    const std::vector<double> first =
        Pass(front, segments, tiers, beliefs.weights, beliefs.colour, prior, settings, model, nullptr);
    std::vector<int> body(count, 0);
    for (size_t v = 0; v < count; ++v) {
      const size_t best = FirstMaximum(first.data() + v * columns, columns);
      if (best > 0 && first[v * columns + best] >= settings.sure_body &&
          IsTwoDigitNumber(front.identities[best - 1].number))
        body[v] = front.identities[best - 1].number;
    }
    for (size_t look = 0; look < looks; ++look)
      if (segments.look_segment[look] >= 0 && evidence.look_in_source[look])
        sure[look] = body[static_cast<size_t>(segments.look_segment[look])];
  }
  if (Stopped(cancelled))
    return SolverStopped();

  // The weak numbers: weighed by how often a reader gives them on the looks inside the picture of bodies
  // that are surely a player of a two-digit number that shares no digit with them.
  for (int weak = 0; weak <= 10; ++weak) {
    if (!listed[static_cast<size_t>(weak)])
      continue;
    const SolverText text = SolverText::OfNumber(weak);
    double other = 0.0, given[2] = {0.0, 0.0};
    for (size_t look = 0; look < looks; ++look) {
      if (sure[look] == 0 || SharesDigit(weak, sure[look]))
        continue;
      other += 1.0;
      for (const size_t r : {kPinned, kStock})
        if (tiers.reader[r] && tiers.tier[r][look] > 0 && tiers.reader[r]->text[look] == text)
          given[r] += 1.0;
    }
    for (const size_t r : {kPinned, kStock}) {
      if (!tiers.reader[r])
        continue;
      const double invented = std::max((given[r] + 0.5) / (other + settings.rate_prior_looks), settings.invented_floor);
      const double hit = r == kPinned ? settings.hit_rate.pinned : settings.hit_rate.stock;
      const double weight = std::min(settings.w1_cap, std::max(0.0, settings.w1_scale * std::log(hit / invented)));
      if (weight > 0)
        beliefs.weights[r][static_cast<size_t>(weak)] = {true, weight, weight + settings.w1_hi_bonus};
    }
  }

  // The second pass, with the whole table.
  beliefs.reads.assign(count * columns, 0);
  beliefs.posterior =
      Pass(front, segments, tiers, beliefs.weights, beliefs.colour, prior, settings, model, &beliefs.reads);
  if (Stopped(cancelled))
    return SolverStopped();
  return beliefs;
}

std::vector<SolverDiscovery> DiscoverNumbers(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const SolverPathBeliefs& beliefs,
    const SolverPathsSettings& settings) {
  std::vector<SolverDiscovery> found;
  const SolverReads* stock = front.Reader(kSolverStockReader);
  if (!stock || settings.discover_min_looks <= 0)
    return found;
  const size_t looks = front.evidence->looks(), count = segments.size();
  // For each number: the segments of the looks at which the stock reader gives it at the confidence that
  // counts here, a segment as often as it has such looks, in ascending order.
  std::array<std::vector<size_t>, 100> seen;
  for (size_t look = 0; look < looks; ++look) {
    const int number = NumberOf(stock->text[look]);
    if (number >= 0 && stock->confidence[look] >= settings.discover_confidence && segments.look_segment[look] >= 0)
      seen[static_cast<size_t>(number)].push_back(static_cast<size_t>(segments.look_segment[look]));
  }
  for (auto& of : seen)
    std::sort(of.begin(), of.end());
  // How many such looks of a number a segment has.
  const auto on = [&](int number, size_t v) {
    const auto& all = seen[static_cast<size_t>(number)];
    const auto range = std::equal_range(all.begin(), all.end(), v);
    return range.second - range.first;
  };
  std::array<std::array<bool, 100>, 2> listed{};
  for (const auto& identity : front.identities)
    listed[static_cast<size_t>(identity.team)][static_cast<size_t>(identity.number)] = true;
  // A segment's listed player, where it has one: its best column at the posterior that names, or -1.
  std::vector<int> named(count, -1);
  for (size_t v = 0; v < count; ++v) {
    const size_t best = beliefs.Best(v);
    if (best > 0 && beliefs.Posterior(v, best) >= kNamed)
      named[v] = front.identities[best - 1].number;
  }

  for (int number = 11; number <= 99; ++number) {
    const auto& all = seen[static_cast<size_t>(number)];
    for (const size_t team : {size_t{0}, size_t{1}}) {
      if (listed[team][static_cast<size_t>(number)])
        continue;
      const double sign = team == 0 ? 1.0 : -1.0;
      // 1. Its looks on bodies of the team's colour: their segments, ascending.
      std::vector<size_t> ours;
      int64_t theirs = 0;
      for (const size_t v : all) {
        if (sign * beliefs.colour[v] >= settings.discover_colour)
          ours.push_back(v);
        if (-sign * beliefs.colour[v] >= settings.discover_colour)
          ++theirs;
      }
      const double total = static_cast<double>(ours.size());
      if (static_cast<int64_t>(ours.size()) < settings.discover_min_looks)
        continue;
      // 2. A number the other team lists: enough of them beside those on the other team's colour.
      if (listed[1 - team][static_cast<size_t>(number)] &&
          total < settings.discover_other_team_share * static_cast<double>(theirs))
        continue;
      // 3. Segments that hold two or more of them.
      int64_t repeated = 0;
      for (size_t i = 0; i < ours.size();) {
        const size_t past = RunEnd(ours, i);
        if (past - i >= 2)
          ++repeated;
        i = past;
      }
      if (repeated < settings.discover_min_segments)
        continue;
      // 4. Looks a listed number explains: the body is a listed player of another number, a two-digit one,
      // or a weak one that is read on the body at least as often.
      double explained = 0.0;
      for (const size_t v : ours) {
        if (named[v] < 0 || named[v] == number)
          continue;
        if (IsTwoDigitNumber(named[v]) || on(named[v], v) >= on(number, v))
          explained += 1.0;
      }
      const double share = explained / total;
      if (share > settings.discover_max_explained)
        continue;
      // 5. A listed one-digit team-mate whose digit it holds, read on those bodies too often.
      bool digit_read = false;
      for (const int digit : {number / 10, number % 10}) {
        if (!listed[team][static_cast<size_t>(digit)])
          continue;
        double reads = 0.0;
        for (size_t i = 0; i < ours.size(); i = RunEnd(ours, i))
          reads += static_cast<double>(on(digit, ours[i]));
        if (reads >= settings.discover_digit_ratio * total)
          digit_read = true;
      }
      if (digit_read)
        continue;
      found.push_back(
          {team == 0 ? SolverTeam::kA : SolverTeam::kB,
           number,
           static_cast<int64_t>(ours.size()),
           repeated,
           RoundDecimals(share, 2)});
    }
  }
  return found;
}

std::vector<std::vector<SolverPathStay>> PathStays(
    const SolverFront& front,
    const SolverPathSegments& segments,
    const SolverPathBeliefs& beliefs,
    const SolverPathsSettings& settings) {
  const SolverClock& clock = front.evidence->clock;
  std::vector<std::vector<SolverPathStay>> stays(front.identities.size());
  // T14. A skater's sightings, in time order, joined into stays.
  for (size_t x = 0; x < front.identities.size(); ++x) {
    if (front.identities[x].goalie)
      continue;
    auto& mine = stays[x];
    for (const size_t v : segments.order) {
      const double p = beliefs.Posterior(v, x + 1);
      if (!(p >= settings.node_min))
        continue;
      const double a = segments.t0[v], b = segments.t1[v] + kSolverTrackStep;
      bool join = false;
      if (!mine.empty()) {
        const SolverPathStay& last = mine.back();
        if (a <= last.last) {
          join = true;
        } else {
          const auto before = clock.Where(last.last), now = clock.Where(a);
          if (before == now) {
            // Both in one stoppage, or both in one play stretch and probably one stay.
            const double same =
                1.0 / (1.0 + std::exp((a - last.last - settings.same_stay_g50_s) / settings.same_stay_slope_s));
            join = !before.inside || last.p * p * same >= settings.bridge_min;
          }
        }
      }
      if (join) {
        SolverPathStay& last = mine.back();
        last.last = std::max(last.last, b);
        last.reads += beliefs.Reads(v, x + 1);
        last.p = std::max(last.p, p);
      } else {
        SolverPathStay stay;
        stay.first = a;
        stay.last = b;
        stay.p = p;
        stay.reads = beliefs.Reads(v, x + 1);
        mine.push_back(stay);
      }
    }
  }
  ExtendStays(front, settings, &stays);
  return stays;
}

std::vector<SolverPathShift> PathShifts(
    const std::vector<SolverPathStay>& stays,
    const SolverClock& clock,
    const SolverPathsSettings& settings) {
  // T16.
  std::vector<SolverPathShift> shifts;
  for (const auto& stay : stays) {
    if (stay.end - stay.start < settings.min_shift_s)
      continue;
    bool join = false;
    if (!shifts.empty()) {
      const SolverPathShift& last = shifts.back();
      if (stay.start <= last.end) {
        join = true;
      } else {
        // Only a stoppage separates them: the one ends and the other begins in the same stoppage.
        const auto before = clock.Where(last.end), now = clock.Where(stay.start);
        join = !before.inside && before == now;
      }
    }
    if (join) {
      SolverPathShift& last = shifts.back();
      last.end = std::max(last.end, stay.end);
      last.reads += stay.reads;
      last.p = std::max(last.p, stay.p);
    } else {
      shifts.push_back({stay.start, stay.end, stay.p, stay.reads});
    }
  }
  return shifts;
}

std::array<std::vector<int>, 2> ReplacedNumbers(
    const SolverFront& front,
    const std::vector<SolverSkater>& skaters,
    const std::vector<std::vector<SolverPathShift>>& shifts,
    const std::vector<SolverDiscovery>& discovered,
    const SolverPathsSettings& settings) {
  // T13.
  std::array<std::vector<int>, 2> replaced;
  for (const size_t team : {size_t{0}, size_t{1}}) {
    const SolverTeam side = team == 0 ? SolverTeam::kA : SolverTeam::kB;
    // The numbers discovered on this team: as many make room, and none of them does.
    std::vector<int> found;
    for (const auto& discovery : discovered)
      if (discovery.team == side)
        found.push_back(discovery.number);
    // How long his shifts last in all, the instants that read him, his number.
    std::vector<std::tuple<double, size_t, int>> unseen;
    for (size_t s = 0; s < skaters.size(); ++s) {
      const int number = skaters[s].number;
      if (skaters[s].team != side || !IsTwoDigitNumber(number) ||
          std::find(found.begin(), found.end(), number) != found.end())
        continue;
      double seconds = 0.0;
      for (const auto& shift : shifts[s])
        seconds += shift.end - shift.start;
      if (seconds <= settings.replace_max_stay_s)
        unseen.emplace_back(seconds, OwnReadInstants(front, side, number).size(), number);
    }
    std::sort(unseen.begin(), unseen.end());
    for (size_t i = 0; i < std::min(found.size(), unseen.size()); ++i)
      replaced[team].push_back(std::get<2>(unseen[i]));
  }
  return replaced;
}

absl::StatusOr<SolverPaths> SolvePaths(
    const SolverEvidence& evidence,
    const SolverRoster& roster,
    const SolverFrontSettings& front_settings,
    const SolverPathsSettings& paths_settings,
    const SolverModel& model,
    const SolverCancelled& cancelled) {
  auto listed = SolverIdentities(roster);
  if (!listed.ok())
    return listed.status();
  std::vector<SolverIdentity> identities = std::move(*listed);
  SolverPaths paths;
  auto front = MakeSolverFront(evidence, identities, front_settings);
  if (!front.ok())
    return front.status();
  paths.front = std::move(*front);
  paths.ran = evidence.tracks() > 0 && !evidence.play.empty() && !identities.empty() && evidence.looks() > 0;

  const auto skaters = [&]() {
    std::vector<SolverSkater> of;
    for (const auto& identity : identities)
      if (!identity.goalie)
        of.push_back({identity.team, identity.number});
    return of;
  };
  if (!paths.ran) {
    paths.skaters = skaters();
    paths.shifts.assign(paths.skaters.size(), {});
    return paths;
  }

  auto cut = CutPathSegments(evidence, paths_settings, cancelled);
  if (!cut.ok())
    return cut.status();
  const SolverPathSegments segments = std::move(*cut);
  SolverPathBeliefs beliefs;
  // Decoder T's identities for the front end as it is; and the front end again, for a changed list.
  const auto infer = [&]() -> absl::Status {
    auto inferred = InferPathIdentities(paths.front, segments, paths_settings, model.paths, cancelled);
    if (!inferred.ok())
      return inferred.status();
    beliefs = std::move(*inferred);
    return absl::OkStatus();
  };
  const auto again = [&]() -> absl::Status {
    auto made = MakeSolverFront(evidence, identities, front_settings);
    if (!made.ok())
      return made.status();
    paths.front = std::move(*made);
    return infer();
  };
  // Decoder T's answer for the list as it is.
  const auto answer = [&]() {
    paths.skaters = skaters();
    const auto stays = PathStays(paths.front, segments, beliefs, paths_settings);
    paths.shifts.clear();
    for (size_t x = 0; x < identities.size(); ++x)
      if (!identities[x].goalie)
        paths.shifts.push_back(PathShifts(stays[x], evidence.clock, paths_settings));
  };
  if (const auto status = infer(); !status.ok())
    return status;

  // T12. Numbers the roster lacks, one at a time: the next may be this one misread.
  for (int64_t round = 0; round < paths_settings.discover_rounds; ++round) {
    const auto found = DiscoverNumbers(paths.front, segments, beliefs, paths_settings);
    if (found.empty())
      break;
    // The most looks; of equals the later team, then the larger number.
    const auto best = std::max_element(found.begin(), found.end(), [](const auto& a, const auto& b) {
      return std::make_tuple(a.looks, a.team, a.number) < std::make_tuple(b.looks, b.team, b.number);
    });
    paths.discovered.push_back(*best);
    identities.push_back({best->team, best->number, false});
    if (const auto status = again(); !status.ok())
      return status;
  }

  // T13. A discovered number takes the place of a listed number that decoder T hardly names.
  answer();
  paths.replaced = ReplacedNumbers(paths.front, paths.skaters, paths.shifts, paths.discovered, paths_settings);
  if (!paths.replaced[0].empty() || !paths.replaced[1].empty()) {
    // A goalie's number is no skater's of his team, so no goalie goes with a replaced skater.
    identities.erase(
        std::remove_if(
            identities.begin(),
            identities.end(),
            [&](const SolverIdentity& identity) {
              const auto& off = paths.replaced[static_cast<size_t>(identity.team)];
              return std::find(off.begin(), off.end(), identity.number) != off.end();
            }),
        identities.end());
    if (const auto status = again(); !status.ok())
      return status;
    answer();
  }
  return paths;
}

std::vector<bool> PathMask(const std::vector<SolverPathShift>& shifts, int64_t seconds) {
  std::vector<SolverSpan> intervals;
  for (const auto& shift : shifts)
    intervals.push_back({shift.start, shift.end});
  return SecondsMask(intervals, seconds);
}

} // namespace hm::shifts
