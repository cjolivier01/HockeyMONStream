#include "hstream/src/libs/scoreboard/GameTimeline.h"

#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <stdexcept>
#include <utility>

#include "absl/strings/str_cat.h"
#include "hstream/src/libs/runtime_worker/Json.h"

namespace hm::scoreboard {
namespace {
using runtime_worker::Json;
constexpr int64_t kMs = 1'000'000;
constexpr std::array<const char*, 2> kSides = {"home", "away"};
// The penalty rows of a side that are read: `<side>_penalty_1_clock` and on, while the timeline names them. A
// board has two or three.
constexpr int kPenaltyRows = 8;
// The penalties of a side that are remembered at once, to tell a row that lights from one the board showed.
constexpr size_t kMaximumKnownPenalties = 64;

struct Sample {
  int64_t time_ns;
  int64_t value;
};
using Samples = std::vector<Sample>;

Samples FieldSamples(const Timeline& timeline, const std::string& field) {
  Samples result;
  for (const auto& reading : timeline.readings) {
    const auto found = reading.fields.find(field);
    if (found != reading.fields.end() && found->second)
      result.push_back({reading.time_ns, *found->second});
  }
  return result;
}
// The newest sample at or before `time`, if it is at most `within` old.
std::optional<int64_t> ValueAt(const Samples& samples, int64_t time, int64_t within) {
  auto after = std::upper_bound(
      samples.begin(), samples.end(), time, [](int64_t t, const Sample& sample) { return t < sample.time_ns; });
  if (after == samples.begin())
    return std::nullopt;
  --after;
  if (time - after->time_ns > within)
    return std::nullopt;
  return after->value;
}
// The value a field had around `time`: the newest before it, or else the first after it.
std::optional<int64_t> ValueNear(const Samples& samples, int64_t time) {
  if (samples.empty())
    return std::nullopt;
  auto after = std::upper_bound(
      samples.begin(), samples.end(), time, [](int64_t t, const Sample& sample) { return t < sample.time_ns; });
  return after == samples.begin() ? after->value : std::prev(after)->value;
}

// The period the board showed at `time`: its newest reading no older than `within`, or else its first reading no
// later than `within` after.
std::optional<int64_t> PeriodAt(const Samples& period, int64_t time, int64_t within) {
  if (const auto value = ValueAt(period, time, within))
    return value;
  const auto after = std::upper_bound(
      period.begin(), period.end(), time, [](int64_t t, const Sample& sample) { return t < sample.time_ns; });
  if (after != period.end() && after->time_ns - time <= within)
    return after->value;
  return std::nullopt;
}

// Whether `b` can be a later sight of the clock `a` showed: it stood, or it counted down no faster than time went.
bool Follows(const Sample& a, const Sample& b, const GameEventSettings& settings) {
  const int64_t fell = a.value - b.value;
  return fell >= 0 && fell <= (b.time_ns - a.time_ns) / kMs + settings.clock_slack_ms;
}
// One reading that does not fit both of its neighbours, between two that fit each other, is a reading of something
// the board did not show. Left in, it would end a stretch of play and begin a period.
Samples WithoutStrayReadings(const Samples& clock, const GameEventSettings& settings) {
  Samples result;
  for (size_t i = 0; i < clock.size(); ++i) {
    if (!result.empty() && i + 1 < clock.size()) {
      const Sample& before = result.back();
      const Sample& after = clock[i + 1];
      if (after.time_ns - before.time_ns <= 2 * settings.gap_ns && Follows(before, after, settings) &&
          !(Follows(before, clock[i], settings) && Follows(clock[i], after, settings)))
        continue;
    }
    result.push_back(clock[i]);
  }
  return result;
}

struct Standing {
  size_t first, last; // Samples of the clock.
  // The first sample of the stoppage this run belongs to. A clock that is set to another value while it stands, as
  // when time is put back after a whistle, stands on in the stoppage it was in: the whistle is where that began.
  size_t whistle;
};
// Where the clock showed one value for `standing_ns`. Readings that went unread between two of one value do not end
// a stand: a clock that ran meanwhile would show less.
std::vector<Standing> StandingRuns(const Samples& clock, const GameEventSettings& settings) {
  std::vector<Standing> result;
  for (size_t first = 0; first < clock.size();) {
    size_t last = first;
    while (last + 1 < clock.size() && clock[last + 1].value == clock[first].value)
      ++last;
    if (clock[last].time_ns - clock[first].time_ns >= settings.standing_ns)
      result.push_back({first, last, first});
    first = last + 1;
  }
  return result;
}

// A board shows other countdowns on its game clock in the middle of a period: a timeout's. The clock leaves the
// value it stood at by a jump, counts something else down, and within `timeout_ns` is set back to the value it
// left, or to a little less where play began before the next reading. The game clock stood all the while, and is
// read so: the countdown is no play, its 0:00 ends no period, and an event in it has the game clock that stood.
Samples WithoutCountdowns(Samples clock, const GameEventSettings& settings) {
  size_t resume = 0;
  for (const auto& run : StandingRuns(clock, settings)) {
    size_t left = run.last;
    const int64_t stood = clock[left].value;
    if (left < resume || stood <= 0)
      continue;
    // One stoppage can hold more than one countdown: each ends with the clock back at the value it stood at, and
    // the next can begin at once.
    for (bool again = true; again;) {
      again = false;
      while (left + 1 < clock.size() && clock[left + 1].value == stood)
        ++left;
      if (left + 2 >= clock.size())
        break;
      const Sample& next = clock[left + 1];
      if (next.value <= stood && Follows(clock[left], next, settings))
        break; // It ran on.
      for (size_t back = left + 2;
           back < clock.size() && clock[back].time_ns - clock[left].time_ns <= settings.timeout_ns;
           ++back) {
        const bool jumped =
            clock[back].value > clock[back - 1].value || !Follows(clock[back - 1], clock[back], settings);
        if (!jumped || clock[back].value > stood || stood - clock[back].value > settings.clock_slack_ms)
          continue;
        for (size_t at = left + 1; at < back; ++at)
          clock[at].value = stood;
        resume = left = back;
        again = clock[back].value == stood;
        break;
      }
    }
  }
  return clock;
}

struct Clock {
  Samples samples;
  std::vector<Standing> standing;
  // For each sample but the last, how the clock went on to the next. A clock that shows more than it did was set
  // back, whether the readings in between are there (`kSetBack`) or not (`kSetBackUnread`). One that shows less
  // than the time between two readings accounts for was set forward (`kSetForward`). Between two readings too far
  // apart to say, a clock that shows no more than it did is `kUnread`.
  enum class Step { kSetForward, kStood, kRan, kSetBack, kSetBackUnread, kUnread };
  std::vector<Step> steps;
};
Clock ReadClock(const Timeline& timeline, const GameEventSettings& settings) {
  Clock clock;
  clock.samples = WithoutCountdowns(WithoutStrayReadings(FieldSamples(timeline, "game_clock"), settings), settings);
  clock.standing = StandingRuns(clock.samples, settings);
  std::vector<bool> stands(clock.samples.size(), false);
  for (const auto& run : clock.standing)
    for (size_t i = run.first; i < run.last; ++i)
      stands[i] = true;
  for (size_t i = 0; i + 1 < clock.samples.size(); ++i) {
    const Sample& a = clock.samples[i];
    const Sample& b = clock.samples[i + 1];
    const bool unread = b.time_ns - a.time_ns > settings.gap_ns;
    Clock::Step step = Clock::Step::kSetForward;
    if (b.value > a.value)
      step = unread ? Clock::Step::kSetBackUnread : Clock::Step::kSetBack;
    else if (unread)
      step = Clock::Step::kUnread;
    else if (stands[i])
      step = Clock::Step::kStood;
    else if (Follows(a, b, settings))
      step = Clock::Step::kRan;
    clock.steps.push_back(step);
  }
  // A clock set to another value between two stands, with every reading there, stood through it: one stoppage.
  for (size_t run = 1; run < clock.standing.size(); ++run) {
    bool set = true;
    for (size_t at = clock.standing[run - 1].last; set && at < clock.standing[run].first; ++at)
      set = clock.steps[at] == Clock::Step::kSetBack || clock.steps[at] == Clock::Step::kSetForward;
    if (set)
      clock.standing[run].whistle = clock.standing[run - 1].whistle;
  }
  return clock;
}
// The stop of the clock that a change of the board at `seen` belongs to: the clock stood then, or came to stand
// within `standing_ns` after it, as when one press shows the goal and stops the clock. A stoppage that had begun
// longer than `stop_age_ns` before did not begin for the change.
const Standing* StopAt(const Clock& clock, int64_t seen, const GameEventSettings& settings) {
  // The stands are in order and each lasts `standing_ns` or more, so only two can hold `seen`: the first that ends
  // at or after it, and the one after that, where `seen` is within `standing_ns` before its start.
  auto run =
      std::lower_bound(clock.standing.begin(), clock.standing.end(), seen, [&](const Standing& stand, int64_t time) {
        return clock.samples[stand.last].time_ns < time;
      });
  for (int tried = 0; tried < 2 && run != clock.standing.end(); ++tried, ++run) {
    if (clock.samples[run->first].time_ns - settings.standing_ns <= seen && seen <= clock.samples[run->last].time_ns &&
        seen - clock.samples[run->whistle].time_ns <= settings.stop_age_ns)
      return &*run;
  }
  return nullptr;
}

// A change of a number that held.
struct Change {
  std::optional<int64_t> from;
  int64_t to;
  int64_t seen_ns;
  bool uncertain;
};
// The values a number settled on. One above the last value settles after `confirm_ns`, as does the first value;
// anything else after `correction_ns`. A value is seen from its first reading in the run of readings that settled
// it; nothing between two readings counts against it but another value.
std::vector<Change> Settled(const Samples& samples, const GameEventSettings& settings) {
  std::vector<Change> result;
  std::optional<int64_t> settled;
  struct Candidate {
    int64_t value, first_ns, before_ns;
    bool has_before;
  };
  std::optional<Candidate> candidate;
  for (size_t i = 0; i < samples.size(); ++i) {
    const Sample& sample = samples[i];
    if (settled && sample.value == *settled) {
      candidate.reset();
      continue;
    }
    if (!candidate || candidate->value != sample.value)
      candidate = Candidate{sample.value, sample.time_ns, i ? samples[i - 1].time_ns : 0, i > 0};
    const int64_t needed = !settled || sample.value == *settled + 1 ? settings.confirm_ns : settings.correction_ns;
    if (sample.time_ns - candidate->first_ns < needed)
      continue;
    result.push_back(
        {settled,
         sample.value,
         candidate->first_ns,
         candidate->has_before && candidate->first_ns - candidate->before_ns > settings.gap_ns});
    settled = sample.value;
    candidate.reset();
  }
  return result;
}

void Anchor(GameEvent& event, const Clock& clock, const GameEventSettings& settings) {
  if (const auto* stop = StopAt(clock, event.seen_ns, settings)) {
    // The whistle, with the clock as it stands when the board changes: time put back since is the whistle's.
    event.time_ns = std::min(event.seen_ns, clock.samples[stop->whistle].time_ns);
    event.clock_ms = clock.samples[stop->first].value;
    event.at_clock_stop = true;
    return;
  }
  event.time_ns = std::max<int64_t>(0, event.seen_ns - settings.lead_ns);
  event.clock_ms = ValueAt(clock.samples, event.seen_ns, settings.gap_ns);
}

absl::StatusOr<std::vector<GameEvent>> Goals(
    const Timeline& timeline,
    const Clock& clock,
    const Samples& period,
    const GameEventSettings& settings) {
  struct Step {
    size_t side;
    Change change;
  };
  std::vector<Step> steps;
  for (size_t side = 0; side < kSides.size(); ++side) {
    for (const auto& change : Settled(FieldSamples(timeline, std::string(kSides[side]) + "_score"), settings))
      steps.push_back({side, change});
  }
  // A score that falls looks at the goals before it, so the work grows with the square of the values the scores
  // settle on. A day of games has a few hundred.
  if (steps.size() > kMaximumScoreChanges)
    return absl::ResourceExhaustedError(
        absl::StrCat("The scoreboard timeline has more than ", kMaximumScoreChanges, " changes of score"));
  std::stable_sort(
      steps.begin(), steps.end(), [](const Step& a, const Step& b) { return a.change.seen_ns < b.change.seen_ns; });
  struct Goal {
    size_t side;
    int64_t before, after;
    GameEvent event;
    // Its place among the goals the board showed, which a goal taken away and put back keeps.
    size_t order;
  };
  // In the order the board showed them.
  std::vector<Goal> goals;
  size_t shown = 0;
  std::array<int64_t, 2> opening = {0, 0};
  // A board set to nothing begins another game, at each of these times, in order. The goals the board showed
  // before the last of them are an earlier game's and stand: `floor` is the first goal of the game in hand.
  std::vector<int64_t> resets;
  const auto floor = [&]() -> size_t {
    if (resets.empty())
      return 0;
    const int64_t began = resets.back();
    return static_cast<size_t>(
        std::partition_point(
            goals.begin(), goals.end(), [began](const Goal& goal) { return goal.event.seen_ns < began; }) -
        goals.begin());
  };
  // What a fall of a score did, kept until the score's next change: a score that is back at the value it fell from
  // within `misread_ns` was read wrong meanwhile, and the fall is undone.
  struct Fall {
    size_t step;
    int64_t seen_ns;
    std::vector<Goal> touched;
    // The fall was taken for a board set for another game.
    bool reset;
    int64_t opening_before;
  };
  std::array<std::optional<Fall>, 2> fall;
  // For each change of a score, the same score's next one.
  std::vector<size_t> next(steps.size(), steps.size());
  {
    std::array<size_t, 2> later = {steps.size(), steps.size()};
    for (size_t at = steps.size(); at-- > 0;) {
      next[at] = later[steps[at].side];
      later[steps[at].side] = at;
    }
  }
  // Whether the score that fell at `at` is back at the value it fell from within `misread_ns`.
  const auto came_back = [&](size_t at) {
    const size_t back = next[at];
    return back < steps.size() && steps[back].change.to == *steps[at].change.from &&
        steps[back].change.seen_ns - steps[at].change.seen_ns <= settings.misread_ns;
  };
  // A board set for another game shows nothing on both scores, and a score back at what it showed before is that
  // game's goal: a team that ended the last game with one goal scores the next game's first. Only where the other
  // score fell with it and is back as well was the board read wrong, or cleared and put back.
  const auto other_score_came_back = [&](size_t at) {
    for (size_t other = 0; other < steps.size(); ++other) {
      const Step& step = steps[other];
      if (step.side != steps[at].side && step.change.from && step.change.to == 0 &&
          std::llabs(step.change.seen_ns - steps[at].change.seen_ns) <= settings.board_reset_ns && came_back(other))
        return true;
    }
    return false;
  };
  const auto new_game = [&](size_t side, const Change& change) {
    if (change.to != 0)
      return false;
    for (const auto& step : steps) {
      if (step.side != side && step.change.from && step.change.to == 0 &&
          std::llabs(step.change.seen_ns - change.seen_ns) <= settings.board_reset_ns)
        return true;
    }
    // One score set to nothing, the other already there or left alone. A game's goals taken back look the same,
    // unless the period went back too, within the time a board is set for another game in.
    const auto before = ValueNear(period, change.seen_ns - settings.board_reset_ns);
    const auto after = ValueNear(period, change.seen_ns + settings.board_reset_ns);
    return before && after && *after < *before;
  };
  for (size_t at = 0; at < steps.size(); ++at) {
    const size_t side = steps[at].side;
    const Change& change = steps[at].change;
    if (!change.from) {
      opening[side] = change.to;
      continue;
    }
    auto last_fall = std::move(fall[side]);
    fall[side].reset();
    if (change.to > *change.from) {
      if (last_fall && came_back(last_fall->step) && (!last_fall->reset || other_score_came_back(last_fall->step))) {
        if (last_fall->reset) {
          // No other game began there after all.
          const auto began = std::find(resets.begin(), resets.end(), last_fall->seen_ns);
          if (began != resets.end())
            resets.erase(began);
        }
        opening[side] = last_fall->opening_before;
        // The goals the fall took away or cut come back as they were, each in its place: one pass over the goals
        // takes out what is left of them, and one merge puts the originals back in the board's order.
        const auto earlier = [](const Goal& a, const Goal& b) { return a.order < b.order; };
        std::vector<Goal> restored = std::move(last_fall->touched);
        std::sort(restored.begin(), restored.end(), earlier);
        goals.erase(
            std::remove_if(
                goals.begin(),
                goals.end(),
                [&](const Goal& goal) { return std::binary_search(restored.begin(), restored.end(), goal, earlier); }),
            goals.end());
        std::vector<Goal> merged;
        merged.reserve(goals.size() + restored.size());
        std::merge(goals.begin(), goals.end(), restored.begin(), restored.end(), std::back_inserter(merged), earlier);
        goals = std::move(merged);
        continue;
      }
      Goal goal{side, *change.from, change.to, {}, shown++};
      goal.event.kind = "goal";
      goal.event.side = kSides[side];
      goal.event.seen_ns = change.seen_ns;
      goal.event.uncertain = change.uncertain;
      goals.push_back(std::move(goal));
      continue;
    }
    Fall record{at, change.seen_ns, {}, false, opening[side]};
    if (new_game(side, change)) {
      record.reset = true;
      resets.push_back(change.seen_ns);
    } else {
      // The score was put right: the goals above it were not goals. A step of several goals keeps the part below.
      const size_t fallen = side, first = floor();
      const int64_t to = change.to;
      for (size_t i = first; i < goals.size(); ++i) {
        Goal& goal = goals[i];
        if (goal.side != fallen || goal.after <= to)
          continue;
        record.touched.push_back(goal);
        if (goal.before < to)
          goal.after = to;
      }
      goals.erase(
          std::remove_if(
              goals.begin() + static_cast<std::ptrdiff_t>(first),
              goals.end(),
              [fallen, to](const Goal& goal) { return goal.side == fallen && goal.before >= to; }),
          goals.end());
      // A score put right below what the timeline opened with: the timeline's first game began lower than it showed.
      if (resets.empty() && change.to < opening[side])
        opening[side] = change.to;
    }
    fall[side] = std::move(record);
  }
  std::vector<GameEvent> result;
  std::array<int64_t, 2> tally = opening;
  size_t reset = 0;
  std::map<std::string, int> seen;
  for (auto& goal : goals) {
    for (; reset < resets.size() && resets[reset] <= goal.event.seen_ns; ++reset)
      tally = {0, 0};
    goal.event.count = goal.after - goal.before;
    tally[goal.side] = goal.after;
    goal.event.home_score = tally[0];
    goal.event.away_score = tally[1];
    Anchor(goal.event, clock, settings);
    goal.event.period = PeriodAt(period, goal.event.seen_ns, settings.period_named_ns);
    goal.event.id = absl::StrCat("goal:", goal.event.side, ":", tally[0], "-", tally[1]);
    if (const int again = seen[goal.event.id]++)
      goal.event.id += absl::StrCat("#", again + 1);
    result.push_back(std::move(goal.event));
  }
  return result;
}

// A penalty is a row of a side's penalty clocks that lights and stays lit for `confirm_ns`. A penalty the board
// already showed is known by its clock, which counts with the game clock, in the row it was in or, when the rows
// above it empty, in another. One known penalty explains one lit row, so two penalties of one length at one
// whistle are two.
std::vector<GameEvent> Penalties(
    const Timeline& timeline,
    const Clock& clock,
    const Samples& period,
    const GameEventSettings& settings) {
  std::vector<GameEvent> result;
  std::set<std::string> fields;
  for (const auto& reading : timeline.readings)
    for (const auto& [name, value] : reading.fields)
      fields.insert(name);
  for (const char* side : kSides) {
    struct Row {
      std::string clock, player;
    };
    std::vector<Row> rows;
    for (int row = 1; row <= kPenaltyRows; ++row) {
      Row names{absl::StrCat(side, "_penalty_", row, "_clock"), absl::StrCat(side, "_penalty_", row, "_player")};
      if (!fields.count(names.clock))
        break;
      rows.push_back(std::move(names));
    }
    if (rows.empty())
      continue;
    // What a row showed, with the game clock then.
    struct Sight {
      int64_t time_ns, ms;
      std::optional<int64_t> game_ms;
    };
    // A row that lit and has not yet stayed lit for `confirm_ns`.
    struct Pending {
      Sight first, last;
      std::optional<int64_t> player;
      bool uncertain;
    };
    // The penalties the board has shown, each as it was last seen.
    std::vector<Sight> known;
    std::map<size_t, Pending> pending;
    bool opened = false;
    std::optional<int64_t> last_ns;
    // Whether a row that shows `ms` now can be the penalty of `sight`: its clock fell as the game clock did, or,
    // where no game clock says, no faster than time went and not after too long unread.
    const auto continues = [&](const Sight& sight, int64_t ms, const std::optional<int64_t>& game_ms, int64_t now) {
      const int64_t fell = sight.ms - ms;
      if (game_ms && sight.game_ms && *game_ms <= *sight.game_ms)
        return std::llabs(fell - (*sight.game_ms - *game_ms)) <= settings.penalty_slack_ms;
      const int64_t unread_ns = now - sight.time_ns;
      return fell >= 0 && fell <= unread_ns / kMs + settings.penalty_slack_ms &&
          unread_ns <= settings.penalty_unread_ns;
    };
    for (const auto& reading : timeline.readings) {
      struct Lit {
        size_t row;
        int64_t ms;
        std::optional<int64_t> player;
      };
      std::vector<Lit> lit;
      bool read = false;
      for (size_t row = 0; row < rows.size(); ++row) {
        const auto found = reading.fields.find(rows[row].clock);
        if (found == reading.fields.end())
          continue;
        read = true;
        if (!found->second || *found->second <= 0)
          continue;
        Lit item{row, *found->second, std::nullopt};
        const auto player = reading.fields.find(rows[row].player);
        if (player != reading.fields.end())
          item.player = player->second;
        lit.push_back(item);
      }
      if (!read)
        continue;
      const int64_t now = reading.time_ns;
      const bool after_gap = last_ns && now - *last_ns > settings.gap_ns;
      last_ns = now;
      // The game clock of this reading, and none where it has none: an older one beside this reading's row would
      // make a clock that fell with the game clock look as if it had not.
      const auto game_ms = ValueAt(clock.samples, now, 0);
      known.erase(
          std::remove_if(
              known.begin(),
              known.end(),
              [&](const Sight& penalty) { return now - penalty.time_ns > settings.penalty_memory_ns; }),
          known.end());
      // A board has a few rows; the oldest of more than it could ever show are forgotten.
      if (known.size() > kMaximumKnownPenalties)
        known.erase(known.begin(), known.end() - static_cast<std::ptrdiff_t>(kMaximumKnownPenalties));
      // Each lit row takes one known penalty it continues, whichever row that was last in: a penalty moves up
      // when the row above it empties. A clock that stays lit at one value while the game clock runs, waiting
      // for another penalty to end, continues from one reading to the next while they are no further apart than
      // the slack.
      std::vector<bool> taken(known.size(), false), matched(lit.size(), false);
      for (size_t i = 0; i < lit.size(); ++i) {
        for (size_t k = 0; k < known.size() && !matched[i]; ++k) {
          if (taken[k] || !continues(known[k], lit[i].ms, game_ms, now))
            continue;
          taken[k] = matched[i] = true;
          known[k] = {now, lit[i].ms, game_ms};
        }
      }
      if (!opened) {
        // What a timeline opens with did not start in it.
        opened = true;
        for (const auto& item : lit)
          known.push_back({now, item.ms, game_ms});
        continue;
      }
      std::map<size_t, Pending> still;
      for (size_t i = 0; i < lit.size(); ++i) {
        if (matched[i])
          continue;
        const Sight sight{now, lit[i].ms, game_ms};
        const auto found = pending.find(lit[i].row);
        Pending candidate = found != pending.end() && continues(found->second.last, lit[i].ms, game_ms, now)
            ? found->second
            : Pending{sight, sight, std::nullopt, after_gap};
        candidate.last = sight;
        if (lit[i].player)
          candidate.player = lit[i].player;
        if (now - candidate.first.time_ns < settings.confirm_ns) {
          still[lit[i].row] = candidate;
          continue;
        }
        GameEvent event;
        event.kind = "penalty";
        event.side = side;
        event.seen_ns = candidate.first.time_ns;
        event.uncertain = candidate.uncertain;
        event.player = candidate.player;
        event.penalty_ms = candidate.first.ms;
        Anchor(event, clock, settings);
        event.period = PeriodAt(period, event.seen_ns, settings.period_named_ns);
        result.push_back(std::move(event));
        known.push_back(sight);
      }
      // A row that went dark before it counted was no penalty.
      pending = std::move(still);
    }
  }
  std::stable_sort(
      result.begin(), result.end(), [](const GameEvent& a, const GameEvent& b) { return a.seen_ns < b.seen_ns; });
  std::map<std::string, int> seen;
  for (auto& event : result) {
    event.id = absl::StrCat(
        "penalty:",
        event.side,
        ":",
        event.period ? absl::StrCat(*event.period) : "?",
        ":",
        event.clock_ms ? absl::StrCat(*event.clock_ms / 1000) : "?");
    if (const int again = seen[event.id]++)
      event.id += absl::StrCat("#", again + 1);
  }
  return result;
}

// A period is play the board names a period for. A board counts other things down too: the warm-up, a minute
// between two periods. Its clock runs through those like through a period, and the period it shows is what tells
// them apart.
void Periods(const Clock& clock, const Samples& period, const GameEventSettings& settings, GameEvents& events) {
  const auto& samples = clock.samples;
  std::set<size_t> stood_until;
  for (const auto& run : clock.standing)
    stood_until.insert(run.last);
  // The period the board names for play that begins at `begin`: its first reading of one once the play has gone on
  // for the confirmation time, and no later than `until`. A digit that is still lit as a countdown begins and
  // goes dark in its first seconds names nothing.
  const auto named = [&](int64_t begin, int64_t until) -> std::optional<int64_t> {
    const auto from = std::lower_bound(
        period.begin(), period.end(), begin + settings.confirm_ns, [](const Sample& sample, int64_t t) {
          return sample.time_ns < t;
        });
    if (from != period.end() && from->time_ns <= until)
      return from->value;
    return std::nullopt;
  };
  // The period the board shows at the reading of time `at`, where it shows one there.
  const auto shown = [&](int64_t at) -> std::optional<int64_t> {
    const auto found = std::lower_bound(
        period.begin(), period.end(), at, [](const Sample& sample, int64_t t) { return sample.time_ns < t; });
    if (found != period.end() && found->time_ns == at)
      return found->value;
    return std::nullopt;
  };
  std::map<std::string, int> seen;
  // An event at the reading `at`, with the clock that reading shows or else `clock_ms`.
  const auto add = [&](const char* kind, size_t at, std::optional<int64_t> number, int64_t clock_ms, bool uncertain) {
    GameEvent event;
    event.kind = kind;
    event.time_ns = event.seen_ns = samples[at].time_ns;
    event.at_clock_stop = true;
    event.uncertain = uncertain;
    event.clock_ms = clock_ms;
    event.period = number;
    event.id = absl::StrCat(kind, ":", number ? absl::StrCat(*number) : "?");
    if (const int again = seen[event.id]++)
      event.id += absl::StrCat("#", again + 1);
    events.events.push_back(std::move(event));
  };
  // What the clock did since it last ran. `set_back`: it shows more than it did. `unread`: that happened between
  // two readings too far apart to show how. `gap`: readings too far apart, with the clock no higher after them.
  // `set`: it was set to another value between two readings.
  bool first = true, set_back = false, unread = false, gap = false, set = false, open = false;
  std::optional<int64_t> current;
  // The period in hand when a reset of the clock that went unread ended it unseen, until a period is in hand again.
  std::optional<int64_t> lost;
  // Whether a reset that went unread left the clock at the value it shows at the reading in hand: the reset's own
  // value, or one the clock was set to since with every reading there. Not a lower value that it shows after
  // readings went unread, which it can have run down to, and none after it was read running.
  bool reset_unread = false;
  const auto whole = [&](int64_t value) { return value >= settings.shortest_period_ms && value % 60'000 == 0; };
  // Whether a clock that shows a whole minute was set to it, so that play from it can start a period: the timeline
  // opens with the clock standing there, or the clock was set back since it last ran. With a period in hand it
  // must also have been seen standing (`stood`), or a clock put right in passing would start another; not where
  // the clock was set back while nothing was read, which ends the period in hand unseen.
  const auto started_from = [&](bool stood) { return (first && stood) || (set_back && (stood || !open || unread)); };
  // A clock that was set to a whole minute runs, and is first read doing so at `at`: a period starts where the
  // board names one from `begin` on, the play's start, and no later than `named_until`. With a period in hand, a
  // clock put right by hand in a period the board still names, at any time up to `until`, goes on with that
  // period, and one the board names no period for is a countdown of something else, which is no play and whose
  // 0:00 ends nothing: false then. `unseen`: the clock began to run while nothing was read, from `clock_ms`.
  // `stood`: the whole minute was seen standing.
  const auto starts =
      [&](size_t at, int64_t begin, int64_t named_until, int64_t until, int64_t clock_ms, bool unseen, bool stood) {
        auto number = named(begin, named_until);
        if (open && !number)
          number = named(begin, until);
        if (open && !number) {
          // With a period in hand, a whole minute that was not seen standing gets here only after a reset that went
          // unread. That reset ended the period in hand unseen, also where the board names no period for what runs
          // from the minute: a countdown of something else, after which the board's next period is its own and not the
          // one that was in hand. A whole minute seen standing is a clock that was set as far as the readings show,
          // and the period in hand goes on.
          if (!stood) {
            lost = current;
            open = false;
          }
          return false;
        }
        if (!(open && number == current)) {
          // The period a reset that went unread ended unseen goes on where the board names it again: it starts no
          // second time.
          const bool goes_on = !open && number && number == lost;
          open = number.has_value();
          current = number;
          // A start that went unread is seen where the readings come back, at a time that is not known.
          if (open && !goes_on)
            add("period-start", at, number, clock_ms, unseen);
        }
        return true;
      };
  for (size_t i = 0; i < clock.steps.size();) {
    switch (clock.steps[i]) {
      case Clock::Step::kSetBackUnread:
        unread = set_back = true;
        break;
      case Clock::Step::kSetBack:
        set_back = set = true;
        break;
      case Clock::Step::kSetForward:
        set = true;
        break;
      case Clock::Step::kUnread:
        gap = true;
        break;
      default:
        break;
    }
    if (clock.steps[i] != Clock::Step::kRan) {
      const bool stood = stood_until.count(i) > 0;
      if (clock.steps[i] == Clock::Step::kUnread && whole(samples[i].value) && started_from(stood) &&
          samples[i + 1].value > 0 && samples[i + 1].value < samples[i].value &&
          Follows(samples[i], samples[i + 1], settings)) {
        // The clock was at a whole minute it had been set to, readings went unread, and it is next read below it
        // by no more than the time between accounts for, with time left: it began to run from there while nothing
        // was read, whether it runs still or has stopped again. A clock that is next read at nothing left ran out
        // unread, and what the board shows then is of what comes next. By its own account the clock began as long
        // ago as it has fallen, and the board names its period within the usual time of that, or, where the
        // readings come back later, with the first of them: a countdown's clock reads the same, and the board
        // names the next period only when it has run out. With a period in hand after that, the setting of the
        // clock is answered for, and what follows is that period's play, or, where the board named none, play
        // after unread readings like any other. A clock that the board names no period for, with none in hand,
        // is left to the play that follows, also where the period that was in hand ended unseen just now.
        const int64_t back = samples[i + 1].time_ns;
        const int64_t began = std::max(samples[i].time_ns, back - (samples[i].value - samples[i + 1].value) * kMs);
        const int64_t named_until = std::max(began + settings.period_named_ns, back);
        const bool counts = starts(
            i + 1,
            std::max(began, back - settings.confirm_ns),
            named_until,
            named_until,
            samples[i].value,
            true,
            stood);
        if (open) {
          first = set_back = unread = set = false;
          gap = !counts;
          lost.reset();
        }
      } else if (
          open && reset_unread && !stood && samples[i + 1].value != samples[i].value &&
          (clock.steps[i] == Clock::Step::kUnread || clock.steps[i] == Clock::Step::kSetBackUnread)) {
        // A reset that went unread left the clock at this value, which it was read at but not seen standing at, and
        // readings went unread again before the clock is read at another value that the branch above does not
        // answer for: at nothing left, set to more, lower from no whole minute, or lower from a whole minute by
        // more than the time between accounts for. What the clock did from that value went unread, with any period
        // the board named for it. That reads as the count after the period in hand, like one that is read running
        // with no period named: the period in hand ended unseen. A value the clock ran down to unread says nothing
        // of the kind: the 0:00 of a count from a minute that was seen standing leaves the period in hand as that
        // minute left it, whatever goes unread after it.
        lost = current;
        open = false;
      }
      if (clock.steps[i] == Clock::Step::kSetBackUnread)
        reset_unread = true;
      else if (clock.steps[i] == Clock::Step::kUnread && samples[i + 1].value != samples[i].value)
        reset_unread = false;
      ++i;
      continue;
    }
    size_t last = i;
    while (last + 1 < clock.steps.size() && clock.steps[last + 1] == Clock::Step::kRan)
      ++last;
    // Play begins at the last reading that shows the clock where it stood, also where it stood for less than a
    // stand takes: a clock set for a period a second or two before the puck drops.
    size_t from = i;
    while (from <= last && samples[from + 1].value == samples[i].value)
      ++from;
    if (from > last) {
      // The clock showed one value, for less than a stand takes, and was then set or went unread: nothing ran that
      // was read. That is no play, starts no period and ends none, whatever the board shows with it: a scorer keys
      // a clock up through whole minutes, and the next period's number lights while a countdown's 0:00 still
      // shows. What the clock did before is answered for by the play that follows.
      i = last + 1;
      continue;
    }
    const int64_t begin = samples[from].time_ns, end = samples[last + 1].time_ns;
    // Where the clock stopped in this play: the first reading of the value it ends on. A board can show the next
    // period in the second or two that its clock still shows nothing left of a countdown, before the clock is set:
    // that names nothing for the countdown.
    size_t stopped = last + 1;
    while (stopped > from && samples[stopped - 1].value == samples[last + 1].value)
      --stopped;
    const int64_t ran_until = samples[stopped].time_ns;
    bool counts = true;
    const bool stood = stood_until.count(i) > 0;
    if (whole(samples[i].value) && started_from(stood)) {
      // The clock was set to a whole minute and runs.
      counts = starts(from, begin, begin + settings.period_named_ns, ran_until, samples[i].value, false, stood);
    } else {
      // Play that stops within the confirmation time has no later reading to go by: the period the board shows
      // where it begins is all there is. A period's last seconds after unread readings read so, down to its 0:00.
      // A countdown's do not: the board shows no period while a countdown runs, but for its first second or two.
      const auto number = ran_until - begin <= settings.confirm_ns ? shown(begin) : named(begin, ran_until);
      if (unread || (!open && !set_back)) {
        // The period in hand ended unseen while the clock was set with nothing read, or no period is in hand and
        // the clock was not set: this play is the period's the board names while it goes on, without a start, and
        // no play where it names none.
        if (open && !number)
          lost = current;
        open = number.has_value();
        current = number;
      } else if (!open) {
        // With no period in hand the clock was set back, to no whole minute, and runs: a countdown of something
        // else, whatever the board's period shows. One period is the exception, here as from a whole minute: the
        // one a reset that went unread ended unseen, where the board names it again now. The clock was put back
        // in it, as after a timeout whose start went unread, and it goes on.
        if (number && number == lost) {
          open = true;
          current = number;
        }
      } else if (number) {
        // After readings that went unread, with the clock no higher than it was, the period is the one the board
        // names now. Otherwise the period in hand goes on, whatever the digit says.
        if (gap)
          current = number;
      } else if (gap || (set && end - begin >= settings.confirm_ns)) {
        // The board names no period while the clock runs. Where the clock was set to another value in the middle
        // of a period that is a countdown of something else, which is no play and whose 0:00 ends nothing; play
        // shorter than the confirmation time is too short to say, and counts. After readings that went unread
        // nothing shows whether the clock was set, a timeout's countdown and the one after a period read like
        // play, and only the board's naming the period tells: unnamed, it is no play, however short.
        counts = false;
      }
    }
    first = set_back = unread = gap = set = false;
    reset_unread = false;
    if (open)
      lost.reset();
    if (open && counts) {
      events.play.push_back({begin, end});
      for (size_t at = from + 1; at <= last + 1; ++at) {
        if (samples[at].value != 0)
          continue;
        events.play.back().end_ns = samples[at].time_ns;
        add("period-end", at, current, samples[at].value, false);
        open = false;
        break;
      }
    }
    i = last + 1;
  }
}

std::optional<int64_t> FieldValue(const Json& value, const std::string& name) {
  if (value.IsNull())
    return std::nullopt;
  if (value.IsObject())
    return value.Integer("milliseconds", 0, kMaximumTimelineNumber);
  const int64_t number = value.Integer();
  if (number < 0 || number > kMaximumTimelineNumber)
    throw std::runtime_error("Value of " + name + " is out of range");
  return number;
}
// One reading's record as a reader takes it, with its layout. Throws what is wrong with it. The recorder keeps
// only what this takes, so a reader takes every line of a file a run wrote.
TimelineReading ReadingOf(const Json& record, std::string* layout) {
  *layout = record.Text("layout");
  TimelineReading reading;
  reading.time_ns = record.Integer("time_ns", 0, kMaximumTimelineNumber);
  const Json fields = record.Get("fields");
  const auto names = fields.Keys();
  if (names.size() > kMaximumReadingFields)
    throw std::runtime_error(absl::StrCat("A reading names at most ", kMaximumReadingFields, " fields"));
  for (const auto& name : names)
    reading.fields[name] = FieldValue(fields.Get(name.c_str()), name);
  return reading;
}
} // namespace

absl::StatusOr<uint64_t> ResolveTimelineBytes(const YAML::Node& config) {
  uint64_t bytes = 0;
  try {
    bytes = config["rink"]["scoreboard"]["readings"]["record_max_bytes"].as<uint64_t>();
  } catch (const YAML::Exception&) {
  }
  if (bytes < kMinimumTimelineBytes || bytes > kMaximumTimelineBytes)
    return absl::InvalidArgumentError(
        absl::StrCat(
            "rink.scoreboard.readings.record_max_bytes must be a whole number of bytes from ",
            kMinimumTimelineBytes,
            " to ",
            kMaximumTimelineBytes));
  return bytes;
}

absl::StatusOr<Timeline> ParseTimeline(std::string_view text) {
  Timeline timeline;
  bool permits_layout_changes = false;
  size_t number = 0;
  bool any = false;
  for (size_t begin = 0; begin < text.size();) {
    size_t end = text.find('\n', begin);
    if (end == std::string_view::npos)
      end = text.size();
    const size_t length = end - begin;
    const std::string line(text.substr(begin, std::min(length, kMaximumTimelineLineBytes)));
    begin = end + 1;
    ++number;
    if (line.find_first_not_of(" \t\r") == std::string::npos && length <= kMaximumTimelineLineBytes)
      continue;
    try {
      if (length > kMaximumTimelineLineBytes)
        throw std::runtime_error(absl::StrCat("A line is at most ", kMaximumTimelineLineBytes, " bytes"));
      const Json record = Json::Parse(line);
      const std::string schema = record.Text("schema");
      if (schema == kTimelineSchema) {
        if (timeline.header || any)
          throw std::runtime_error("A timeline has one header, before its readings");
        permits_layout_changes = record.Has("multiple_layouts") && record.Boolean("multiple_layouts");
        timeline.header =
            TimelineHeader{record.Text("game_id"), record.Integer("start_time_ms", 0, kMaximumTimelineNumber)};
        continue;
      }
      if (schema != kReadingSchema)
        throw std::runtime_error("Unknown record " + schema);
      std::string layout;
      TimelineReading reading = ReadingOf(record, &layout);
      if (!any)
        timeline.layout = layout;
      else if (layout != timeline.layout) {
        if (!permits_layout_changes)
          throw std::runtime_error("A timeline has the readings of one layout");
        timeline.layout.clear();
      }
      any = true;
      timeline.readings.push_back(std::move(reading));
    } catch (const std::exception& error) {
      return absl::InvalidArgumentError(absl::StrCat("Scoreboard timeline line ", number, ": ", error.what()));
    }
  }
  std::stable_sort(timeline.readings.begin(), timeline.readings.end(), [](const auto& a, const auto& b) {
    return a.time_ns < b.time_ns;
  });
  std::vector<TimelineReading> readings;
  for (auto& reading : timeline.readings) {
    if (!readings.empty() && readings.back().time_ns == reading.time_ns)
      readings.back() = std::move(reading);
    else
      readings.push_back(std::move(reading));
  }
  timeline.readings = std::move(readings);
  return timeline;
}

absl::StatusOr<Timeline> ReadTimeline(const std::string& path, size_t maximum_bytes) {
  std::ifstream input(path, std::ios::binary);
  if (!input)
    return absl::NotFoundError("Cannot open scoreboard timeline " + path);
  std::string text;
  std::array<char, 65536> block;
  while (input.read(block.data(), static_cast<std::streamsize>(block.size())) || input.gcount() > 0) {
    text.append(block.data(), static_cast<size_t>(input.gcount()));
    if (text.size() > maximum_bytes)
      return absl::ResourceExhaustedError("Scoreboard timeline is larger than its limit: " + path);
  }
  if (input.bad())
    return absl::DataLossError("Cannot read scoreboard timeline " + path);
  return ParseTimeline(text);
}

TimelineRecorder::TimelineRecorder(size_t maximum_bytes, bool editable_layout)
    : maximum_bytes_(maximum_bytes), editable_layout_(editable_layout) {}

absl::Status TimelineRecorder::Append(std::string_view line) {
  if (line.find('\n') != std::string_view::npos)
    return absl::InvalidArgumentError("A scoreboard reading is one line");
  if (line.size() > kMaximumTimelineLineBytes)
    return absl::InvalidArgumentError("A scoreboard reading is longer than a timeline's line may be");
  std::string layout;
  try {
    const Json record = Json::Parse(std::string(line));
    if (record.Text("schema") != kReadingSchema)
      return absl::InvalidArgumentError("Not a scoreboard reading");
    ReadingOf(record, &layout);
  } catch (const std::exception& error) {
    return absl::InvalidArgumentError(absl::StrCat("Not a scoreboard reading: ", error.what()));
  }
  std::lock_guard<std::mutex> lock(mutex_);
  const bool changed = !lines_.empty() && layout != layout_;
  if (changed && !editable_layout_)
    return absl::InvalidArgumentError("A timeline has the readings of one layout");
  if (bytes_ + line.size() + 1 > maximum_bytes_) {
    ++dropped_;
    return absl::OkStatus();
  }
  bytes_ += line.size() + 1;
  multiple_layouts_ |= changed;
  layout_ = std::move(layout);
  lines_.emplace_back(line);
  return absl::OkStatus();
}
size_t TimelineRecorder::readings() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return lines_.size();
}
size_t TimelineRecorder::dropped() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return dropped_;
}
absl::StatusOr<size_t> TimelineRecorder::Write(const std::string& path, const TimelineHeader& header) {
  Json record;
  record.Set("schema", kTimelineSchema);
  record.Set("game_id", header.game_id);
  record.Set("start_time_ms", header.start_time_ms);
  std::string text;
  size_t kept = 0;
  {
    // The file is no larger than the recorder's bound, header and all: a reader given the same bound takes it.
    std::lock_guard<std::mutex> lock(mutex_);
    if (multiple_layouts_)
      record.Set("multiple_layouts", true);
    text = record.Dump() + "\n";
    if (text.size() > maximum_bytes_)
      return absl::ResourceExhaustedError("The scoreboard timeline's header is larger than the timeline may be");
    for (; kept < lines_.size() && text.size() + lines_[kept].size() + 1 <= maximum_bytes_; ++kept)
      text += lines_[kept] + "\n";
    dropped_ += lines_.size() - kept;
    lines_.resize(kept);
  }
  const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0644);
  if (fd < 0)
    return absl::UnknownError(absl::StrCat("Cannot create scoreboard timeline ", path, ": ", std::strerror(errno)));
  size_t written = 0;
  int failure = 0;
  while (written < text.size() && !failure) {
    const ssize_t count = ::write(fd, text.data() + written, text.size() - written);
    if (count < 0 && errno == EINTR)
      continue;
    if (count <= 0)
      failure = errno ? errno : EIO;
    else
      written += static_cast<size_t>(count);
  }
  if (!failure && ::fsync(fd) != 0)
    failure = errno;
  if (::close(fd) != 0 && !failure)
    failure = errno;
  if (failure) {
    ::unlink(path.c_str());
    return absl::DataLossError(absl::StrCat("Cannot write scoreboard timeline ", path, ": ", std::strerror(failure)));
  }
  return kept;
}

absl::StatusOr<GameEventSettings> ResolveGameEventSettings(const YAML::Node& config) {
  GameEventSettings settings{};
  const auto read = [&](const char* key, bool positive, int64_t& value) -> absl::Status {
    const std::string name = absl::StrCat("rink.scoreboard.events.", key);
    try {
      const auto node = config["rink"]["scoreboard"]["events"][key];
      if (!node.IsDefined() || !node.IsScalar())
        return absl::InvalidArgumentError(name + " is missing");
      const double seconds = node.as<double>();
      if (!(seconds >= 0) || seconds > 3600 || (positive && seconds == 0))
        return absl::InvalidArgumentError(
            absl::StrCat(name, " must be ", positive ? "above 0 and " : "", "at most 3600 seconds"));
      value = static_cast<int64_t>(seconds * 1e9);
      return absl::OkStatus();
    } catch (const YAML::Exception&) {
      return absl::InvalidArgumentError(name + " must be a number of seconds");
    }
  };
  int64_t clock_slack_ns = 0, penalty_slack_ns = 0, shortest_period_ns = 0;
  for (const auto& status :
       {read("confirm_seconds", true, settings.confirm_ns),
        read("correction_seconds", true, settings.correction_ns),
        read("clock_standing_seconds", true, settings.standing_ns),
        read("gap_seconds", true, settings.gap_ns),
        read("running_clock_lead_seconds", false, settings.lead_ns),
        read("clock_stop_age_seconds", true, settings.stop_age_ns),
        read("clock_slack_seconds", false, clock_slack_ns),
        read("penalty_slack_seconds", false, penalty_slack_ns),
        read("penalty_unread_seconds", false, settings.penalty_unread_ns),
        read("penalty_memory_seconds", true, settings.penalty_memory_ns),
        read("shortest_period_seconds", true, shortest_period_ns),
        read("board_reset_seconds", false, settings.board_reset_ns),
        read("misread_seconds", false, settings.misread_ns),
        read("period_named_seconds", true, settings.period_named_ns),
        read("timeout_seconds", false, settings.timeout_ns)}) {
    if (!status.ok())
      return status;
  }
  settings.clock_slack_ms = clock_slack_ns / kMs;
  settings.penalty_slack_ms = penalty_slack_ns / kMs;
  settings.shortest_period_ms = shortest_period_ns / kMs;
  return settings;
}

absl::StatusOr<GameEvents> DeriveGameEvents(const Timeline& timeline, const GameEventSettings& settings) {
  GameEvents events;
  const Clock clock = ReadClock(timeline, settings);
  const Samples period = FieldSamples(timeline, "period");
  Periods(clock, period, settings, events);
  auto goals = Goals(timeline, clock, period, settings);
  if (!goals.ok())
    return goals.status();
  for (auto& event : *goals)
    events.events.push_back(std::move(event));
  for (auto& event : Penalties(timeline, clock, period, settings))
    events.events.push_back(std::move(event));
  std::stable_sort(events.events.begin(), events.events.end(), [](const GameEvent& a, const GameEvent& b) {
    return a.time_ns < b.time_ns;
  });
  return events;
}

std::string EventJsonLine(const GameEvent& event, std::string_view home, std::string_view away) {
  Json record;
  record.Set("schema", "hstream-game-event-v1");
  record.Set("id", event.id);
  record.Set("kind", event.kind);
  record.Set("side", event.side);
  record.Set("time_ns", event.time_ns);
  record.Set("seen_ns", event.seen_ns);
  record.Set("at_clock_stop", event.at_clock_stop);
  record.Set("uncertain", event.uncertain);
  record.Set("count", event.count);
  const auto set = [&](const char* key, const std::optional<int64_t>& value) {
    if (value)
      record.Set(key, *value);
    else
      record.Null(key);
  };
  set("period", event.period);
  set("clock_ms", event.clock_ms);
  set("home_score", event.home_score);
  set("away_score", event.away_score);
  set("player", event.player);
  set("penalty_ms", event.penalty_ms);
  record.Set("label", EventLabel(event, home, away));
  return record.Dump();
}

std::string ClockText(int64_t milliseconds) {
  const int64_t seconds = milliseconds / 1000;
  return absl::StrCat(seconds / 60, ":", seconds % 60 < 10 ? "0" : "", seconds % 60);
}

std::string EventLabel(const GameEvent& event, std::string_view home, std::string_view away) {
  std::string_view team = event.side == "home" ? home : event.side == "away" ? away : std::string_view();
  if (team.empty())
    team = event.side;
  std::string when;
  if (event.period)
    when = absl::StrCat("period ", *event.period);
  if (event.clock_ms && event.kind != "period-start" && event.kind != "period-end")
    when += absl::StrCat(when.empty() ? "" : " ", "at ", ClockText(*event.clock_ms));
  std::string label;
  if (event.kind == "goal") {
    label = absl::StrCat("Goal: ", team);
    if (event.home_score && event.away_score)
      label += absl::StrCat(", ", *event.home_score, "-", *event.away_score);
  } else if (event.kind == "penalty") {
    label = absl::StrCat("Penalty: ", team);
    if (event.player)
      label += absl::StrCat(" #", *event.player);
    if (event.penalty_ms)
      label += absl::StrCat(", ", ClockText(*event.penalty_ms));
  } else if (event.kind == "period-start") {
    return event.period ? absl::StrCat("Period ", *event.period, " starts") : "Period starts";
  } else if (event.kind == "period-end") {
    return event.period ? absl::StrCat("Period ", *event.period, " ends") : "Period ends";
  } else {
    label = event.kind;
  }
  if (!when.empty())
    label += ", " + when;
  if (event.uncertain)
    label += " (time uncertain)";
  return label;
}
} // namespace hm::scoreboard
