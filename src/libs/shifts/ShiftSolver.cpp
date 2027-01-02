#include "hstream/src/libs/shifts/ShiftSolver.h"

#include <fcntl.h>
#include <glib.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <system_error>
#include <utility>

#include "absl/strings/str_cat.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "hstream/src/libs/shifts/SolverFront.h"
#include "hstream/src/libs/shifts/SolverGround.h"
#include "hstream/src/libs/shifts/SolverPaths.h"

namespace hm::shifts {
namespace {

constexpr int64_t kMillisecondNs = 1'000'000;
constexpr int64_t kSecondNs = 1'000'000'000;
constexpr size_t kColours = kEvidenceColourValues;
// The chest's mean red, green and blue among a look's colour numbers.
constexpr std::array<size_t, 3> kChestRgb = {4, 5, 6};

const char* SideName(SolverTeam team) {
  return team == SolverTeam::kA ? "home" : "away";
}

// A meta row's text, or nothing.
std::string Stated(const EvidenceMeta& meta, const std::string& key) {
  const auto found = meta.find(key);
  return found == meta.end() ? std::string() : found->second;
}
// A meta row as a whole number, where it is one: digits, after a minus sign where it lies below 0.
std::optional<int64_t> StatedWhole(const EvidenceMeta& meta, const std::string& key) {
  const std::string text = Stated(meta, key);
  int64_t value = 0;
  const auto read = std::from_chars(text.data(), text.data() + text.size(), value);
  if (text.empty() || read.ec != std::errc() || read.ptr != text.data() + text.size())
    return std::nullopt;
  return value;
}

// The frames a second a frame period is: 60000 over 1001 for 16,683,333 ns, 30 over 1 for 33,333,333; any
// other period as a million over its microseconds. Nothing for a period a clock cannot state so.
std::optional<std::pair<int64_t, int64_t>> FrameRateOf(int64_t period_ns) {
  if (period_ns <= 0)
    return std::nullopt;
  for (const int64_t seconds : {int64_t{1}, int64_t{1001}}) {
    const int64_t frames = (seconds * kSecondNs + period_ns / 2) / period_ns;
    if (frames >= 1 && frames <= 1'000'000 && seconds * kSecondNs / frames == period_ns)
      return std::pair{frames, seconds};
  }
  const int64_t microseconds = (period_ns + 500) / 1000;
  if (microseconds >= 1 && microseconds <= 1'000'000)
    return std::pair{int64_t{1'000'000}, microseconds};
  return std::nullopt;
}

// The number a scanner's version ends in: 1 for `scan-1`. Nothing for a version of another form.
std::optional<int64_t> ScannerNumber(const std::string& version) {
  constexpr char kStart[] = "scan-";
  const size_t start = std::strlen(kStart);
  if (version.compare(0, start, kStart) != 0 || version.size() == start || version.size() > start + 9)
    return std::nullopt;
  int64_t number = 0;
  for (size_t i = start; i < version.size(); ++i) {
    if (version[i] < '0' || version[i] > '9')
      return std::nullopt;
    number = number * 10 + (version[i] - '0');
  }
  return number;
}

// What the evidence holds from one game time to another: the instants there with their looks and reads,
// the tracks there, and the play and the periods cut to it. The instants are numbered anew.
Evidence Within(const Evidence& evidence, int64_t from_ns, int64_t to_ns) {
  Evidence cut;
  cut.meta = evidence.meta;
  std::vector<int64_t> renumbered(evidence.instants.size(), -1);
  for (size_t i = 0; i < evidence.instants.size(); ++i) {
    const EvidenceInstant& instant = evidence.instants[i];
    if (instant.pts_ns < from_ns || instant.pts_ns > to_ns)
      continue;
    renumbered[i] = static_cast<int64_t>(cut.instants.size());
    cut.instants.push_back(instant);
    cut.instants.back().k = renumbered[i];
  }
  const auto kept = [&](int64_t k) {
    return k >= 0 && k < static_cast<int64_t>(renumbered.size()) ? renumbered[static_cast<size_t>(k)] : -1;
  };
  for (const EvidenceLook& look : evidence.looks)
    if (kept(look.k) >= 0) {
      cut.looks.push_back(look);
      cut.looks.back().k = kept(look.k);
    }
  for (const EvidenceRead& read : evidence.reads)
    if (kept(read.k) >= 0) {
      cut.reads.push_back(read);
      cut.reads.back().k = kept(read.k);
    }
  for (const EvidenceTrack& row : evidence.tracks10)
    if (row.pts_ns >= from_ns && row.pts_ns <= to_ns)
      cut.tracks10.push_back(row);
  for (const EvidenceStretch& stretch : evidence.play) {
    const int64_t start = std::max(stretch.start_ns, from_ns), end = std::min(stretch.end_ns, to_ns);
    if (end > start)
      cut.play.push_back({start, end});
  }
  for (const EvidencePeriod& period : evidence.periods) {
    const int64_t start = std::max(period.start_ns, from_ns), end = std::min(period.end_ns, to_ns);
    if (end > start)
      cut.periods.push_back({period.number, start, end});
  }
  return cut;
}

// A look that counts for a skater's reads, with the confidence of the reader that is surest of his number
// on it.
struct OwnLook {
  size_t look = 0;
  int64_t second = 0;
  double confidence = 0;
  SolverText text;
};

// Each skater's looks that read his number in his team's colour, in the looks' order: the looks whose
// instants a shift's reads count.
std::vector<std::vector<OwnLook>> OwnLooks(const SolverFront& front, const std::vector<SolverSkater>& skaters) {
  const SolverEvidence& evidence = *front.evidence;
  // Who wears a number, a team each: an index into the skaters, or none.
  std::array<std::array<int64_t, 100>, 2> wearer;
  for (auto& team : wearer)
    team.fill(-1);
  for (size_t i = 0; i < skaters.size(); ++i)
    wearer[static_cast<size_t>(skaters[i].team)][static_cast<size_t>(skaters[i].number)] = static_cast<int64_t>(i);
  std::vector<std::vector<OwnLook>> own(skaters.size());
  for (size_t look = 0; look < evidence.looks(); ++look) {
    for (const SolverTeam team : {SolverTeam::kA, SolverTeam::kB}) {
      // With a colour model, a look counts for the team whose side of 0 its log-odds lie on.
      if (front.fitted() && !(team == SolverTeam::kA ? front.z[look] > 0 : front.z[look] < 0))
        continue;
      for (const SolverReads& reader : front.reads) {
        // A text spells a roster's number where it has no zero before another digit.
        const SolverText text = reader.text[look];
        if (!reader.Counts(look) || text.empty() || text != SolverText::OfNumber(text.value()))
          continue;
        const int64_t wears = wearer[static_cast<size_t>(team)][static_cast<size_t>(text.value())];
        if (wears < 0)
          continue;
        std::vector<OwnLook>& his = own[static_cast<size_t>(wears)];
        // Two readers that read his number on one look are one look, as sure as the surer of them.
        if (!his.empty() && his.back().look == look) {
          his.back().confidence = std::max(his.back().confidence, reader.confidence[look]);
          continue;
        }
        OwnLook seen;
        seen.look = look;
        seen.second = static_cast<int64_t>(std::floor(evidence.look_t[look]));
        seen.confidence = reader.confidence[look];
        seen.text = text;
        his.push_back(seen);
      }
    }
  }
  return own;
}

// A value of the list that lies in a range of whole numbers.
int64_t Whole(double value, int64_t low, int64_t high) {
  if (!(value >= static_cast<double>(low)))
    return low;
  if (!(value <= static_cast<double>(high)))
    return high;
  return std::llround(value);
}

// The surest look of a shift as the list keeps it; nothing where no look of the shift has a place in the
// archive's picture.
std::optional<Look> BestLook(
    const Evidence& evidence,
    const std::vector<OwnLook>& own,
    const SolverVotedShift& voted,
    const Shift& shift,
    const SolveClock& clock) {
  const std::optional<int64_t> width = StatedWhole(evidence.meta, evidence_key::kArchiveWidth);
  const std::optional<int64_t> height = StatedWhole(evidence.meta, evidence_key::kArchiveHeight);
  if (!width || !height || *width < 1 || *height < 1)
    return std::nullopt;
  const OwnLook* best = nullptr;
  for (const OwnLook& look : own) {
    if (look.second < voted.start || look.second >= voted.end)
      continue;
    const EvidenceInstant& instant = evidence.instants[static_cast<size_t>(evidence.looks[look.look].k)];
    // A look of an instant without a Program camera has no place in the picture.
    if (!(std::isfinite(instant.camera_left) && std::isfinite(instant.camera_top) && instant.camera_width > 0 &&
          instant.camera_height > 0) ||
        instant.sample_id < 1)
      continue;
    if (!best || look.confidence > best->confidence)
      best = &look;
  }
  if (!best)
    return std::nullopt;
  const EvidenceLook& seen = evidence.looks[best->look];
  const EvidenceInstant& instant = evidence.instants[static_cast<size_t>(seen.k)];
  Look look;
  // Inside its shift, whatever a millisecond's rounding makes of the instant's time.
  look.time_ms = std::min(std::max(clock.Ms(instant.pts_ns), shift.start_ms), shift.end_ms - 1);
  look.sample_id = instant.sample_id;
  look.text = best->text.str();
  look.confidence = best->confidence;
  look.box = {
      Whole(seen.left, -1'000'000, 1'000'000),
      Whole(seen.top, -1'000'000, 1'000'000),
      Whole(seen.width, 1, 1'000'000),
      Whole(seen.height, 1, 1'000'000)};
  // The box in the archive's picture, which shows the camera's box: moved and scaled, and where the picture
  // is turned, its centre turned about the camera's centre as recording/ProgramView.h turns a point, the
  // box upright.
  const double scale_x = static_cast<double>(*width) / instant.camera_width;
  const double scale_y = static_cast<double>(*height) / instant.camera_height;
  const double box_width = seen.width * scale_x, box_height = seen.height * scale_y;
  double left = (seen.left - instant.camera_left) * scale_x, top = (seen.top - instant.camera_top) * scale_y;
  if (instant.angle_deg != 0.0) {
    const double angle = instant.angle_deg * M_PI / 180;
    const double cx = instant.camera_left + instant.camera_width / 2,
                 cy = instant.camera_top + instant.camera_height / 2;
    const double x = seen.left + seen.width / 2 - cx, y = seen.top + seen.height / 2 - cy;
    const double turned_x = cx + x * std::cos(angle) - y * std::sin(angle);
    const double turned_y = cy + x * std::sin(angle) + y * std::cos(angle);
    left = (turned_x - instant.camera_left) * scale_x - box_width / 2;
    top = (turned_y - instant.camera_top) * scale_y - box_height / 2;
  }
  look.archive_box = {
      Whole(left, -1'000'000, 1'000'000),
      Whole(top, -1'000'000, 1'000'000),
      Whole(box_width, 1, 1'000'000),
      Whole(box_height, 1, 1'000'000)};
  return look;
}

// The mean chest colour of the looks the colour model puts on a team's side, as red, green and blue from
// 0 to 255; nothing without such a look. A look whose colour lacks a number is on neither side: the front
// end gives it no log-odds.
std::optional<std::array<int64_t, 3>> SweaterRgb(const SolverFront& front, SolverTeam team) {
  const SolverEvidence& evidence = *front.evidence;
  std::array<double, 3> sum{};
  int64_t count = 0;
  for (size_t look = 0; look < evidence.looks(); ++look) {
    if (!(team == SolverTeam::kA ? front.z[look] > 0 : front.z[look] < 0))
      continue;
    const float* colour = evidence.look_colour.data() + look * kColours;
    for (size_t c = 0; c < 3; ++c)
      sum[c] += static_cast<double>(colour[kChestRgb[c]]);
    ++count;
  }
  if (count == 0)
    return std::nullopt;
  std::array<int64_t, 3> rgb{};
  for (size_t c = 0; c < 3; ++c)
    rgb[c] = Whole(sum[c] / static_cast<double>(count), 0, 255);
  return rgb;
}

std::string Counted(int64_t count, const char* one, const char* more) {
  return std::to_string(count) + " " + (count == 1 ? one : more);
}

} // namespace

std::string SolverSide::Spell(int number) const {
  const std::string& as_typed = spelled[static_cast<size_t>(number)];
  return as_typed.empty() ? std::to_string(number) : as_typed;
}

absl::StatusOr<SolverSides> SolverSidesOf(const Roster& roster) {
  SolverSides sides;
  for (const auto& [name, players, side] :
       {std::tuple{"home", &roster.home, &sides.home}, std::tuple{"away", &roster.away, &sides.away}}) {
    side->empty = players->empty();
    for (const RosterPlayer& player : *players) {
      if (!player.dressed)
        continue;
      if (player.number.compare(0, 1, "u") == 0) {
        side->unreadable.push_back(player.number);
        continue;
      }
      // One or two digits: the document's rule.
      if (player.number.empty() || player.number.size() > 2 ||
          !std::all_of(player.number.begin(), player.number.end(), [](char c) { return c >= '0' && c <= '9'; }))
        return absl::InvalidArgumentError(
            absl::StrCat("The roster's ", name, " side lists a number that is none: one or two digits"));
      int value = 0;
      for (const char digit : player.number)
        value = value * 10 + (digit - '0');
      std::string& spelled = side->spelled[static_cast<size_t>(value)];
      if (!spelled.empty())
        return absl::InvalidArgumentError(absl::StrCat(
            "The roster lists ",
            name,
            ":",
            spelled,
            " and ",
            name,
            ":",
            player.number,
            " as dressed: a read cannot tell the two apart, so they are one number to the solver. Mark one of "
            "them as not dressed, or take it out"));
      spelled = player.number;
      (player.goalie ? side->team.goalies : side->team.skaters).push_back(value);
    }
  }
  return sides;
}

int64_t SolveClock::Ms(int64_t run_ns) const {
  const int64_t game_ns = origin_ns + (run_ns - first_sample_ns);
  // To the nearest millisecond, a half upwards, also below zero.
  const int64_t whole = game_ns / kMillisecondNs, left = game_ns % kMillisecondNs;
  if (left >= kMillisecondNs / 2)
    return whole + 1;
  if (left < -kMillisecondNs / 2)
    return whole - 1;
  return whole;
}

absl::StatusOr<SolveClock> SolveClockOf(const Evidence& evidence, const std::optional<int64_t>& stated_origin_ns) {
  SolveClock clock;
  const std::optional<int64_t> origin = StatedWhole(evidence.meta, evidence_key::kOriginNs);
  if (origin && stated_origin_ns && *origin != *stated_origin_ns)
    return absl::FailedPreconditionError(absl::StrCat(
        "The evidence states that its run begins at ",
        *origin,
        " ns of the game (",
        Stated(evidence.meta, evidence_key::kOriginSource),
        "), and the start that was given is ",
        *stated_origin_ns,
        " ns: leave the start out, or scan the run again with it"));
  if (!origin && !stated_origin_ns)
    return absl::FailedPreconditionError(
        "The evidence does not state the game time at which its run begins: say it with --game-start TIME");
  clock.origin_ns = origin ? *origin : *stated_origin_ns;
  if (clock.origin_ns < 0)
    return absl::FailedPreconditionError("The evidence states a game time before 0 for the start of its run");
  if (evidence.instants.empty())
    return clock;
  // The run's first sample is what the archive's first picture shows.
  const EvidenceInstant& first = evidence.instants.front();
  if (first.frame == 0) {
    clock.first_sample_ns = first.pts_ns;
    return clock;
  }
  const std::optional<int64_t> period = StatedWhole(evidence.meta, evidence_key::kRunFramePeriodNs);
  if (first.frame < 0 || !period || *period <= 0)
    return absl::FailedPreconditionError(
        "The evidence's first instant is not the archive's first picture, and it does not state the run's frame "
        "period: the time of the run's first sample cannot be had");
  clock.first_sample_ns = first.pts_ns - first.frame * *period;
  return clock;
}

std::string SuggestedSideText(const std::vector<SolverSuggestedNumber>& numbers) {
  std::vector<int> values;
  for (const SolverSuggestedNumber& number : numbers)
    values.push_back(number.number);
  std::sort(values.begin(), values.end());
  std::string text;
  for (const int value : values)
    text += (text.empty() ? "" : ",") + std::to_string(value);
  return text;
}

absl::StatusOr<RosterSuggestion> SuggestGameRoster(
    const Evidence& evidence,
    const Roster& roster,
    const SolverSettings& settings) {
  const auto sides = SolverSidesOf(roster);
  if (!sides.ok())
    return sides.status();
  const auto view = MakeSolverEvidence(evidence);
  if (!view.ok())
    return view.status();
  RosterSuggestion made;
  // One side typed and the other not: its numbers are known, and the side that holds more of them is that
  // side and stands first. Where neither holds more of them, nothing says which of the two it is.
  const std::vector<int>* known = nullptr;
  if (sides->home.empty != sides->away.empty)
    known = sides->home.empty ? &sides->away.team.skaters : &sides->home.team.skaters;
  auto suggestion = SuggestRoster(*view, settings.front, settings.suggest, known);
  if (!suggestion.ok())
    return suggestion.status();
  made.suggestion = std::move(*suggestion);
  if (made.suggestion.known_first)
    made.first_is = sides->home.empty ? "away" : "home";
  return made;
}

absl::StatusOr<SolveResult> SolveToList(
    const Evidence& whole_evidence,
    const Roster& roster,
    const SolverSettings& settings,
    const SolverModel& model,
    const SolveRequest& request,
    const SolverCancelled& cancelled,
    const SolverTold& told) {
  // What a list must state of its run.
  for (const char* key :
       {evidence_key::kGameId, evidence_key::kRunId, evidence_key::kDatabaseName, evidence_key::kRunSamples})
    if (Stated(whole_evidence.meta, key).empty())
      return absl::InvalidArgumentError(absl::StrCat("The evidence does not state its ", key));
  // And what it states has to be what a list can state: evidence an earlier scan made of a game whose id or
  // whose files' names are no text is refused here as a scan of it is today, before anything is solved.
  if (const absl::Status named = CheckEvidenceNames(whole_evidence.meta); !named.ok())
    return named;
  auto sides = SolverSidesOf(roster);
  if (!sides.ok())
    return sides.status();
  if (sides->home.empty && sides->away.empty)
    return absl::NotFoundError(
        "The roster lists no player of either side: `hstream-shifts roster GAME --set SIDE=LIST` types a side, "
        "and `roster GAME --suggest` prints the numbers the evidence shows");
  const auto clock = SolveClockOf(whole_evidence, request.origin_ns);
  if (!clock.ok())
    return clock.status();

  // The evidence, or the part of it between the two game times.
  Evidence cut;
  const Evidence* evidence = &whole_evidence;
  if (request.from_ms || request.to_ms) {
    if (request.from_ms && request.to_ms && *request.to_ms <= *request.from_ms)
      return absl::InvalidArgumentError("The game time a solve ends at is not after the one it begins at");
    const auto run_ns = [&](int64_t game_ms) {
      return game_ms * kMillisecondNs - clock->origin_ns + clock->first_sample_ns;
    };
    cut = Within(
        whole_evidence,
        request.from_ms ? run_ns(*request.from_ms) : std::numeric_limits<int64_t>::min(),
        request.to_ms ? run_ns(*request.to_ms) : std::numeric_limits<int64_t>::max());
    if (cut.instants.empty() && !whole_evidence.instants.empty())
      return absl::InvalidArgumentError(absl::StrCat(
          "The evidence holds nothing between the two game times: its run lies from ",
          FormatTime(clock->Ms(whole_evidence.instants.front().pts_ns)),
          " to ",
          FormatTime(clock->Ms(whole_evidence.instants.back().pts_ns)),
          " of the game"));
    evidence = &cut;
  }
  // Of the play and the periods, what a list states. A list states each end to the nearest millisecond of
  // game time, and a stretch or a period whose two ends are one millisecond then is in none, as a shift of
  // which nothing is left is in none. The decoders are not given it either: to them it would be play, and a
  // period, like another, and the list would hold the shifts of a run whose play it does not state. A scan
  // writes none that short. A game time can cut one: where the run's origin is no whole millisecond, a solve
  // from the game time the list states for a whistle, or up to the one it states for a puck drop, can leave
  // a piece shorter than a millisecond of the play beside it, and of a period that ends or begins there.
  const auto unstated = [&](const auto& piece) { return clock->Ms(piece.end_ns) <= clock->Ms(piece.start_ns); };
  if (std::any_of(evidence->play.begin(), evidence->play.end(), unstated) ||
      std::any_of(evidence->periods.begin(), evidence->periods.end(), unstated)) {
    if (evidence != &cut)
      cut = whole_evidence;
    cut.play.erase(std::remove_if(cut.play.begin(), cut.play.end(), unstated), cut.play.end());
    cut.periods.erase(std::remove_if(cut.periods.begin(), cut.periods.end(), unstated), cut.periods.end());
    evidence = &cut;
  }
  const auto view = MakeSolverEvidence(*evidence);
  if (!view.ok())
    return view.status();

  SolveResult result;
  ShiftList& list = result.list;
  // A side nobody typed is solved with the numbers the evidence shows on the other colour.
  if (sides->home.empty != sides->away.empty) {
    SolverSide& open = sides->home.empty ? sides->home : sides->away;
    const SolverSide& typed = sides->home.empty ? sides->away : sides->home;
    const std::string typed_side = sides->home.empty ? "away" : "home";
    result.suggested_side = sides->home.empty ? "home" : "away";
    const auto suggestion = SuggestRoster(*view, settings.front, settings.suggest, &typed.team.skaters);
    if (!suggestion.ok())
      return suggestion.status();
    // Which colour is the other one is what the typed side's numbers say: the side that holds more of them
    // is the typed team's. Where neither does, a number on either colour may be one of the typed team's
    // own, and none is taken.
    if (suggestion->known_first)
      result.suggested = suggestion->sides[1];
    else
      result.colours_untold = !suggestion->sides[0].empty() || !suggestion->sides[1].empty();
    std::sort(
        result.suggested.begin(),
        result.suggested.end(),
        [](const SolverSuggestedNumber& a, const SolverSuggestedNumber& b) { return a.number < b.number; });
    for (const SolverSuggestedNumber& number : result.suggested)
      open.team.skaters.push_back(number.number);
    // A warning is 256 characters at most, and this one is 249.
    if (result.colours_untold)
      list.warnings.push_back(
          "the roster lists no player of " + result.suggested_side +
          ", and the evidence does not say which sweaters are " + typed_side + "'s: as many of " + typed_side +
          "'s skaters' numbers show again and again on the one colour as on the other. " + result.suggested_side +
          " has no player, and a number both sides wear cannot be placed");
    else
      list.warnings.push_back(
          result.suggested.empty() ? "the roster lists no player of " + result.suggested_side +
                  ", and the evidence shows no number often enough on the other sweaters to suggest one: " +
                  result.suggested_side + " has no player, and a number both sides wear cannot be placed"
                                   : "the roster lists no player of " + result.suggested_side + ": its " +
                  Counted(static_cast<int64_t>(result.suggested.size()), "number is", "numbers are") +
                  " what the evidence shows on the other sweaters, a goalie's among them as a skater's. A solve "
                  "with " +
                  result.suggested_side + " on the roster takes the roster's numbers instead");
  }
  SolverRoster teams;
  teams.a = sides->home.team;
  teams.b = sides->away.team;

  const auto solved = SolveShifts(*view, teams, settings, model, cancelled, told);
  if (!solved.ok())
    return solved.status();
  const SolverPaths& paths = solved->paths;
  const SolverVote& vote = solved->vote;
  const SolverFront& front = paths.front;
  result.seconds = vote.seconds;

  list.created_utc = request.created_utc;
  list.game_id = Stated(evidence->meta, evidence_key::kGameId);
  list.bounds = "stay";
  list.clock.origin_ns = clock->origin_ns;
  list.clock.origin_source = Stated(evidence->meta, evidence_key::kOriginSource);
  if (list.clock.origin_source.empty())
    list.clock.origin_source = "person";
  if (const auto period = StatedWhole(evidence->meta, evidence_key::kRunFramePeriodNs))
    list.clock.frame_rate = FrameRateOf(*period);
  list.clock.left_offset_ns = StatedWhole(evidence->meta, evidence_key::kOffsetLeftNs);
  list.clock.right_offset_ns = StatedWhole(evidence->meta, evidence_key::kOffsetRightNs);
  {
    // The cameras' starts as the run's launch wrote them, a chapter each.
    const std::string prefix = evidence_key::kSourceStartPrefix;
    json::Node starts = json::Node::Object();
    bool any = false;
    for (const auto& [key, value] : evidence->meta)
      if (key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0) {
        starts.Set(key.substr(prefix.size()).c_str(), json::Node::Text(value));
        any = true;
      }
    if (any)
      list.clock.input_start_times = starts;
    const std::string left = Stated(evidence->meta, evidence_key::kFirstChapterLeft);
    const std::string right = Stated(evidence->meta, evidence_key::kFirstChapterRight);
    if (!left.empty() && !right.empty())
      list.clock.first_chapters = {left, right};
  }

  list.source.kind = "detected";
  list.source.database = Stated(evidence->meta, evidence_key::kDatabaseName);
  list.source.run_id = Stated(evidence->meta, evidence_key::kRunId);
  list.source.sample_count = StatedWhole(evidence->meta, evidence_key::kRunSamples);
  if (const std::string archive = Stated(evidence->meta, evidence_key::kArchiveName); !archive.empty()) {
    ArchiveRecord record;
    record.name = archive;
    record.route = Stated(evidence->meta, evidence_key::kArchiveRoute);
    record.pairing = Stated(evidence->meta, evidence_key::kArchivePairing);
    record.frames = StatedWhole(evidence->meta, evidence_key::kArchiveFrames);
    record.size = StatedWhole(evidence->meta, evidence_key::kArchiveSize);
    record.start_time_ms = clock->origin_ns / kMillisecondNs;
    record.width = StatedWhole(evidence->meta, evidence_key::kArchiveWidth);
    record.height = StatedWhole(evidence->meta, evidence_key::kArchiveHeight);
    list.source.archive = record;
  }
  EvidenceRecord of_evidence;
  of_evidence.name = request.evidence_name;
  of_evidence.sha256 = request.evidence_sha256;
  of_evidence.looks = static_cast<int64_t>(whole_evidence.looks.size());
  list.source.evidence = of_evidence;
  Generator generator;
  generator.revision = kSolverVersion;
  generator.solver = model.id;
  generator.play_model = Stated(evidence->meta, evidence_key::kPlayModel);
  generator.scanner = ScannerNumber(Stated(evidence->meta, evidence_key::kScannerVersion));
  generator.parameters_sha256 = json::Sha256Hex(settings.text);
  generator.roster_sha256 = RosterSha256(roster);
  list.source.generator = generator;

  // The periods and the play as the solver was given them, each end to the nearest millisecond of game time.
  list.play_source = "telemetry";
  for (const EvidencePeriod& period : evidence->periods)
    list.periods.push_back({period.number, clock->Ms(period.start_ns), clock->Ms(period.end_ns)});
  list.play.emplace();
  for (const EvidenceStretch& stretch : evidence->play)
    list.play->push_back({clock->Ms(stretch.start_ns), clock->Ms(stretch.end_ns)});

  // The players. A shift does not begin before the run does, and where a solve was given two game times,
  // none reaches outside them: a decoder lets a stay begin in the stoppage before the first play it sees.
  const int64_t earliest = std::max(clock->Ms(clock->first_sample_ns), request.from_ms.value_or(0));
  const int64_t latest = request.to_ms.value_or(std::numeric_limits<int64_t>::max());
  // False for seconds of which nothing is left.
  const auto span = [&](int64_t start, int64_t end, int64_t* start_ms, int64_t* end_ms) {
    *start_ms = std::max(clock->SecondMs(start), earliest);
    *end_ms = std::min(clock->SecondMs(end), latest);
    return *end_ms > *start_ms;
  };
  const std::vector<std::vector<OwnLook>> own = OwnLooks(front, paths.skaters);
  std::array<TeamReport, 2> reports;
  std::array<int64_t, 2> skaters{}, read{};
  const auto player_of = [&](size_t i) {
    const SolverSkater& skater = paths.skaters[i];
    const SolverSide& side = skater.team == SolverTeam::kA ? sides->home : sides->away;
    Player player;
    player.side = SideName(skater.team);
    player.number = side.Spell(skater.number);
    for (const SolverVotedShift& voted : vote.shifts[i]) {
      Shift shift;
      if (!span(voted.start, voted.end, &shift.start_ms, &shift.end_ms))
        continue;
      shift.confidence = RoundDecimals(voted.confidence, 3);
      shift.inferred = voted.inferred();
      shift.reads = voted.reads;
      shift.votes = RoundDecimals(voted.votes, 3);
      shift.posterior = RoundDecimals(voted.posterior, 3);
      shift.best_look = BestLook(*evidence, own[i], voted, shift, *clock);
      result.inferred += shift.inferred;
      player.shifts.push_back(shift);
    }
    for (const SolverCandidate& found : vote.candidates[i]) {
      Candidate candidate;
      if (!span(found.start, found.end, &candidate.start_ms, &candidate.end_ms))
        continue;
      candidate.decoder = SolverDecoderName(found.decoder);
      candidate.confidence = RoundDecimals(found.confidence, 3);
      candidate.reads = found.reads;
      candidate.posterior = RoundDecimals(found.posterior, 3);
      player.candidates.push_back(candidate);
    }
    ++result.skaters;
    result.shifts += static_cast<int64_t>(player.shifts.size());
    result.candidates += static_cast<int64_t>(player.candidates.size());
    ++skaters[static_cast<size_t>(skater.team)];
    if (vote.never_read[i])
      reports[static_cast<size_t>(skater.team)].never_read.push_back(player.number);
    else
      ++read[static_cast<size_t>(skater.team)];
    return player;
  };
  for (const SolverTeam team : {SolverTeam::kA, SolverTeam::kB}) {
    const SolverSide& side = team == SolverTeam::kA ? sides->home : sides->away;
    const size_t t = static_cast<size_t>(team);
    // The side's skaters as the solver has them, which is the roster's order, the numbers it found beyond
    // the roster last; then the goalies, and the players whose sweaters show no number.
    for (size_t i = 0; i < paths.skaters.size(); ++i)
      if (paths.skaters[i].team == team)
        list.players.push_back(player_of(i));
    for (const int goalie : side.team.goalies) {
      Player player;
      player.side = SideName(team);
      player.number = side.Spell(goalie);
      player.role = "goalie";
      list.players.push_back(player);
    }
    for (const std::string& number : side.unreadable) {
      Player player;
      player.side = SideName(team);
      player.number = number;
      list.players.push_back(player);
    }
    TeamReport& report = reports[t];
    report.decided_by = front.fitted()
        ? "the colour of the sweaters, learnt in this game from the looks that read a number only one side's "
          "roster lists"
        : "the roster alone: too few looks read a number only one side's roster lists for the colours of the "
          "sweaters to be learnt";
    report.matched_numbers = read[t];
    if (front.fitted())
      report.sweater_rgb = SweaterRgb(front, team);
    for (const SolverDiscovery& discovery : paths.discovered) {
      if (discovery.team != team)
        continue;
      DiscoveredNumber found;
      found.number = side.Spell(discovery.number);
      found.looks = discovery.looks;
      found.segments = discovery.segments;
      found.explained = discovery.explained;
      report.discovered.push_back(found);
    }
    for (const int number : paths.replaced[t])
      report.replaced.push_back(side.Spell(number));
  }
  list.home = reports[0];
  list.away = reports[1];

  for (const SolverUnnamed& stretch : vote.unnamed) {
    UnnamedRow row;
    row.side = SideName(stretch.team);
    if (!span(stretch.start, stretch.end, &row.start_ms, &row.end_ms))
      continue;
    row.empty_places = stretch.slots;
    list.unnamed.push_back(row);
  }
  result.unnamed = static_cast<int64_t>(list.unnamed.size());

  // What a person has to know of this list, each one line. A list is a document, and a window and a page are
  // to show its warnings to a person who has no terminal; none does yet. So a warning says what is so and
  // names no command and no option. How a command answers one is the tool's to say (Solve.cpp).
  if (!front.fitted())
    list.warnings.push_back(
        "the two sides' sweaters could not be told apart by colour: too few looks read a number only one side's "
        "roster lists. A number both sides wear cannot be placed");
  for (const SolverTeam team : {SolverTeam::kA, SolverTeam::kB}) {
    const SolverSide& side = team == SolverTeam::kA ? sides->home : sides->away;
    if (!side.unreadable.empty())
      list.warnings.push_back(
          std::string(SideName(team)) + ": " +
          Counted(static_cast<int64_t>(side.unreadable.size()), "player wears", "players wear") +
          " no number a reader reads and " + (side.unreadable.size() == 1 ? "has" : "have") +
          " no shift here: only a person's correction gives one");
  }
  if (vote.decoders.size() < kSolverDecoders) {
    std::string had;
    for (const SolverDecoder decoder : vote.decoders)
      had += (had.empty() ? "" : ", ") + std::string(SolverDecoderName(decoder));
    // And why, which is one of two things or both. A decoder has a say where it has somebody to find and its
    // part of the evidence: decoders P and L a skater and an instant, decoder T somebody it is given, for
    // which a goalie will do, and play, tracks and looks. The solver is left without a skater only where it
    // was given none, by the roster or as a number suggested for a side nobody typed, and decoder T found
    // none beyond that; and an evidence without an instant has no look.
    std::string why;
    if (paths.skaters.empty())
      why = teams.a.goalies.empty() && teams.b.goalies.empty() ? "the roster gives the solver no skater and no goalie"
                                                               : "the roster gives the solver no skater";
    if (view->play.empty() || view->tracks() == 0 || view->looks() == 0)
      why += std::string(why.empty() ? "" : ", and ") + "the evidence holds no play, no tracked box or no look";
    list.warnings.push_back(
        "of the solver's three decoders " +
        (had.empty() ? std::string("none had a say") : "only these had a say: " + had) + ": " + why);
  }
  if (Stated(evidence->meta, evidence_key::kAllowedDrawnPicture) == "1")
    list.warnings.push_back(
        "the run drew into its own picture and was scanned on a person's word: a number that was drawn may have "
        "been read");
  if (Stated(evidence->meta, evidence_key::kPlayRateUnfitted) == "1")
    list.warnings.push_back(
        "the run's frame rate is one the play model was not fitted on: the play and the periods are less sure");
  if (Stated(evidence->meta, evidence_key::kDetectorBf16) == "1")
    list.warnings.push_back(
        "the run's detector was a BF16 engine, which boxes some bodies twice: the solver was measured to score "
        "lower on such a run");
  if (request.from_ms || request.to_ms)
    list.warnings.push_back(
        "solved between two game times a person gave: what the evidence holds outside them was left out");
  return result;
}

absl::StatusOr<std::string> FileSha256(const std::filesystem::path& file) {
  const int fd = ::open(file.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    const int error = errno;
    const std::string what = file.string() + ": " + std::strerror(error);
    return error == ENOENT ? absl::NotFoundError(what) : absl::UnknownError(what);
  }
  GChecksum* checksum = g_checksum_new(G_CHECKSUM_SHA256);
  std::vector<guchar> piece(size_t{1} << 20);
  absl::Status status;
  for (;;) {
    const ssize_t count = ::read(fd, piece.data(), piece.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0)
      status = absl::UnknownError(file.string() + " cannot be read: " + std::strerror(errno));
    if (count <= 0)
      break;
    g_checksum_update(checksum, piece.data(), count);
  }
  ::close(fd);
  const std::string text = g_checksum_get_string(checksum);
  g_checksum_free(checksum);
  if (!status.ok())
    return status;
  return text;
}

} // namespace hm::shifts
