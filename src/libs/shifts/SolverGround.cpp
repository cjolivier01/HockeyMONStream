#include "hstream/src/libs/shifts/SolverGround.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <system_error>

#include "absl/strings/match.h"
#include "absl/strings/str_cat.h"

namespace hm::shifts {
namespace {

double Seconds(int64_t ns) {
  return static_cast<double>(ns) / 1e9;
}

bool Earlier(const SolverSpan& a, const SolverSpan& b) {
  return a.start < b.start || (a.start == b.start && a.end < b.end);
}

// A number worn twice in one list counts where it stands first.
std::vector<int> Once(const std::vector<int>& numbers) {
  std::vector<int> once;
  for (const int number : numbers)
    if (std::find(once.begin(), once.end(), number) == once.end())
      once.push_back(number);
  return once;
}

absl::Status AddTeam(SolverTeam team, const SolverRosterTeam& listed, std::vector<SolverIdentity>* identities) {
  for (const auto* numbers : {&listed.skaters, &listed.goalies})
    for (const int number : *numbers)
      if (number < 0 || number > 99)
        return absl::InvalidArgumentError(absl::StrCat(
            "The roster's team ",
            std::string(1, SolverTeamName(team)),
            " lists ",
            number,
            ": a number worn is 0 to 99"));
  const std::vector<int> goalies = Once(listed.goalies);
  for (const int number : Once(listed.skaters))
    if (std::find(goalies.begin(), goalies.end(), number) == goalies.end())
      identities->push_back({team, number, false});
  for (const int number : goalies)
    identities->push_back({team, number, true});
  return absl::OkStatus();
}

// Orders a look and an instant with a place among the instant's looks, as the looks are ordered.
struct LookBefore {
  using Place = std::pair<int64_t, int64_t>;
  bool operator()(const EvidenceLook& look, const Place& place) const {
    return Place(look.k, look.ordinal) < place;
  }
  bool operator()(const Place& place, const EvidenceLook& look) const {
    return place < Place(look.k, look.ordinal);
  }
};

// The names the meta rows declare under a prefix: `reader.stock` declares stock.
void Declared(const EvidenceMeta& meta, std::string_view prefix, std::set<std::string>* names) {
  for (const auto& row : meta)
    if (absl::StartsWith(row.first, prefix) && row.first.size() > prefix.size())
      names->insert(row.first.substr(prefix.size()));
}

} // namespace

absl::Status SolverStopped() {
  return absl::CancelledError("The solve was stopped");
}

double RoundHalfEven(double value) {
  const double below = std::floor(value);
  const double part = value - below;
  if (part < 0.5)
    return below;
  if (part > 0.5)
    return below + 1;
  return std::fmod(below, 2.0) == 0 ? below : below + 1;
}

double RoundDecimals(double value, int digits) {
  // A double in fixed notation has at most 309 digits before its point. What is no number is written and
  // read back as what it is.
  char text[512];
  const auto written = std::to_chars(text, text + sizeof text, value, std::chars_format::fixed, digits);
  if (written.ec != std::errc())
    return value;
  double rounded = value;
  std::from_chars(text, written.ptr, rounded);
  return rounded;
}

size_t FirstMaximum(const double* values, size_t count) {
  size_t best = 0;
  for (size_t i = 1; i < count; ++i)
    if (values[i] > values[best])
      best = i;
  return best;
}

bool IsTwoDigitNumber(int number) {
  return number >= 11 && number <= 99;
}

bool IsWeakNumber(int number) {
  return number >= 0 && number <= 10;
}

std::optional<SolverText> SolverText::Of(std::string_view digits) {
  if (digits.size() > 2)
    return std::nullopt;
  int value = 0;
  for (const char digit : digits) {
    if (digit < '0' || digit > '9')
      return std::nullopt;
    value = value * 10 + (digit - '0');
  }
  return SolverText(static_cast<int16_t>(static_cast<int>(digits.size()) * 100 + value));
}

std::string SolverText::str() const {
  std::string text;
  if (length() == 2)
    text.push_back(static_cast<char>('0' + value() / 10));
  if (length() >= 1)
    text.push_back(static_cast<char>('0' + value() % 10));
  return text;
}

SolverClock::SolverClock(std::vector<SolverSpan> play) : play_(std::move(play)) {
  std::stable_sort(play_.begin(), play_.end(), Earlier);
  double total = 0.0;
  before_.push_back(total);
  for (const auto& stretch : play_)
    before_.push_back(total += stretch.end - stretch.start);
}

SolverClock::Place SolverClock::Where(double t) const {
  // The stretches that have started by `t`, less one.
  const auto after =
      std::upper_bound(play_.begin(), play_.end(), t, [](double time, const SolverSpan& s) { return time < s.start; });
  Place place;
  place.stretch = static_cast<int64_t>(after - play_.begin()) - 1;
  place.inside = place.stretch >= 0 && t <= play_[static_cast<size_t>(place.stretch)].end;
  return place;
}

double SolverClock::Played(double t) const {
  const int64_t i = Where(t).stretch;
  if (i < 0)
    return 0.0;
  const SolverSpan& stretch = play_[static_cast<size_t>(i)];
  // The stretch has started, so `t - start` is no less than nothing.
  return before_[static_cast<size_t>(i)] + std::min(t - stretch.start, stretch.end - stretch.start);
}

int64_t SolverSeconds(const std::vector<double>& instant_t) {
  if (instant_t.empty())
    return 1;
  return static_cast<int64_t>(std::ceil(instant_t.back())) + 1;
}

std::pair<int64_t, int64_t> SecondsCovered(double start, double end, int64_t seconds) {
  const double first = std::max(0.0, std::ceil(start - 0.5));
  const double past = std::min(static_cast<double>(seconds), std::ceil(end - 0.5));
  if (!(past > first))
    return {0, 0};
  return {static_cast<int64_t>(first), static_cast<int64_t>(past)};
}

std::vector<bool> SecondsMask(const std::vector<SolverSpan>& intervals, int64_t seconds) {
  std::vector<bool> mask(static_cast<size_t>(std::max<int64_t>(seconds, 0)), false);
  for (const auto& interval : intervals) {
    const auto covered = SecondsCovered(interval.start, interval.end, seconds);
    std::fill(mask.begin() + covered.first, mask.begin() + covered.second, true);
  }
  return mask;
}

std::vector<bool> PlaySeconds(const std::vector<SolverSpan>& play, int64_t seconds) {
  std::vector<bool> mask(static_cast<size_t>(std::max<int64_t>(seconds, 0)), false);
  for (const auto& stretch : play) {
    const double first = std::max(0.0, RoundHalfEven(stretch.start));
    const double past = std::min(static_cast<double>(seconds), RoundHalfEven(stretch.end));
    if (past > first)
      std::fill(mask.begin() + static_cast<int64_t>(first), mask.begin() + static_cast<int64_t>(past), true);
  }
  return mask;
}

char SolverTeamName(SolverTeam team) {
  return team == SolverTeam::kA ? 'A' : 'B';
}

absl::StatusOr<std::vector<SolverIdentity>> SolverIdentities(const SolverRoster& roster) {
  // F1.
  std::vector<SolverIdentity> identities;
  if (const auto status = AddTeam(SolverTeam::kA, roster.a, &identities); !status.ok())
    return status;
  if (const auto status = AddTeam(SolverTeam::kB, roster.b, &identities); !status.ok())
    return status;
  return identities;
}

const SolverBandReads* SolverEvidence::Reads(std::string_view reader, std::string_view band) const {
  for (const auto& column : reads)
    if (column.reader == reader && column.band == band)
      return &column;
  return nullptr;
}

absl::StatusOr<SolverEvidence> MakeSolverEvidence(const Evidence& evidence) {
  SolverEvidence view;

  const size_t instants = evidence.instants.size();
  for (size_t i = 0; i < instants; ++i) {
    const auto& instant = evidence.instants[i];
    if (instant.k != static_cast<int64_t>(i))
      return absl::InvalidArgumentError(absl::StrCat("Instant ", i, " of the evidence is numbered ", instant.k));
    const double t = Seconds(instant.pts_ns);
    if (i > 0 && t < view.instant_t.back())
      return absl::InvalidArgumentError(absl::StrCat("Instant ", i, " of the evidence lies before instant ", i - 1));
    view.instant_t.push_back(t);
  }

  const size_t looks = evidence.looks.size();
  for (size_t i = 0; i < looks; ++i) {
    const auto& look = evidence.looks[i];
    if (look.k < 0 || look.k >= static_cast<int64_t>(instants))
      return absl::InvalidArgumentError(absl::StrCat("Look ", i, " of the evidence is of no instant"));
    if (i > 0) {
      const auto& before = evidence.looks[i - 1];
      if (look.k < before.k || (look.k == before.k && look.ordinal <= before.ordinal))
        return absl::InvalidArgumentError(absl::StrCat("Look ", i, " of the evidence is out of order"));
    }
    view.look_instant.push_back(look.k);
    view.look_t.push_back(view.instant_t[static_cast<size_t>(look.k)]);
    view.look_track.push_back(look.track_id);
    view.look_in_source.push_back(look.in_source);
    view.look_colour.insert(view.look_colour.end(), look.colour.begin(), look.colour.end());
  }

  std::set<std::string> readers, bands;
  Declared(evidence.meta, evidence_key::kReaderPrefix, &readers);
  Declared(evidence.meta, evidence_key::kBandPrefix, &bands);
  struct Column {
    SolverBandReads reads;
    std::vector<bool> has;
  };
  std::map<std::pair<std::string, std::string>, Column> columns;
  for (size_t i = 0; i < evidence.reads.size(); ++i) {
    const auto& read = evidence.reads[i];
    // The look of the read's instant and place: the looks stand in the order of both.
    const auto found = std::equal_range(
        evidence.looks.begin(), evidence.looks.end(), LookBefore::Place(read.k, read.ordinal), LookBefore());
    if (found.first == found.second)
      return absl::InvalidArgumentError(absl::StrCat("Read ", i, " of the evidence is of no look"));
    const size_t at = static_cast<size_t>(found.first - evidence.looks.begin());
    const auto text = SolverText::Of(read.text);
    if (!text)
      return absl::InvalidArgumentError(
          absl::StrCat("Read ", i, " of the evidence: its text is not one or two digits"));
    readers.insert(read.reader);
    bands.insert(read.band);
    Column& column = columns[{read.reader, read.band}];
    if (column.has.empty()) {
      column.reads.reader = read.reader;
      column.reads.band = read.band;
      column.reads.text.assign(looks, SolverText());
      column.reads.confidence.assign(looks, 0.0);
      column.has.assign(looks, false);
    }
    if (column.has[at])
      return absl::InvalidArgumentError(
          absl::StrCat("Read ", i, " of the evidence is a second read of one look by one reader in one band"));
    column.has[at] = true;
    // What the run drew into its own picture is no number on a sweater.
    if (read.overlay)
      continue;
    column.reads.text[at] = *text;
    column.reads.confidence[at] = read.confidence;
  }
  for (auto& column : columns)
    view.reads.push_back(std::move(column.second.reads));
  view.readers.assign(readers.begin(), readers.end());
  view.bands.assign(bands.begin(), bands.end());

  for (size_t i = 0; i < evidence.tracks10.size(); ++i) {
    const auto& row = evidence.tracks10[i];
    if (i > 0 && row.sample_id < evidence.tracks10[i - 1].sample_id)
      return absl::InvalidArgumentError(
          absl::StrCat("Row ", i, " of the ten-a-second tracks is of a sample before row ", i - 1, "'s"));
    // Decoder T takes an id's rows as they stand here and searches them by their times: no time goes back.
    const double t = Seconds(row.pts_ns);
    if (i > 0 && t < view.track_t.back())
      return absl::InvalidArgumentError(absl::StrCat("Row ", i, " of the ten-a-second tracks lies before row ", i - 1));
    view.track_sample.push_back(row.sample_id);
    view.track_t.push_back(t);
    view.track_id.push_back(row.track_id);
    view.track_box.push_back({row.left, row.top, row.width, row.height});
  }

  for (const auto& stretch : evidence.play)
    view.play.push_back({Seconds(stretch.start_ns), Seconds(stretch.end_ns)});
  std::stable_sort(view.play.begin(), view.play.end(), Earlier);
  for (const auto& period : evidence.periods)
    view.periods.push_back({Seconds(period.start_ns), Seconds(period.end_ns)});
  std::stable_sort(view.periods.begin(), view.periods.end(), Earlier);
  view.clock = SolverClock(view.play);
  return view;
}

} // namespace hm::shifts
