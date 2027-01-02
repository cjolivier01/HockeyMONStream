#include "hstream/src/libs/shifts/SolverLineup.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <set>
#include <utility>

#include "absl/strings/str_cat.h"

namespace hm::shifts {
namespace {

constexpr size_t kOnIce = SolverLineupLattice::kOnIce;
constexpr size_t kAges = kSolverLineupAges;
// The seconds since a path's last swap on the fly, where it has had none: longer ago than any window.
constexpr double kNever = std::numeric_limits<double>::infinity();
// A play stretch belongs to the period its start lies in, to within this many seconds.
constexpr double kPeriodSlack = 1e-6;
// The least span of time a rate is taken over, in seconds.
constexpr double kShortestSpan = 1e-9;
// The least total of play, in seconds, that two players' time together is held against.
constexpr double kLeastPlay = 1.0;

using Event = SolverLineupTrace::Event;

bool Stopped(const SolverCancelled& cancelled) {
  return cancelled && cancelled();
}

// The number a text spells the way a roster spells it, or -1: one digit, or two of which the first is no 0.
int NumberOf(SolverText text) {
  return text.length() == 1 || text.value() >= 10 ? text.value() : -1;
}

// How probably a look's sweater is team A's, from its log-odds.
double LookWeight(double z) {
  return 1.0 / (1.0 + std::exp(-z));
}

// A player's name is his number as it is spelled, or a placeholder's two characters. How often a player on
// the ice is read as a text, over how often he is read as his own number: 1 for his own; `sub` for a text
// of two characters of which one is his and one is not; `trunc` for another text that his name holds,
// which is one character of his two: a name holds no other text of its own length, and none longer.
double Share(const std::string& own, const std::string& text, double sub, double trunc) {
  if (text == own)
    return 1.0;
  if (own.size() == 2 && text.size() == 2 && ((own[0] == text[0]) != (own[1] == text[1])))
    return sub;
  if (own.find(text) != std::string::npos)
    return trunc;
  return 0.0;
}

// One reader's rates for a team.
struct Channel {
  // By player and text: how often the player is read as the text, over how often as his own number.
  std::vector<double> share;
  // By player: his own number's reads an instant on the ice, and the first guess of that.
  std::vector<double> rate, first;
  // By text: its reads an instant whoever is on.
  std::vector<double> background;
};

struct Team {
  explicit Team(size_t count) : lattice(count), on_share(static_cast<double>(kOnIce) / static_cast<double>(count)) {}

  // Team A's weight of an event is how probably its look is A's; team B's is the rest of 1.
  bool a = true;
  // The players in the lattice's order: the skaters kept, then placeholders up to five.
  std::vector<std::string> players;
  // A player's place among the result's skaters; -1 for a placeholder.
  std::vector<int64_t> skater;
  // A player's text, and a text's player in this team (-1: nobody wears it).
  std::vector<size_t> own;
  std::vector<int> wearer;
  std::vector<Channel> channels;
  SolverLineupLattice lattice;
  // The share of the time a player is on when nothing is known: five of the team.
  double on_share;
  // The set of each step; empty before the first decode.
  std::vector<uint32_t> decoded;
  // By player and player; all 0 before the first.
  std::vector<double> affinity;

  size_t size() const {
    return players.size();
  }
  size_t texts() const {
    return wearer.size();
  }
  double Weight(const Event& event) const {
    return a ? event.weight_a : 1.0 - event.weight_a;
  }
  // A player's reads of a text, an instant on the ice.
  double Rho(size_t channel, size_t player, size_t text) const {
    return channels[channel].rate[player] * channels[channel].share[player * texts() + text];
  }
  // By text: its rate when nothing is known about who is on.
  std::vector<double> Expected(size_t channel) const {
    std::vector<double> expected(texts());
    for (size_t text = 0; text < texts(); ++text) {
      double all = 0.0;
      for (size_t player = 0; player < size(); ++player)
        all += Rho(channel, player, text);
      expected[text] = channels[channel].background[text] + on_share * all;
    }
    return expected;
  }
};

// The age tables as the decodes use them, a value a whole second.
struct Tables {
  // A second of play: the rate at which a player on the ice leaves on the fly and a resting one enters,
  // and what leaving costs.
  std::vector<double> fly_leave, fly_enter, fly_out;
  // A stoppage: the logarithm of the probability that a player on the ice stays on and that a resting one
  // stays off, and what leaving and entering cost more than staying.
  std::vector<double> stay_on, stay_off, stop_out, stop_in;
};

Tables MakeTables(const SolverModel::Lineup& model) {
  Tables tables;
  tables.fly_leave = LineupAgeTable(model.fly_leave_by_age);
  tables.fly_enter = LineupAgeTable(model.fly_enter_by_rest);
  const std::vector<double> leave = LineupAgeTable(model.stop_leave_by_age);
  const std::vector<double> enter = LineupAgeTable(model.stop_enter_by_rest);
  for (size_t age = 0; age < kAges; ++age) {
    tables.fly_out.push_back(-std::log(tables.fly_leave[age]));
    tables.stay_on.push_back(std::log1p(-leave[age]));
    tables.stay_off.push_back(std::log1p(-enter[age]));
    tables.stop_out.push_back(tables.stay_on[age] - std::log(leave[age]));
    tables.stop_in.push_back(tables.stay_off[age] - std::log(enter[age]));
  }
  return tables;
}

// An age in whole seconds: the seconds since a player came on or went off, held inside the tables.
uint16_t AgeOf(double since) {
  return static_cast<uint16_t>(std::min(std::max(since, 0.0), static_cast<double>(kAges - 1)));
}

absl::Status CheckTable(const char* name, const SolverAgeTable& table) {
  const auto refused = [name](const char* why) {
    return absl::InvalidArgumentError(absl::StrCat("Decoder L cannot run with the model's table ", name, ": ", why));
  };
  if (table.empty())
    return refused("it has no knot");
  const auto not_after = [](const auto& knot, const auto& next) { return !(next[0] > knot[0]); };
  if (std::adjacent_find(table.begin(), table.end(), not_after) != table.end())
    return refused("its knots do not ascend");
  for (const auto& knot : table)
    if (!(knot[1] > 0 && knot[1] < 1))
      return refused("it holds a value that is no probability between 0 and 1");
  return absl::OkStatus();
}

// What the decoder divides by, takes the logarithm of, or sizes its sets with.
absl::Status Check(const SolverLineupSettings& settings, const SolverModel::Lineup& model) {
  const auto refused = [](const char* key, const char* what) {
    return absl::InvalidArgumentError(absl::StrCat("Decoder L cannot run with ", key, " ", what));
  };
  for (const auto& [key, value] :
       {std::pair{"fly_enter_ref", settings.fly_enter_ref},
        std::pair{"line_smooth_s", settings.line_smooth_s},
        std::pair{"bg_floor", settings.bg_floor},
        std::pair{"rate_prior_instants", settings.rate_prior_instants},
        std::pair{"silence_shape", settings.silence_shape}})
    if (!(value > 0))
      return refused(key, "at 0 or below");
  if (settings.max_skaters < static_cast<int64_t>(kOnIce) ||
      settings.max_skaters > static_cast<int64_t>(SolverLineupLattice::kMostPlayers))
    return refused("max_skaters", "outside 5 to 25");
  for (const auto& [name, table] :
       {std::pair{"stop_leave_by_age", &model.stop_leave_by_age},
        std::pair{"stop_enter_by_rest", &model.stop_enter_by_rest},
        std::pair{"fly_leave_by_age", &model.fly_leave_by_age},
        std::pair{"fly_enter_by_rest", &model.fly_enter_by_rest}})
    if (const auto status = CheckTable(name, *table); !status.ok())
      return status;
  return absl::OkStatus();
}

// L3. The first guess of a team's rates, from the counts alone: a fixed share of a number's reads is
// background, the rest its wearer's, who is taken to play five players' share of the time.
void FirstRates(const std::vector<Event>& events, double instants, const SolverLineupSettings& settings, Team* team) {
  for (size_t c = 0; c < team->channels.size(); ++c) {
    Channel& channel = team->channels[c];
    std::vector<double> counts(team->texts(), 0.0);
    for (const Event& event : events)
      if (static_cast<size_t>(event.channel) == c)
        counts[static_cast<size_t>(event.text)] += team->Weight(event);
    channel.background.assign(team->texts(), settings.bg_floor);
    for (size_t player = 0; player < team->size(); ++player) {
      const std::string& name = team->players[player];
      const bool weak = name.size() == 1 || name == "10";
      const double share = weak ? settings.bg_share_weak : settings.bg_share_two_digit;
      const double own = counts[team->own[player]];
      channel.rate[player] = (1.0 - share) * own / (instants * team->on_share);
      channel.background[team->own[player]] = settings.bg_floor + share * own / instants;
    }
    channel.first = channel.rate;
  }
}

// L6. One decode of one team with the channels `use`: the best sequence of sets, period by period. Every
// set carries, from its best path, the seconds since each player came on or went off, the instants since
// his number was last read or he came on, and the seconds since the path's last swap on the fly. The
// events come step by step: those of step j from first_of_step[j] up to but not including
// first_of_step[j + 1].
absl::Status Decode(
    const std::vector<SolverLineupStep>& steps,
    const std::vector<Event>& events,
    const std::vector<size_t>& first_of_step,
    double instants_a_second,
    const Team& team,
    const Team& other,
    const std::vector<size_t>& use,
    const Tables& tables,
    const SolverLineupSettings& settings,
    const SolverCancelled& cancelled,
    std::vector<uint32_t>* decoded,
    SolverLineupTrace::Round* traced) {
  const SolverLineupLattice& lattice = team.lattice;
  const size_t n = team.size(), sets = lattice.sets(), texts = team.texts(), count = steps.size();
  std::vector<bool> used(team.channels.size(), false);
  for (const size_t c : use)
    used[c] = true;

  // 1. What silence costs a player, and each text's rate from each set.
  std::vector<double> mu(n, 0.0);
  std::vector<std::vector<double>> from_set(team.channels.size());
  std::vector<double> row(std::max(texts, n));
  for (const size_t c : use) {
    const std::vector<double>& background = team.channels[c].background;
    for (size_t player = 0; player < n; ++player) {
      for (size_t text = 0; text < texts; ++text)
        row[text] = team.Rho(c, player, text);
      const double read = LineupSum(row.data(), texts);
      for (size_t text = 0; text < texts; ++text)
        row[text] = background[text] * std::log1p(row[text] / background[text]);
      mu[player] += std::max(settings.silence_weight * read, LineupSum(row.data(), texts));
    }
    from_set[c].assign(sets * texts, 0.0);
    for (size_t set = 0; set < sets; ++set)
      for (const uint8_t player : lattice.Members(set))
        for (size_t text = 0; text < texts; ++text)
          from_set[c][set * texts + text] += team.Rho(c, player, text);
  }
  std::vector<double> silence_ratio(n);
  for (size_t player = 0; player < n; ++player)
    silence_ratio[player] = mu[player] / settings.silence_shape;

  // 2. The players heard at each step: their own number read in their team's colour. A bit a player, after
  // the first, which stands for the texts nobody of the team wears.
  std::vector<uint32_t> heard(count);
  // 3. What each event says whoever of this team is on: its own background, and the other team's rate of
  // the text, from the other team's decoded set where it has one.
  std::vector<double> weight(events.size()), constant(events.size());
  std::vector<std::vector<double>> expected(team.channels.size());
  for (const size_t c : use)
    expected[c] = other.Expected(c);
  for (size_t e = 0; e < events.size(); ++e) {
    const Event& event = events[e];
    const size_t c = static_cast<size_t>(event.channel), text = static_cast<size_t>(event.text);
    if (!used[c])
      continue;
    weight[e] = team.Weight(event);
    if (weight[e] > 0.5)
      heard[static_cast<size_t>(event.step)] |= 1u << (team.wearer[text] + 1);
    double theirs = 0.0;
    if (other.decoded.empty()) {
      theirs = expected[c][text];
    } else {
      for (const uint8_t player : other.lattice.Members(other.decoded[static_cast<size_t>(event.step)]))
        theirs += other.Rho(c, player, text);
      theirs = other.channels[c].background[text] + theirs;
    }
    constant[e] = weight[e] * team.channels[c].background[text] + (1.0 - weight[e]) * theirs;
  }

  // 4. The line prior: the affinities of a set's pairs, a second of play. Nothing before the first
  // affinities, which are all 0.
  std::vector<double> coherence;
  const double pair_weight = settings.line_weight * 0.5;
  for (size_t set = 0; set < sets; ++set) {
    double total = 0.0;
    for (const uint8_t p : lattice.Members(set))
      for (const uint8_t q : lattice.Members(set))
        total += team.affinity[p * n + q];
    coherence.push_back(pair_weight * total);
  }

  // 5. What entering on the fly costs, by rest; and from how many instants on a read is not recent.
  std::vector<double> fly_in;
  const double resting = static_cast<double>(std::max<size_t>(n - kOnIce, 1)) * settings.fly_enter_ref;
  for (const double rate : tables.fly_enter)
    fly_in.push_back(-std::log(rate / resting));
  const double recent[] = {
      settings.fly_exit_recent_s[0] * instants_a_second, settings.fly_exit_recent_s[1] * instants_a_second};

  // 6. The walk, a period at a time. A period begins with every set level, nobody read yet and no swap on
  // the fly behind any path.
  decoded->resize(count);
  std::vector<double> said;
  // Each step's row among those its period keeps of where every set came from; none for a step that no
  // change stands before.
  std::vector<int64_t> back_row(count, -1);
  for (size_t begin = 0; begin < count;) {
    // The period runs up to the next step that is a period's first.
    const auto next = std::find_if(
        steps.begin() + static_cast<int64_t>(begin) + 1, steps.end(), [](const auto& step) { return step.first; });
    const size_t end = static_cast<size_t>(next - steps.begin());
    std::vector<double> value(sets), since(sets * n), moved_since(sets * n), last_fly(sets, kNever);
    // The instants a player has gone unread are those up to now, less those up to his last read: whole
    // numbers, so nothing is lost by keeping the second.
    std::vector<int32_t> read_at(sets * n), moved_read_at(sets * n);
    int32_t now = 0;
    std::vector<uint16_t> age(sets * n);
    std::vector<uint32_t> source(sets), composed(sets), carried(sets);
    // Where each set came from: a row for each of the period's steps that a change stands before.
    std::vector<uint16_t> back;
    // A sum over all players of a set: one table's value for its members, another's for the others.
    const auto by_age = [&](size_t set, const std::vector<double>& member, const std::vector<double>& rest) {
      for (size_t player = 0; player < n; ++player)
        row[player] = (lattice.Has(set, player) ? member : rest)[age[set * n + player]];
      return LineupSum(row.data(), n);
    };

    for (size_t j = begin; j < end; ++j) {
      if (Stopped(cancelled))
        return SolverStopped();
      const SolverLineupStep& step = steps[j];
      const int32_t instants = static_cast<int32_t>(step.i1 - step.i0);
      const double duration = step.t1 - step.t0;
      if (j == begin) {
        // Whoever starts the period is new at its first faceoff; everybody else has rested.
        for (size_t set = 0; set < sets; ++set)
          for (size_t player = 0; player < n; ++player)
            since[set * n + player] = lattice.Has(set, player) ? -step.to_faceoff : settings.rest_at_period_start_s;
      } else {
        const double elapsed = step.t0 - steps[j - 1].t0;
        for (size_t at = 0; at < sets * n; ++at) {
          since[at] += elapsed;
          age[at] = AgeOf(since[at]);
        }
        for (double& seconds : last_fly)
          seconds += elapsed;
        // Nobody changes on the fly during the step: what that says of every player.
        if (step.play)
          for (size_t set = 0; set < sets; ++set)
            value[set] = value[set] - duration * by_age(set, tables.fly_leave, tables.fly_enter);
        // What a player who enters has been on for.
        double entered = 0.0;
        if (step.before == SolverLineupChange::kFly) {
          const auto out = [&](uint32_t set, uint8_t player) {
            const size_t at = set * n + player;
            const double quiet = static_cast<double>(now - read_at[at]);
            const double read_lately = quiet < recent[0] ? settings.fly_exit_recent_cost[0]
                : quiet < recent[1]                      ? settings.fly_exit_recent_cost[1]
                                                         : 0.0;
            const double burst = last_fly[set] < settings.fly_burst_window_s ? settings.fly_burst_bonus : 0.0;
            return (tables.fly_out[age[at]] + read_lately) - burst;
          };
          const auto in = [&](uint32_t set, uint8_t player) { return fly_in[age[set * n + player]]; };
          lattice.Swap(&value, settings.fly_extra_cost - std::log(duration), out, in, &source);
          for (size_t set = 0; set < sets; ++set)
            if (source[set] != set)
              last_fly[set] = 0.0;
        } else if (step.before == SolverLineupChange::kFree) {
          // Nobody changes at the stoppage: what that says of every player. Then up to five swaps in a row,
          // which reach any set. Each is priced by ages in which whoever entered or left in a swap before it
          // is new: age 0, for the one who left and for the one who entered, whose faceoff is still to come.
          for (size_t set = 0; set < sets; ++set)
            value[set] = value[set] + by_age(set, tables.stay_on, tables.stay_off);
          std::vector<double> working = since, moved_working(sets * n);
          std::iota(composed.begin(), composed.end(), uint32_t{0});
          const auto out = [&](uint32_t set, uint8_t player) { return tables.stop_out[age[set * n + player]]; };
          const auto in = [&](uint32_t set, uint8_t player) { return tables.stop_in[age[set * n + player]]; };
          for (size_t swap = 0; swap < kOnIce; ++swap) {
            std::transform(working.begin(), working.end(), age.begin(), AgeOf);
            lattice.Swap(&value, 0.0, out, in, &source);
            // A swap in which no set takes another's place is the last, whatever it did to the scores: a
            // set whose member leaves and enters again is its own source, and may score higher for it.
            bool moved = false;
            for (size_t set = 0; set < sets; ++set)
              moved = moved || source[set] != set;
            if (!moved)
              break;
            for (size_t set = 0; set < sets; ++set) {
              carried[set] = composed[source[set]];
              for (size_t player = 0; player < n; ++player)
                moved_working[set * n + player] = lattice.Has(source[set], player) != lattice.Has(set, player)
                    ? 0.0
                    : working[source[set] * n + player];
            }
            composed.swap(carried);
            working.swap(moved_working);
          }
          source = composed;
          // A player who enters at a stoppage is new at the faceoff.
          entered = -step.to_faceoff;
          std::fill(last_fly.begin(), last_fly.end(), kNever);
        }
        if (step.before != SolverLineupChange::kNone) {
          back_row[j] = static_cast<int64_t>(back.size() / sets);
          for (const uint32_t from : source)
            back.push_back(static_cast<uint16_t>(from));
          // What each set carries comes from its source; a player who came on or went off starts anew.
          for (size_t set = 0; set < sets; ++set)
            for (size_t player = 0; player < n; ++player) {
              const size_t at = set * n + player, from = source[set] * n + player;
              const bool member = lattice.Has(set, player);
              const bool changed = lattice.Has(source[set], player) != member;
              moved_since[at] = changed ? (member ? entered : 0.0) : since[from];
              moved_read_at[at] = changed ? now : read_at[from];
            }
          since.swap(moved_since);
          read_at.swap(moved_read_at);
        }
      }

      // What the step's instants say. Silence: an instant without a read of a player on the ice costs a
      // part of his rate, less the longer he has gone unread.
      for (size_t set = 0; set < sets; ++set) {
        std::fill(row.begin(), row.begin() + static_cast<int64_t>(n), 0.0);
        for (const uint8_t player : lattice.Members(set)) {
          const double quiet = static_cast<double>(now - read_at[set * n + player]);
          row[player] = mu[player] / (1.0 + quiet * silence_ratio[player]);
        }
        value[set] = value[set] - static_cast<double>(instants) * LineupSum(row.data(), n);
      }
      now += instants;
      for (size_t player = 0; player < n; ++player)
        if ((heard[j] >> (player + 1)) & 1u)
          for (size_t set = 0; set < sets; ++set)
            read_at[set * n + player] = now;
      // The line prior.
      if (step.play)
        for (size_t set = 0; set < sets; ++set)
          value[set] = value[set] + duration * coherence[set];
      // The reads, a channel after the other. What a step's reads of a channel say for a set is added one
      // read after the other where the team has more than one set, and as a row is added where the team is
      // one set: the measured program holds them as an array of sets by reads that lies read by read unless
      // it is one row, and its array library adds such an array a read at a time.
      for (const size_t c : use) {
        std::vector<size_t> of;
        for (size_t i = first_of_step[j]; i < first_of_step[j + 1]; ++i)
          if (static_cast<size_t>(events[i].channel) == c)
            of.push_back(i);
        said.resize(of.size());
        for (size_t set = 0; set < sets; ++set) {
          for (size_t i = 0; i < of.size(); ++i) {
            const size_t e = of[i];
            said[i] =
                std::log(constant[e] + weight[e] * from_set[c][set * texts + static_cast<size_t>(events[e].text)]);
          }
          const double reads =
              sets == 1 ? LineupSum(said.data(), said.size()) : std::accumulate(said.begin(), said.end(), 0.0);
          value[set] = value[set] + reads;
        }
      }
    }

    // 7. The period's best final set, the first of equals, and its path back to the period's first step.
    size_t set = FirstMaximum(value.data(), sets);
    if (traced) {
      traced->best.push_back(value[set]);
      traced->total.push_back(std::accumulate(value.begin(), value.end(), 0.0));
    }
    for (size_t j = end; j-- > begin;) {
      (*decoded)[j] = static_cast<uint32_t>(set);
      if (back_row[j] >= 0)
        set = back[static_cast<size_t>(back_row[j]) * sets + set];
    }
    begin = end;
  }
  return absl::OkStatus();
}

// L7. A channel's rates from the decoded sets, by contrast: a number's background is its rate while its
// wearer is decoded off the ice, and the wearer's own rate is what the rate while he is decoded on has
// more than that.
void Reestimate(
    const std::vector<SolverLineupStep>& steps,
    const std::vector<Event>& events,
    double instants,
    size_t c,
    const SolverLineupSettings& settings,
    Team* team) {
  const size_t n = team->size();
  // The instants each player is decoded on.
  std::vector<double> exposure(n, 0.0);
  for (size_t j = 0; j < steps.size(); ++j)
    for (const uint8_t player : team->lattice.Members(team->decoded[j]))
      exposure[player] += static_cast<double>(steps[j].i1 - steps[j].i0);
  Channel& channel = team->channels[c];
  std::vector<double> on(n, 0.0), off(n, 0.0), all(team->texts(), 0.0);
  for (const Event& event : events) {
    if (static_cast<size_t>(event.channel) != c)
      continue;
    const double weight = team->Weight(event);
    all[static_cast<size_t>(event.text)] += weight;
    const int player = team->wearer[static_cast<size_t>(event.text)];
    if (player >= 0)
      (team->lattice.Has(team->decoded[static_cast<size_t>(event.step)], static_cast<size_t>(player))
           ? on
           : off)[static_cast<size_t>(player)] += weight;
  }
  // The texts nobody of the team wears keep their rate over the whole game.
  for (size_t text = 0; text < team->texts(); ++text)
    channel.background[text] = all[text] / instants;
  for (size_t player = 0; player < n; ++player) {
    const double off_rate = off[player] / std::max(instants - exposure[player], 1.0);
    const double beyond = std::max(on[player] - off_rate * exposure[player], 0.0);
    channel.rate[player] = (beyond + settings.rate_prior_instants * channel.first[player]) /
        (exposure[player] + settings.rate_prior_instants);
    channel.background[team->own[player]] = off_rate;
  }
  for (double& rate : channel.background)
    rate = std::max(rate, settings.bg_floor);
}

// A player's stays in a team's decode: for each, its first and its last step. A stay is a run of steps
// that have him in the set, inside one period.
std::vector<std::pair<size_t, size_t>> StaysOf(
    const std::vector<SolverLineupStep>& steps,
    const Team& team,
    size_t player) {
  std::vector<std::pair<size_t, size_t>> stays;
  bool before = false;
  for (size_t j = 0; j < steps.size(); ++j) {
    const bool on = team.lattice.Has(team.decoded[j], player);
    if (on && (steps[j].first || !before))
      stays.emplace_back(j, j);
    if (on)
      stays.back().second = j;
    before = on;
  }
  return stays;
}

// L8. How much more often two players were decoded on the ice together than chance, as a logarithm, over
// play time, counting the stays whose own-number reads are worth `line_min_evidence`.
std::vector<double> Affinity(
    const std::vector<SolverLineupStep>& steps,
    const std::vector<Event>& events,
    const Team& team,
    const Team& other,
    const SolverLineupSettings& settings) {
  const size_t n = team.size(), count = steps.size();
  // What each event says for the wearer of its text being on, summed by step and player.
  std::vector<std::vector<double>> expected;
  for (size_t c = 0; c < team.channels.size(); ++c)
    expected.push_back(other.Expected(c));
  std::vector<double> evidence(count * n, 0.0);
  for (const Event& event : events) {
    const size_t c = static_cast<size_t>(event.channel), text = static_cast<size_t>(event.text);
    const int player = team.wearer[text];
    if (player < 0)
      continue;
    const double weight = team.Weight(event);
    const double rest = weight * team.channels[c].background[text] + (1.0 - weight) * expected[c][text];
    evidence[static_cast<size_t>(event.step) * n + static_cast<size_t>(player)] +=
        std::log1p(weight * team.channels[c].rate[static_cast<size_t>(player)] / rest);
  }
  // The steps of each player's stays that count.
  std::vector<bool> supported(count * n, false);
  for (size_t player = 0; player < n; ++player)
    for (const auto& stay : StaysOf(steps, team, player)) {
      double worth = 0.0;
      for (size_t j = stay.first; j <= stay.second; ++j)
        worth += evidence[j * n + player];
      if (worth >= settings.line_min_evidence)
        for (size_t j = stay.first; j <= stay.second; ++j)
          supported[j * n + player] = true;
    }
  // The play time of each two together, and of all.
  std::vector<double> together(n * n, 0.0), durations;
  for (size_t j = 0; j < count; ++j) {
    if (!steps[j].play)
      continue;
    const double duration = steps[j].t1 - steps[j].t0;
    durations.push_back(duration);
    for (size_t p = 0; p < n; ++p)
      if (supported[j * n + p])
        for (size_t q = 0; q < n; ++q)
          if (supported[j * n + q])
            together[p * n + q] += duration;
  }
  const double play = std::max(LineupSum(durations.data(), durations.size()), kLeastPlay);
  std::vector<double> affinity(n * n, 0.0);
  for (size_t p = 0; p < n; ++p)
    for (size_t q = 0; q < n; ++q) {
      if (p == q)
        continue;
      const double chance = together[p * n + p] * together[q * n + q] / play + settings.line_smooth_s;
      const double more = std::log((together[p * n + q] + settings.line_smooth_s) / chance);
      affinity[p * n + q] = std::min(std::max(more, -settings.line_clip), settings.line_clip);
    }
  return affinity;
}

} // namespace

std::vector<SolverLineupStep> LineupSteps(const SolverEvidence& evidence, const SolverLineupSettings& settings) {
  // L1.
  std::vector<SolverLineupStep> steps;
  const std::vector<double>& t = evidence.instant_t;
  if (t.empty())
    return steps;
  // The instants a second, from the first instant to the last; a game of one instant has one step, of it.
  const double a_second = static_cast<double>(t.size() - 1) / std::max(t.back() - t.front(), kShortestSpan);
  const int64_t in_a_step = std::max<int64_t>(1, static_cast<int64_t>(RoundHalfEven(settings.step_seconds * a_second)));
  // The first instant at or after a time.
  const auto at_or_after = [&t](double time) {
    return static_cast<int64_t>(std::lower_bound(t.begin(), t.end(), time) - t.begin());
  };
  struct Segment {
    bool play;
    double start, end;
  };
  for (const SolverSpan& period : evidence.periods) {
    std::vector<Segment> segments;
    for (const SolverSpan& stretch : evidence.play) {
      if (!(period.start - kPeriodSlack <= stretch.start && stretch.start <= period.end + kPeriodSlack))
        continue;
      if (segments.empty())
        segments.push_back({false, std::max(stretch.start - settings.pre_period_s, 0.0), stretch.start});
      else
        segments.push_back({false, segments.back().end, stretch.start});
      segments.push_back({true, stretch.start, stretch.end});
    }
    bool first = true;
    for (const Segment& segment : segments) {
      const int64_t i0 = at_or_after(segment.start), i1 = at_or_after(segment.end);
      bool changed = false;
      for (int64_t a = i0; a < i1; a += in_a_step) {
        SolverLineupStep step;
        step.play = segment.play;
        step.first = first;
        step.i0 = a;
        step.i1 = std::min(a + in_a_step, i1);
        step.t0 = a == i0 ? segment.start : t[static_cast<size_t>(a)];
        step.t1 = segment.end;
        if (segment.play) {
          if (a != i0)
            step.before = SolverLineupChange::kFly;
        } else {
          step.to_faceoff = segment.end - step.t0;
          if (!changed &&
              (t[static_cast<size_t>(a)] >= segment.start + settings.stop_change_after_s || step.i1 >= i1)) {
            step.before = SolverLineupChange::kFree;
            changed = true;
          }
        }
        // A period's first step starts from nothing: no change stands before it.
        if (first)
          step.before = SolverLineupChange::kNone;
        steps.push_back(step);
        first = false;
      }
    }
  }
  // A step runs to the next step of its segment, which begins before the segment ends; a segment's last
  // runs to the segment's end, where the next segment begins.
  for (size_t j = 0; j + 1 < steps.size(); ++j)
    if (!steps[j + 1].first)
      steps[j].t1 = std::min(steps[j].t1, steps[j + 1].t0);
  return steps;
}

double LineupSum(const double* values, size_t count) {
  // Eight sums side by side.
  constexpr size_t kLanes = 8;
  if (count < kLanes) {
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i)
      sum += values[i];
    return sum;
  }
  if (count <= 128) {
    double part[kLanes];
    std::copy(values, values + kLanes, part);
    size_t i = kLanes;
    for (; i < count - count % kLanes; i += kLanes)
      for (size_t k = 0; k < kLanes; ++k)
        part[k] += values[i + k];
    double sum = ((part[0] + part[1]) + (part[2] + part[3])) + ((part[4] + part[5]) + (part[6] + part[7]));
    for (; i < count; ++i)
      sum += values[i];
    return sum;
  }
  size_t half = count / 2;
  half -= half % kLanes;
  return LineupSum(values, half) + LineupSum(values + half, count - half);
}

std::vector<double> LineupAgeTable(const SolverAgeTable& knots) {
  std::vector<double> table(kAges);
  for (size_t age = 0; age < kAges; ++age) {
    const double seconds = static_cast<double>(age);
    // The knots at or before this age.
    size_t before = 0;
    while (before < knots.size() && knots[before][0] <= seconds)
      ++before;
    if (before == 0) {
      table[age] = knots.front()[1];
    } else if (before == knots.size()) {
      table[age] = knots.back()[1];
    } else {
      const auto& left = knots[before - 1];
      const auto& right = knots[before];
      const double slope = (right[1] - left[1]) / (right[0] - left[0]);
      table[age] = slope * (seconds - left[0]) + left[1];
    }
  }
  return table;
}

SolverLineupLattice::SolverLineupLattice(size_t players) : players_(players) {
  // L5. The sets of `size` players, in the order of their members.
  const auto sets_of = [players](size_t size) {
    std::vector<std::vector<uint8_t>> sets;
    std::vector<uint8_t> set(size);
    std::iota(set.begin(), set.end(), uint8_t{0});
    for (;;) {
      sets.push_back(set);
      // The last member that can still move up, and the members after it right behind it.
      size_t i = size;
      while (i > 0 && set[i - 1] == players - size + (i - 1))
        --i;
      if (i == 0)
        return sets;
      ++set[i - 1];
      for (; i < size; ++i)
        set[i] = static_cast<uint8_t>(set[i - 1] + 1);
    }
  };
  const std::vector<std::vector<uint8_t>> fives = sets_of(kOnIce), fours = sets_of(kOnIce - 1);
  for (const auto& five : fives) {
    std::array<uint8_t, kOnIce> members{};
    uint32_t mask = 0;
    for (size_t j = 0; j < kOnIce; ++j) {
      members[j] = five[j];
      mask |= 1u << five[j];
    }
    members_.push_back(members);
    mask_.push_back(mask);
    for (size_t j = 0; j < kOnIce; ++j) {
      std::vector<uint8_t> four = five;
      four.erase(four.begin() + static_cast<int64_t>(j));
      // The sets of four stand in the order in which sets compare.
      sub_.push_back(static_cast<uint32_t>(std::lower_bound(fours.begin(), fours.end(), four) - fours.begin()));
    }
  }
  super_.resize(fours.size() * supersets());
  extra_.resize(fours.size() * supersets());
  std::vector<size_t> filled(fours.size(), 0);
  for (size_t j = 0; j < kOnIce; ++j)
    for (size_t set = 0; set < fives.size(); ++set) {
      const size_t four = sub_[set * kOnIce + j];
      super_[four * supersets() + filled[four]] = static_cast<uint32_t>(set);
      extra_[four * supersets() + filled[four]] = fives[set][j];
      ++filled[four];
    }
}

absl::StatusOr<SolverLineup> SolveLineup(
    const SolverFront& front,
    const SolverLineupSettings& settings,
    const SolverModel::Lineup& model,
    const SolverCancelled& cancelled,
    SolverLineupTrace* trace) {
  if (const auto status = Check(settings, model); !status.ok())
    return status;
  const SolverEvidence& evidence = *front.evidence;
  const size_t looks = evidence.looks();

  // The skaters, a team each, as the front end lists them.
  SolverLineup lineup;
  std::array<std::vector<int>, 2> numbers;
  std::array<std::vector<int64_t>, 2> place;
  int64_t skaters = 0;
  for (const SolverIdentity& identity : front.identities) {
    if (identity.goalie)
      continue;
    numbers[static_cast<size_t>(identity.team)].push_back(identity.number);
    place[static_cast<size_t>(identity.team)].push_back(skaters++);
  }
  lineup.stays.resize(static_cast<size_t>(skaters));
  lineup.ran = skaters > 0 && evidence.instants() > 0;
  if (!lineup.ran)
    return lineup;

  std::vector<double> weight_a(looks);
  for (size_t look = 0; look < looks; ++look)
    weight_a[look] = LookWeight(front.z[look]);

  // A team with more skaters than the decoder takes keeps those whose number is read at the most instants
  // on looks of its colour, the earlier in the roster of equals.
  for (const size_t t : {size_t{0}, size_t{1}}) {
    const size_t listed = numbers[t].size();
    if (listed <= static_cast<size_t>(settings.max_skaters))
      continue;
    std::vector<int64_t> instants(listed);
    for (size_t i = 0; i < listed; ++i) {
      const SolverText text = SolverText::OfNumber(numbers[t][i]);
      int64_t last = -1;
      for (size_t look = 0; look < looks; ++look) {
        const double weight = t == 0 ? weight_a[look] : 1.0 - weight_a[look];
        if (!(weight > 0.5) || evidence.look_instant[look] == last)
          continue;
        for (const SolverReads& reader : front.reads)
          if (reader.Counts(look) && reader.text[look] == text)
            last = evidence.look_instant[look];
        if (last == evidence.look_instant[look])
          ++instants[i];
      }
    }
    std::vector<size_t> order(listed);
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) { return instants[x] > instants[y]; });
    std::vector<bool> kept(listed, false);
    for (size_t i = 0; i < static_cast<size_t>(settings.max_skaters); ++i)
      kept[order[i]] = true;
    std::vector<int> stay;
    std::vector<int64_t> stay_place;
    for (size_t i = 0; i < listed; ++i) {
      if (kept[i]) {
        stay.push_back(numbers[t][i]);
        stay_place.push_back(place[t][i]);
      } else {
        lineup.left_out[t].push_back(numbers[t][i]);
      }
    }
    numbers[t] = std::move(stay);
    place[t] = std::move(stay_place);
  }

  const std::vector<SolverLineupStep> steps = LineupSteps(evidence, settings);
  if (trace)
    trace->steps = steps;
  if (steps.empty())
    return lineup;
  const size_t count = steps.size();
  std::vector<int64_t> step_of(evidence.instants(), -1);
  double instants = 0.0;
  std::vector<double> durations;
  for (size_t j = 0; j < count; ++j) {
    std::fill(step_of.begin() + steps[j].i0, step_of.begin() + steps[j].i1, static_cast<int64_t>(j));
    instants += static_cast<double>(steps[j].i1 - steps[j].i0);
    durations.push_back(steps[j].t1 - steps[j].t0);
  }
  const double instants_a_second = instants / std::max(LineupSum(durations.data(), count), kShortestSpan);

  // L2. The channels: the readers in use that read anything at all. The vocabulary: the skaters' numbers
  // of both teams, and a placeholder that no read can match for each place a team has too few skaters for.
  std::vector<const SolverReads*> channels;
  for (const SolverReads& reader : front.reads)
    for (size_t look = 0; look < looks; ++look)
      if (reader.Counts(look)) {
        channels.push_back(&reader);
        break;
      }
  std::array<std::vector<std::string>, 2> names;
  // Each text once, the shorter first, and those of one length in their characters' order.
  std::set<std::pair<size_t, std::string>> texts;
  for (const size_t t : {size_t{0}, size_t{1}}) {
    for (const int number : numbers[t])
      names[t].push_back(SolverText::OfNumber(number).str());
    for (size_t i = 0; names[t].size() < kOnIce; ++i)
      names[t].push_back(absl::StrCat("x", i));
    for (const std::string& name : names[t])
      texts.insert({name.size(), name});
  }
  std::vector<std::string> vocabulary;
  for (const auto& text : texts)
    vocabulary.push_back(text.second);
  const auto text_of = [&vocabulary](const std::string& name) {
    return static_cast<size_t>(std::find(vocabulary.begin(), vocabulary.end(), name) - vocabulary.begin());
  };
  std::array<int, 100> text_of_number;
  text_of_number.fill(-1);
  for (const size_t t : {size_t{0}, size_t{1}})
    for (const int number : numbers[t])
      text_of_number[static_cast<size_t>(number)] = static_cast<int>(text_of(SolverText::OfNumber(number).str()));

  // An event: a look inside a step that a channel reads as a skater's number.
  std::vector<Event> events;
  for (size_t look = 0; look < looks; ++look) {
    const int64_t step = step_of[static_cast<size_t>(evidence.look_instant[look])];
    if (step < 0)
      continue;
    for (size_t c = 0; c < channels.size(); ++c) {
      const int number = channels[c]->Counts(look) ? NumberOf(channels[c]->text[look]) : -1;
      if (number < 0 || text_of_number[static_cast<size_t>(number)] < 0)
        continue;
      events.push_back(
          {static_cast<int64_t>(look),
           static_cast<int32_t>(c),
           static_cast<int32_t>(text_of_number[static_cast<size_t>(number)]),
           static_cast<int32_t>(step),
           weight_a[look]});
    }
  }
  // The events step by step for the decodes, each step's in their own order: those of step j are
  // in_steps[first_of_step[j]] up to but not including in_steps[first_of_step[j + 1]]. The looks of a later
  // instant can lie in an earlier step, where one period's steps reach back over another's.
  std::vector<size_t> first_of_step(count + 1);
  for (const Event& event : events)
    ++first_of_step[static_cast<size_t>(event.step) + 1];
  std::partial_sum(first_of_step.begin(), first_of_step.end(), first_of_step.begin());
  std::vector<size_t> filled = first_of_step;
  std::vector<Event> in_steps(events.size());
  for (const Event& event : events)
    in_steps[filled[static_cast<size_t>(event.step)]++] = event;

  std::vector<Team> teams;
  for (const size_t t : {size_t{0}, size_t{1}}) {
    Team team(names[t].size());
    team.a = t == 0;
    team.players = names[t];
    team.skater = place[t];
    team.skater.resize(team.size(), -1);
    team.wearer.assign(vocabulary.size(), -1);
    for (size_t player = 0; player < team.size(); ++player) {
      team.own.push_back(text_of(team.players[player]));
      team.wearer[team.own.back()] = static_cast<int>(player);
    }
    team.affinity.assign(team.size() * team.size(), 0.0);
    for (const SolverReads* reader : channels) {
      Channel channel;
      const double sub = settings.confuse_sub.Of(reader->reader), trunc = settings.confuse_trunc.Of(reader->reader);
      for (const std::string& player : team.players)
        for (const std::string& text : vocabulary)
          channel.share.push_back(Share(player, text, sub, trunc));
      channel.rate.resize(team.size());
      team.channels.push_back(std::move(channel));
    }
    FirstRates(events, instants, settings, &team);
    teams.push_back(std::move(team));
  }
  if (trace) {
    for (const SolverReads* reader : channels)
      trace->channels.push_back(reader->reader);
    trace->vocabulary = vocabulary;
    trace->events = events;
    for (const size_t t : {size_t{0}, size_t{1}}) {
      trace->teams[t].players = teams[t].players;
      for (const Channel& channel : teams[t].channels)
        trace->teams[t].share.push_back(channel.share);
    }
  }

  // L4. Three rounds: the channels a round decodes with, and the channels whose rates it then estimates
  // again from that decode. With two channels a channel's rates are estimated from a decode that did not
  // use it, so that a reader's inventions cannot confirm themselves, and the last round decodes with both.
  // With one, its rates come from its own decodes.
  std::array<std::vector<size_t>, 3> use, update;
  if (channels.size() == 2) {
    const size_t first = channels[1]->reader == kSolverStockReader ? 1 : 0, second = 1 - first;
    use = {{{first}, {second}, {0, 1}}};
    update = {{{second}, {first}, {}}};
  } else if (channels.size() == 1) {
    use = {{{0}, {0}, {0}}};
    update = {{{0}, {0}, {}}};
  }
  const Tables tables = MakeTables(model);
  for (size_t round = 0; round < 3; ++round) {
    // Team A first; each team's decode takes the other's latest one.
    for (const size_t t : {size_t{0}, size_t{1}}) {
      if (trace) {
        SolverLineupTrace::Round& traced = trace->teams[t].rounds[round];
        traced.use = use[round];
        for (const Channel& channel : teams[t].channels) {
          traced.rate.push_back(channel.rate);
          traced.background.push_back(channel.background);
        }
        traced.affinity = teams[t].affinity;
      }
      std::vector<uint32_t> decoded;
      if (const auto status = Decode(
              steps,
              in_steps,
              first_of_step,
              instants_a_second,
              teams[t],
              teams[1 - t],
              use[round],
              tables,
              settings,
              cancelled,
              &decoded,
              trace ? &trace->teams[t].rounds[round] : nullptr);
          !status.ok())
        return status;
      teams[t].decoded = std::move(decoded);
      if (trace)
        trace->teams[t].rounds[round].decoded = teams[t].decoded;
    }
    // The last round's decode is the answer: no channel's rates are estimated from it, and the affinities
    // it leaves, made as after every round, are read by nothing.
    for (const size_t c : update[round])
      for (Team& team : teams)
        Reestimate(steps, events, instants, c, settings, &team);
    for (const size_t t : {size_t{0}, size_t{1}})
      teams[t].affinity = Affinity(steps, events, teams[t], teams[1 - t], settings);
  }

  // L9. A stay runs from its first step's start to its last step's end.
  for (const Team& team : teams)
    for (size_t player = 0; player < team.size(); ++player) {
      if (team.skater[player] < 0)
        continue;
      for (const auto& stay : StaysOf(steps, team, player))
        lineup.stays[static_cast<size_t>(team.skater[player])].push_back({steps[stay.first].t0, steps[stay.second].t1});
    }
  return lineup;
}

} // namespace hm::shifts
