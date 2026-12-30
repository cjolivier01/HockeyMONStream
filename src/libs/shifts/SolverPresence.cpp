#include "hstream/src/libs/shifts/SolverPresence.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <string>
#include <utility>

#include "absl/strings/str_cat.h"

namespace hm::shifts {
namespace {

// What a second weighs for a stay over a rest is taken inside e to this, either way.
constexpr double kMostLogOdds = 40.0;
// The share of the periods' seconds that is play, or that is not, is not taken below this where a change's
// share is divided by it.
constexpr double kSmallestShare = 1e-3;
// A skater is on in the first second with a probability inside these.
constexpr double kLeastOnShare = 0.05, kMostOnShare = 0.9;
// How often a team-mate is on while a receiver is, or is not, is taken inside this and what is left of 1.
constexpr double kLeastMateShare = 1e-3;
// A sighting of this many reads or more is one a team-mate is known by.
constexpr int64_t kRepeatedReads = 2;

bool Stopped(const SolverCancelled& cancelled) {
  return cancelled && cancelled();
}

double Bounded(double value, double low, double high) {
  return std::min(std::max(value, low), high);
}

// The logarithm of what one sighting says for its skater's being on, a second of it.
double SightingGain(double weight, const std::array<double, 2>& rate, double multiplier_on, double multiplier_off) {
  return std::log(weight * ((rate[0] * multiplier_on) / (rate[1] * multiplier_off)) + (1.0 - weight));
}

// The pieces of a mask: each run of seconds that are set, from its first to one past its last.
std::vector<std::pair<size_t, size_t>> Pieces(const std::vector<bool>& mask) {
  std::vector<std::pair<size_t, size_t>> pieces;
  for (size_t first = 0; first < mask.size();) {
    if (!mask[first]) {
      ++first;
      continue;
    }
    size_t past = first;
    while (past < mask.size() && mask[past])
      ++past;
    pieces.emplace_back(first, past);
    first = past;
  }
  return pieces;
}
void Fill(std::vector<bool>* mask, const std::pair<size_t, size_t>& seconds, bool value) {
  std::fill(
      mask->begin() + static_cast<int64_t>(seconds.first), mask->begin() + static_cast<int64_t>(seconds.second), value);
}

// What decoder P cannot run with.
absl::Status Refused(const std::string& what) {
  return absl::InvalidArgumentError("Decoder P cannot run with " + what);
}

} // namespace

std::vector<bool> PresenceActive(
    const std::vector<SolverSpan>& periods,
    const SolverPresenceSettings& settings,
    int64_t seconds) {
  std::vector<bool> active(static_cast<size_t>(std::max<int64_t>(seconds, 0)), false);
  bool any = false;
  for (const auto& period : periods) {
    const double first = std::max(0.0, std::floor(period.start - settings.period_lead_s));
    const double past = std::min(static_cast<double>(seconds), std::ceil(period.end + settings.period_tail_s));
    if (!(past > first))
      continue;
    std::fill(active.begin() + static_cast<int64_t>(first), active.begin() + static_cast<int64_t>(past), true);
    any = true;
  }
  if (!any)
    std::fill(active.begin(), active.end(), true);
  return active;
}

SolverSightings PresenceSightings(const SolverFront& front, const SolverPresenceSettings& settings) {
  const SolverEvidence& evidence = *front.evidence;
  const size_t looks = evidence.looks();

  // P1. One row for each look and number read on it, by look and then by number; a text of nothing is
  // no number.
  struct Row {
    size_t look;
    int number;
    bool stock;
  };
  std::vector<Row> rows;
  for (size_t look = 0; look < looks; ++look) {
    const size_t first = rows.size();
    for (const auto& reader : front.reads) {
      if (!reader.Counts(look) || reader.text[look].empty())
        continue;
      const int number = reader.text[look].value();
      const bool stock = reader.reader == kSolverStockReader;
      const auto same = std::find_if(rows.begin() + static_cast<int64_t>(first), rows.end(), [number](const Row& row) {
        return row.number == number;
      });
      if (same == rows.end())
        rows.push_back({look, number, stock});
      else
        same->stock = same->stock || stock;
    }
    std::stable_sort(rows.begin() + static_cast<int64_t>(first), rows.end(), [](const Row& a, const Row& b) {
      return a.number < b.number;
    });
  }

  // P2. The rows by tracker id, number and time; equal ones stay as the looks stand.
  std::vector<size_t> order(rows.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    const uint64_t track_a = evidence.look_track[rows[a].look], track_b = evidence.look_track[rows[b].look];
    if (track_a != track_b)
      return track_a < track_b;
    if (rows[a].number != rows[b].number)
      return rows[a].number < rows[b].number;
    return evidence.look_t[rows[a].look] < evidence.look_t[rows[b].look];
  });
  const size_t count = order.size();
  std::vector<uint64_t> track(count);
  std::vector<int> number(count);
  std::vector<double> t(count);
  std::vector<bool> stock(count), contester(count);
  // The colour and the stock reads summed from the first row on: a sighting's are the difference of two
  // of these, as the measured program takes them.
  std::vector<double> colour_before(count + 1, 0.0);
  std::vector<int64_t> stock_before(count + 1, 0);
  for (size_t i = 0; i < count; ++i) {
    const Row& row = rows[order[i]];
    track[i] = evidence.look_track[row.look];
    number[i] = row.number;
    t[i] = evidence.look_t[row.look];
    stock[i] = row.stock;
    contester[i] = IsTwoDigitNumber(row.number) || row.stock;
    colour_before[i + 1] = colour_before[i] + front.z[row.look];
    stock_before[i + 1] = stock_before[i] + (row.stock ? 1 : 0);
  }

  SolverSightings sightings;
  // The first row of each sighting; and one past the last row of all.
  std::vector<size_t> starts;
  for (size_t i = 0; i < count; ++i)
    if (i == 0 || track[i] != track[i - 1] || number[i] != number[i - 1] || t[i] - t[i - 1] > settings.chain_gap_s)
      starts.push_back(i);
  starts.push_back(count);
  const double cap = settings.colour_sighting_cap;
  for (size_t s = 0; s + 1 < starts.size(); ++s) {
    const size_t first = starts[s], past = starts[s + 1];
    sightings.track.push_back(track[first]);
    sightings.number.push_back(number[first]);
    sightings.t0.push_back(t[first]);
    sightings.t1.push_back(t[past - 1]);
    sightings.reads.push_back(static_cast<int64_t>(past - first));
    sightings.stock.push_back(stock_before[past] - stock_before[first]);
    sightings.colour.push_back(Bounded(colour_before[past] - colour_before[first], -cap, cap));
  }

  // The contest: among the rows of a sighting's id that can contest and lie around it, the most that
  // any one other number has.
  sightings.contest.assign(sightings.size(), 0);
  const double margin = settings.contest_margin_s;
  std::array<int64_t, 100> counted{};
  for (size_t s = 0; s < sightings.size();) {
    // The sightings of one id, and its rows.
    size_t past = s;
    while (past < sightings.size() && sightings.track[past] == sightings.track[s])
      ++past;
    const size_t first_row = starts[s], past_row = starts[past];
    for (size_t mine = s; mine < past; ++mine) {
      const double from = sightings.t0[mine] - margin, to = sightings.t1[mine] + margin;
      counted.fill(0);
      int64_t most = 0;
      for (size_t row = first_row; row < past_row; ++row)
        if (contester[row] && number[row] != sightings.number[mine] && t[row] >= from && t[row] <= to)
          most = std::max(most, ++counted[static_cast<size_t>(number[row])]);
      sightings.contest[mine] = most;
    }
    s = past;
  }
  return sightings;
}

size_t SolverSightingMark(int64_t reads, int64_t stock) {
  // 1,0  1,1  2,0  2,1  2,2  3,0  3,1  3,2
  constexpr size_t kFirst[3] = {0, 2, 5};
  const int64_t many = std::min<int64_t>(reads, 3);
  return kFirst[many - 1] + static_cast<size_t>(std::min<int64_t>(stock, std::min<int64_t>(2, many)));
}

size_t SolverNumberClass(int number) {
  if (IsTwoDigitNumber(number))
    return 0;
  return number == 10 ? 1 : 2;
}

SolverSkaterSightings SkaterSightings(
    const SolverFront& front,
    const SolverSightings& sightings,
    const SolverSkater& skater,
    int64_t seconds) {
  // P3. A number both teams list cannot be placed without colour.
  bool listed[2] = {false, false};
  for (const auto& identity : front.identities)
    if (identity.number == skater.number)
      listed[static_cast<size_t>(identity.team)] = true;
  const bool shared = listed[0] && listed[1];
  const double sign = skater.team == SolverTeam::kA ? 1.0 : -1.0;
  const double last_second = static_cast<double>(seconds - 1);

  SolverSkaterSightings own;
  own.covered.assign(static_cast<size_t>(seconds), false);
  for (size_t s = 0; s < sightings.size(); ++s) {
    if (!sightings.Usable(s) || sightings.number[s] != skater.number)
      continue;
    double weight = shared ? 0.5 : 1.0;
    if (front.fitted())
      weight = 1.0 / (1.0 + std::exp(-sign * sightings.colour[s]));
    const auto first = static_cast<int64_t>(Bounded(std::floor(sightings.t0[s]), 0.0, last_second));
    const auto last = static_cast<int64_t>(Bounded(std::floor(sightings.t1[s]), 0.0, last_second));
    own.sighting.push_back(s);
    own.weight.push_back(weight);
    own.mark.push_back(SolverSightingMark(sightings.reads[s], sightings.stock[s]));
    own.first.push_back(first);
    own.last.push_back(last);
    if (weight > 0.5)
      std::fill(own.covered.begin() + first, own.covered.begin() + last + 1, true);
  }
  return own;
}

std::vector<double> SkaterLogOdds(
    const SolverSkaterSightings& own,
    const SolverSightingRates& rates,
    double multiplier_on,
    double multiplier_off,
    const std::vector<bool>& active) {
  // What a second without a sighting says: the sightings expected of him on the ice, less those off it.
  double on = 0.0, off = 0.0;
  for (const auto& rate : rates) {
    on += rate[0] * multiplier_on;
    off += rate[1] * multiplier_off;
  }
  const double absent = -(on - off);
  std::vector<double> log_odds(own.covered.size());
  for (size_t second = 0; second < log_odds.size(); ++second)
    log_odds[second] = own.covered[second] ? 0.0 : absent;
  for (size_t k = 0; k < own.size(); ++k) {
    const double gain = SightingGain(own.weight[k], rates[own.mark[k]], multiplier_on, multiplier_off) /
        static_cast<double>(own.last[k] - own.first[k] + 1);
    for (int64_t second = own.first[k]; second <= own.last[k]; ++second)
      log_odds[static_cast<size_t>(second)] += gain;
  }
  // Outside the periods nothing is expected.
  for (size_t second = 0; second < log_odds.size(); ++second)
    if (!active[second])
      log_odds[second] = std::max(log_odds[second], 0.0);
  return log_odds;
}

std::array<double, 2> SkaterMultipliers(
    const SolverSkaterSightings& own,
    const SolverSightingRates& rates,
    const double* posterior,
    const std::vector<bool>& play,
    const SolverPresenceSettings& settings) {
  const size_t seconds = play.size();
  // How probably he is on, summed from the first second on: a sighting's share is the difference of two
  // of these over its seconds, as the measured program takes it.
  std::vector<double> before(seconds + 1, 0.0);
  for (size_t second = 0; second < seconds; ++second)
    before[second + 1] = before[second] + posterior[second];
  // His sightings that begin in play, by how probably he was on during each, and off.
  double seen_on = 0.0, seen_off = 0.0;
  for (size_t k = 0; k < own.size(); ++k) {
    if (!play[static_cast<size_t>(own.first[k])])
      continue;
    const double on = (before[static_cast<size_t>(own.last[k]) + 1] - before[static_cast<size_t>(own.first[k])]) /
        static_cast<double>(own.last[k] - own.first[k] + 1);
    seen_on += own.weight[k] * on;
    seen_off += own.weight[k] * (1.0 - on);
  }
  // The play seconds in which a sighting could still come, by how probably he was on, and off.
  double open_on = 0.0, open = 0.0;
  for (size_t second = 0; second < seconds; ++second)
    if (play[second] && !own.covered[second]) {
      open_on += posterior[second];
      open += 1.0;
    }
  const double open_off = open - open_on;
  double rate_on = 0.0, rate_off = 0.0;
  for (const auto& rate : rates) {
    rate_on += rate[0];
    rate_off += rate[1];
  }
  const double prior = settings.player_prior_sightings;
  const auto& bounds = settings.player_multiplier_bounds;
  return {
      Bounded((seen_on + prior) / (rate_on * open_on + prior), bounds.low, bounds.high),
      Bounded((seen_off + prior) / (rate_off * open_off + prior), bounds.low, bounds.high)};
}

void PresencePosteriors(
    const SolverPresenceChain& chain,
    const double* log_odds,
    const double* on,
    const double* off,
    int64_t seconds,
    double* posterior,
    double* changes) {
  // P4. The phases of a rest stand first, then those of a stay.
  const auto rest = static_cast<size_t>(chain.rest_phases), stay = static_cast<size_t>(chain.shift_phases);
  const size_t states = rest + stay;
  const size_t rest_last = rest - 1, stay_first = rest, stay_last = states - 1;
  const size_t count = static_cast<size_t>(seconds);
  // What a phase does at a second's change where the skater does not change: it stays, or it passes into
  // the next one. The last phase of a rest and of a stay stays here; the change that leaves it is taken
  // out of it apart.
  std::vector<double> stays(states, 1.0), passes(states, 0.0);
  for (size_t i = 0; i < states; ++i)
    if (i != rest_last && i != stay_last) {
      passes[i] = i < rest ? chain.rest_advance : chain.shift_advance;
      stays[i] = 1.0 - passes[i];
    }

  // What each second weighs for the phases of a stay.
  std::vector<double> weight(count);
  for (size_t t = 0; t < count; ++t)
    weight[t] = std::exp(Bounded(log_odds[t], -kMostLogOdds, kMostLogOdds));

  // Forward: the phases' probabilities given the seconds so far, each second brought to a sum of 1.
  std::vector<double> forward(count * states), scale(count);
  std::vector<double> now(states, 0.0), next(states);
  for (size_t i = 0; i < rest; ++i)
    now[i] = (1.0 - chain.on_share) / static_cast<double>(rest);
  now[stay_first] = chain.on_share;
  for (size_t t = 0; t < count; ++t) {
    if (t > 0) {
      const double comes = now[rest_last] * on[t], goes = now[stay_last] * off[t];
      for (size_t i = 0; i < states; ++i)
        next[i] = now[i] * stays[i];
      for (size_t i = 0; i + 1 < states; ++i)
        next[i + 1] += now[i] * passes[i];
      next[rest_last] -= comes;
      next[stay_first] += comes;
      next[stay_last] -= goes;
      next[0] += goes;
      now.swap(next);
    }
    double sum = 0.0;
    for (size_t i = 0; i < states; ++i) {
      if (i >= stay_first)
        now[i] *= weight[t];
      sum += now[i];
    }
    scale[t] = sum;
    for (size_t i = 0; i < states; ++i) {
      now[i] /= sum;
      forward[t * states + i] = now[i];
    }
  }

  // Backward: what the seconds after each one say of its phases.
  std::vector<double> after(states, 1.0), weighed(states);
  for (size_t t = count; t-- > 0;) {
    const double* at = forward.data() + t * states;
    double all = 0.0, staying = 0.0;
    for (size_t i = 0; i < states; ++i) {
      const double joint = at[i] * after[i];
      all += joint;
      if (i >= stay_first)
        staying += joint;
    }
    posterior[t] = staying / all;
    if (t == 0) {
      changes[t] = 0.0;
      break;
    }
    const double* before = forward.data() + (t - 1) * states;
    const double whole = scale[t] * all;
    const double comes = before[rest_last] * on[t] * weight[t] * after[stay_first] / whole;
    const double goes = before[stay_last] * off[t] * after[0] / whole;
    changes[t] = comes + goes;
    for (size_t i = 0; i < states; ++i)
      weighed[i] = i >= stay_first ? after[i] * weight[t] : after[i];
    for (size_t i = 0; i < states; ++i)
      after[i] = stays[i] * weighed[i];
    for (size_t i = 0; i + 1 < states; ++i)
      after[i] += passes[i] * weighed[i + 1];
    after[rest_last] += on[t] * (weighed[stay_first] - weighed[rest_last]);
    after[stay_last] += off[t] * (weighed[0] - weighed[stay_last]);
    double sum = 0.0;
    for (size_t i = 0; i < states; ++i)
      sum += after[i];
    for (size_t i = 0; i < states; ++i)
      after[i] /= sum;
  }
}

void MovePresencePrice(
    const double* count,
    const std::vector<bool>& play,
    double step,
    const SolverPresenceSettings& settings,
    double* price) {
  // P5.
  for (size_t second = 0; second < play.size(); ++second)
    price[second] = play[second]
        ? Bounded(
              price[second] + step * (count[second] - static_cast<double>(settings.skaters_on)),
              settings.price_bounds.low,
              settings.price_bounds.high)
        : 0.0;
}

std::vector<double> PresenceSync(
    const double* others,
    const std::vector<bool>& play,
    const std::vector<bool>& active,
    const SolverPresenceSettings& settings) {
  // P6.
  const auto seconds = static_cast<int64_t>(play.size());
  const int64_t reach = settings.sync_window_s;
  std::vector<double> sync(play.size());
  for (int64_t second = 0; second < seconds; ++second) {
    double near = 0.0;
    for (int64_t other = std::max<int64_t>(second - reach, 0); other <= std::min(second + reach, seconds - 1); ++other)
      near += others[other];
    sync[static_cast<size_t>(second)] = 1.0 + settings.sync_beta * near;
  }
  // Its mean is 1 over the periods' seconds of play, and over their other seconds.
  for (const bool in_play : {true, false}) {
    double sum = 0.0, count = 0.0;
    for (size_t second = 0; second < sync.size(); ++second)
      if (active[second] && play[second] == in_play) {
        sum += sync[second];
        count += 1.0;
      }
    if (count == 0)
      continue;
    const double mean = sum / count;
    for (size_t second = 0; second < sync.size(); ++second)
      if (active[second] && play[second] == in_play)
        sync[second] /= mean;
  }
  for (size_t second = 0; second < sync.size(); ++second)
    if (!active[second])
      sync[second] = 1.0;
  return sync;
}

bool IsMateSource(
    const SolverSkater& skater,
    const SolverSkaterSightings& own,
    const SolverPresenceSettings& settings) {
  double repeated = 0.0;
  for (size_t k = 0; k < own.size(); ++k)
    if (own.mark[k] >= SolverSightingMark(kRepeatedReads, 0))
      repeated += own.weight[k];
  return IsTwoDigitNumber(skater.number) && repeated >= settings.mate_source_min_sightings;
}

SolverMateSays MateSays(
    const double* receiver,
    const double* source,
    const std::vector<size_t>& play_seconds,
    const SolverPresenceSettings& settings) {
  // P8. Over the play seconds: both on; the receiver on; the source on.
  double both = 0.0, receiver_on = 0.0, source_on = 0.0;
  for (const size_t second : play_seconds) {
    both += receiver[second] * source[second];
    receiver_on += receiver[second];
    source_on += source[second];
  }
  const double seconds = static_cast<double>(play_seconds.size());
  const double share = source_on / seconds;
  const double smoothing = settings.mate_smoothing_s;
  const double most = 1.0 - kLeastMateShare;
  const double while_on = Bounded((both + smoothing * share) / (receiver_on + smoothing), kLeastMateShare, most);
  const double while_off =
      Bounded(((source_on - both) + smoothing * share) / ((seconds - receiver_on) + smoothing), kLeastMateShare, most);
  SolverMateSays says;
  says.on = Bounded(std::log(while_on) - std::log(while_off), -settings.mate_clip, settings.mate_clip);
  says.off = Bounded(std::log(1.0 - while_on) - std::log(1.0 - while_off), -settings.mate_clip, settings.mate_clip);
  return says;
}

SolverPresenceChain PresenceChainOf(size_t skaters, const SolverPresenceSettings& settings) {
  const double on_ice = static_cast<double>(settings.skaters_on);
  SolverPresenceChain chain;
  chain.rest_phases = settings.rest_phases;
  chain.shift_phases = settings.shift_phases;
  chain.on_share = Bounded(on_ice / std::max(static_cast<double>(skaters), on_ice + 1.0), kLeastOnShare, kMostOnShare);
  const double mean_rest = settings.shift_mean_s * (1.0 - chain.on_share) / chain.on_share;
  chain.shift_advance = static_cast<double>(settings.shift_phases) / settings.shift_mean_s;
  chain.rest_advance = static_cast<double>(settings.rest_phases) / mean_rest;
  return chain;
}

SolverChangeShares PresenceChangeShares(
    const std::vector<bool>& play,
    const std::vector<bool>& active,
    const SolverPresenceSettings& settings) {
  // The share of the periods' seconds that are not play.
  double stopped = 0.0, in_periods = 0.0;
  for (size_t second = 0; second < play.size(); ++second)
    if (active[second]) {
      in_periods += 1.0;
      if (!play[second])
        stopped += 1.0;
    }
  const double stopped_share = stopped / std::max(1.0, in_periods);
  SolverChangeShares shares;
  shares.play = (1.0 - settings.boundary_at_stoppage) / std::max(1.0 - stopped_share, kSmallestShare);
  shares.stoppage = settings.boundary_at_stoppage / std::max(stopped_share, kSmallestShare);
  return shares;
}

std::vector<double> PresenceStretchShares(const std::vector<bool>& play, const SolverPresenceSettings& settings) {
  std::vector<double> shares(play.size(), 0.0);
  for (const auto& stretch : Pieces(play))
    std::fill(
        shares.begin() + static_cast<int64_t>(stretch.first),
        shares.begin() + static_cast<int64_t>(stretch.second),
        1.0 / std::max(static_cast<double>(stretch.second - stretch.first), settings.price_min_stretch_s));
  return shares;
}

absl::StatusOr<SolverPresence> SolvePresence(
    const SolverFront& front,
    const std::vector<SolverSkater>& skaters,
    const SolverPresenceSettings& settings,
    const SolverModel::Presence& model,
    const SolverCancelled& cancelled) {
  // What the decoder cannot run with, whatever the game.
  for (size_t c = 0; c < kSolverNumberClasses; ++c)
    for (size_t m = 0; m < kSolverMarks; ++m)
      if (!(model.rate_init[c][m][0] > 0 && model.rate_init[c][m][1] > 0))
        return Refused(absl::StrCat(
            "the model's presence.rate_init.",
            SolverNumberClassNames()[c],
            ".",
            SolverMarkNames()[m],
            ": a rate has to be above 0"));
  if (settings.rest_phases < 1 || settings.shift_phases < 1)
    return Refused(absl::StrCat(
        "shifts.solver.presence.rest_phases ",
        settings.rest_phases,
        " and shift_phases ",
        settings.shift_phases,
        ": a rest and a stay have a phase each at least"));
  // A phase passes into the next once a second at most.
  if (!(static_cast<double>(settings.shift_phases) <= settings.shift_mean_s))
    return Refused(absl::StrCat(
        "shifts.solver.presence.shift_phases ",
        settings.shift_phases,
        " and shift_mean_s ",
        settings.shift_mean_s,
        ": a stay has a second for each of its phases at least"));

  const SolverEvidence& evidence = *front.evidence;
  SolverPresence presence;
  presence.seconds = SolverSeconds(evidence.instant_t);
  presence.ran = !skaters.empty() && evidence.instants() > 0;
  if (!presence.ran)
    return presence;
  const auto seconds = static_cast<size_t>(presence.seconds);
  const size_t players = skaters.size();
  presence.play = PlaySeconds(evidence.play, presence.seconds);
  presence.active = PresenceActive(evidence.periods, settings, presence.seconds);
  const std::vector<bool>& play = presence.play;
  const std::vector<bool>& active = presence.active;
  std::vector<size_t> play_seconds;
  for (size_t second = 0; second < seconds; ++second)
    if (play[second])
      play_seconds.push_back(second);

  // Each team's chain.
  std::array<size_t, 2> team_size = {0, 0};
  std::vector<size_t> team(players);
  for (size_t p = 0; p < players; ++p) {
    team[p] = static_cast<size_t>(skaters[p].team);
    ++team_size[team[p]];
  }
  std::array<SolverPresenceChain, 2> chain;
  for (const size_t side : {size_t{0}, size_t{1}}) {
    chain[side] = PresenceChainOf(team_size[side], settings);
    if (team_size[side] > 0 && !(chain[side].rest_advance <= 1.0))
      return Refused(absl::StrCat(
          "shifts.solver.presence.rest_phases ",
          settings.rest_phases,
          " for team ",
          std::string(1, SolverTeamName(side == 0 ? SolverTeam::kA : SolverTeam::kB)),
          "'s ",
          team_size[side],
          " skaters: a rest of ",
          static_cast<double>(settings.rest_phases) / chain[side].rest_advance,
          " seconds has a second for each of its phases at least"));
  }

  // P1 to P3. Each skater's sightings.
  const SolverSightings sightings = PresenceSightings(front, settings);
  std::vector<SolverSkaterSightings> own;
  std::vector<const SolverSightingRates*> rates;
  std::vector<bool> source(players);
  for (size_t p = 0; p < players; ++p) {
    own.push_back(SkaterSightings(front, sightings, skaters[p], presence.seconds));
    rates.push_back(&model.rate_init[SolverNumberClass(skaters[p].number)]);
    source[p] = IsMateSource(skaters[p], own[p], settings);
  }
  presence.multipliers.assign(players, {1.0, 1.0});

  const SolverChangeShares change = PresenceChangeShares(play, active, settings);
  // What a second pays of its play stretch's price, and of what the team-mates tell.
  const std::vector<double> stretch_share = PresenceStretchShares(play, settings);

  // Per skater and second: what his sightings say, what his team-mates tell, how much more probably he
  // changes, and his posteriors. Per team and second: the price of its play stretch.
  std::vector<std::vector<double>> log_odds(players);
  std::vector<double> mates(players * seconds, 0.0), sync(players * seconds, 1.0), changes(players * seconds, 0.0);
  presence.posterior.assign(players * seconds, 0.0);
  std::vector<double>& posterior = presence.posterior;
  std::array<std::vector<double>, 2> price = {std::vector<double>(seconds, 0.0), std::vector<double>(seconds, 0.0)};
  // For each receiver, his team's sources and what each tells of him: nothing before the rounds in which
  // team-mates count.
  struct Told {
    size_t source;
    SolverMateSays says;
  };
  std::vector<std::vector<Told>> told(players);
  std::vector<double> weight(seconds), comes(seconds), goes(seconds), total(seconds), others(seconds);

  // P7. Two rounds, and the rounds in which team-mates count.
  const int64_t rounds = 2 + (settings.mate_weight > 0 ? settings.mate_rounds : 0);
  int64_t passes = 0;
  for (int64_t round = 0; round < rounds; ++round) {
    // P8. What the team-mates tell, from the round before; it stays as it is inside a round. A player is
    // no witness of himself, and without play there is nothing to tell from.
    if (round > 1 && !play_seconds.empty())
      for (size_t p = 0; p < players; ++p) {
        told[p].clear();
        for (size_t q = 0; q < players; ++q)
          if (q != p && team[q] == team[p] && source[q])
            told[p].push_back(
                {q, MateSays(posterior.data() + p * seconds, posterior.data() + q * seconds, play_seconds, settings)});
      }
    for (size_t p = 0; p < players; ++p)
      log_odds[p] = SkaterLogOdds(own[p], *rates[p], presence.multipliers[p][0], presence.multipliers[p][1], active);
    for (int64_t pass = 0; pass < settings.price_iterations; ++pass) {
      if (Stopped(cancelled))
        return SolverStopped();
      // P4. Every skater's chain, under the price, the mates and the sync of the pass before.
      for (size_t p = 0; p < players; ++p) {
        const SolverPresenceChain& of = chain[team[p]];
        const double* row_mates = mates.data() + p * seconds;
        const double* row_sync = sync.data() + p * seconds;
        const std::vector<double>& cost = price[team[p]];
        for (size_t second = 0; second < seconds; ++second) {
          weight[second] = log_odds[p][second] - cost[second] * stretch_share[second] + row_mates[second];
          const double share = play[second] ? change.play : change.stoppage;
          comes[second] = std::min(settings.switch_cap, of.rest_advance * share * row_sync[second]);
          goes[second] = std::min(settings.switch_cap, of.shift_advance * share * row_sync[second]);
        }
        PresencePosteriors(
            of,
            weight.data(),
            comes.data(),
            goes.data(),
            presence.seconds,
            posterior.data() + p * seconds,
            changes.data() + p * seconds);
      }
      // P8. What the team-mates tell now, a second of play paying its share of its stretch.
      for (size_t p = 0; p < players; ++p) {
        double* row = mates.data() + p * seconds;
        for (const size_t second : play_seconds) {
          double on = 0.0, off = 0.0;
          for (const auto& mate : told[p]) {
            const double there = posterior[mate.source * seconds + second];
            on += mate.says.on * there;
            off += mate.says.off * (1.0 - there);
          }
          row[second] = (1.0 - settings.mate_damping) * row[second] +
              settings.mate_damping * (settings.mate_weight * stretch_share[second] * (on + off));
        }
      }
      // P5. The price, a team at a time.
      const double step = settings.price_step / (1.0 + static_cast<double>(passes) / settings.price_step_halves_after);
      for (const size_t side : {size_t{0}, size_t{1}}) {
        std::fill(total.begin(), total.end(), 0.0);
        for (size_t p = 0; p < players; ++p)
          if (team[p] == side)
            for (size_t second = 0; second < seconds; ++second)
              total[second] += posterior[p * seconds + second];
        MovePresencePrice(total.data(), play, step, settings, price[side].data());
      }
      ++passes;
      // P6. The sync: for each skater, from the changes of his team-mates.
      for (const size_t side : {size_t{0}, size_t{1}}) {
        std::fill(total.begin(), total.end(), 0.0);
        for (size_t p = 0; p < players; ++p)
          if (team[p] == side)
            for (size_t second = 0; second < seconds; ++second)
              total[second] += changes[p * seconds + second];
        for (size_t p = 0; p < players; ++p) {
          if (team[p] != side)
            continue;
          for (size_t second = 0; second < seconds; ++second)
            others[second] = total[second] - changes[p * seconds + second];
          const std::vector<double> now = PresenceSync(others.data(), play, active, settings);
          double* row = sync.data() + p * seconds;
          for (size_t second = 0; second < seconds; ++second)
            row[second] = (1.0 - settings.sync_damping) * row[second] + settings.sync_damping * now[second];
        }
      }
    }
    // The skaters' own multipliers, once, after the first round.
    if (round == 0)
      for (size_t p = 0; p < players; ++p)
        presence.multipliers[p] = SkaterMultipliers(own[p], *rates[p], posterior.data() + p * seconds, play, settings);
  }

  // P9.
  presence.on.assign(players * seconds, false);
  for (size_t p = 0; p < players; ++p)
    for (size_t second = 0; second < seconds; ++second)
      presence.on[p * seconds + second] = posterior[p * seconds + second] >= settings.on_threshold && active[second];
  return presence;
}

std::vector<bool> CleanedMask(const std::vector<bool>& mask, double gap, double shortest) {
  // V2. Each hole is judged on the mask as it is given.
  std::vector<bool> cleaned = mask;
  const auto shown = Pieces(mask);
  for (size_t i = 0; i + 1 < shown.size(); ++i)
    if (static_cast<double>(shown[i + 1].first - shown[i].second) <= gap)
      Fill(&cleaned, {shown[i].second, shown[i + 1].first}, true);
  for (const auto& piece : Pieces(cleaned))
    if (static_cast<double>(piece.second - piece.first) < shortest)
      Fill(&cleaned, piece, false);
  return cleaned;
}

std::vector<bool> PresenceMask(const SolverPresence& presence, size_t skater, double gap, double shortest) {
  const auto seconds = static_cast<int64_t>(presence.seconds);
  const auto first = presence.on.begin() + static_cast<int64_t>(skater) * seconds;
  return CleanedMask(std::vector<bool>(first, first + seconds), gap, shortest);
}

} // namespace hm::shifts
