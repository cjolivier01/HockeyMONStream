#include "hstream/src/libs/shifts/ShiftShown.h"

#include <ctime>
#include <utility>

#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftRefusal.h"
#include "hstream/src/libs/shifts/ShiftTime.h"

namespace hm::shifts {
namespace {
// A length in seconds and milliseconds: `12.000 s`.
std::string Seconds(int64_t ms) {
  return std::to_string(ms / 1000) + "." + std::to_string(1000 + ms % 1000).substr(1) + " s";
}
} // namespace

std::string NowUtc() {
  const std::time_t now = std::time(nullptr);
  struct tm parts {};
  char text[32] = "";
  if (::gmtime_r(&now, &parts))
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
  return text;
}

absl::StatusOr<std::string> GameIdOf(const std::filesystem::path& game, const std::optional<std::string>& stated) {
  // A game is its directory, and its id the directory's name unless the command says otherwise.
  const std::filesystem::path normal = game.lexically_normal();
  const std::string id =
      stated.value_or((normal.filename().empty() ? normal.parent_path().filename() : normal.filename()).string());
  if (id.empty() || id == "." || id == "..")
    return absl::InvalidArgumentError("the game's id cannot be read from its directory: give --game-id");
  return id;
}

absl::StatusOr<std::chrono::milliseconds> AdmissionPatience(const baseline_config::BaselineConfig& baseline) {
  int64_t interval = 0;
  bool usable = false;
  try {
    const YAML::Node workflow = baseline.values["workflow"];
    const YAML::Node node = workflow.IsMap() ? workflow["poll_interval_ms"] : YAML::Node(YAML::NodeType::Undefined);
    if (node.IsDefined() && node.IsScalar()) {
      const std::string& text = node.Scalar();
      usable = !text.empty() && text.size() <= 5;
      for (const char digit : text) {
        usable = usable && digit >= '0' && digit <= '9';
        interval = interval * 10 + (digit - '0');
      }
    }
  } catch (const YAML::Exception&) {
    usable = false;
  }
  if (!usable || interval < 1 || interval > 60000)
    return absl::InvalidArgumentError(
        "workflow.poll_interval_ms of the baseline (" + baseline.path.string() +
        ") must be a whole number of milliseconds from 1 to 60000");
  return std::chrono::milliseconds(interval);
}

absl::StatusOr<ShiftSettings> ReadShiftSettings(const baseline_config::BaselineConfig& baseline, bool writes) {
  ShiftSettings settings;
  absl::Status fault;
  if (const auto video = ResolveVideoSettings(baseline.values); video.ok())
    settings.video = *video;
  else
    fault = video.status();
  if (const auto correct = ResolveCorrectionSettings(baseline.values); correct.ok())
    settings.correct = *correct;
  else if (fault.ok())
    fault = correct.status();
  if (const auto review = ResolveReviewSettings(baseline.values); review.ok())
    settings.review = *review;
  else if (fault.ok())
    fault = review.status();
  if (!fault.ok())
    return ConfigurationFault(
        absl::Status(fault.code(), std::string(fault.message()) + " (the baseline is " + baseline.path.string() + ")"));
  if (writes) {
    const auto patience = AdmissionPatience(baseline);
    if (!patience.ok())
      return ConfigurationFault(patience.status());
    settings.patience = *patience;
  }
  return settings;
}

absl::StatusOr<ShiftSettings> ReadShiftSettings(bool writes) {
  const auto baseline = baseline_config::load();
  if (!baseline.ok())
    return ConfigurationFault(baseline.status());
  return ReadShiftSettings(*baseline, writes);
}

absl::StatusOr<ShownList> OpenShownList(
    const std::filesystem::path& game,
    const std::string& named,
    const std::optional<int64_t>& run,
    const CorrectionSettings& correct) {
  ShownList shown;
  const auto chosen = ChooseList(game, named, run);
  if (!chosen.ok())
    return chosen.status();
  shown.chosen = *chosen;
  // As `ReadShiftList` reads a list, with the hash of the bytes that were read.
  const std::filesystem::path list_file = ListPath(game, chosen->name);
  const auto text = json::ReadFile(list_file, kMaximumShiftListBytes, "a shift list");
  if (!text.ok())
    return text.status();
  auto list = ParseShiftList(*text);
  if (!list.ok())
    return absl::Status(list.status().code(), list_file.string() + ": " + std::string(list.status().message()));
  shown.list = std::move(*list);
  shown.list_sha256 = json::Sha256Hex(*text);
  auto corrections = LoadCorrections(CorrectionsPath(game));
  if (!corrections.ok())
    return corrections.status();
  shown.corrections = std::move(*corrections);
  if (!shown.corrections.sha256.empty()) {
    bool compared = false;
    if (const absl::Status clock = CheckSameClock(shown.corrections.corrections.clock, shown.list.clock, &compared);
        !clock.ok())
      return clock;
    if (!compared)
      shown.notes.push_back(
          "the game's corrections and the list " + chosen->name +
          " state nothing of their clocks that can be compared: that they are on one clock is taken on trust");
  }
  shown.effective = EffectiveShifts(shown.list, shown.corrections.corrections, correct);
  return shown;
}

ShownTimes TimesOf(const ShiftList& list) {
  if (list.clock.origin_ns && list.source.archive)
    return {*list.clock.origin_ns / 1'000'000, "times are positions in " + list.source.archive->name};
  return {0, "times are game time"};
}

const Period* FirstPeriodOverlapped(const ShiftList& list, int64_t start_ms, int64_t end_ms) {
  for (const Period& period : list.periods)
    if (period.start_ms < end_ms && period.end_ms > start_ms)
      return &period;
  return nullptr;
}

const char* VideoStateName(VideoState state) {
  switch (state) {
    case VideoState::kCurrent:
      return "current";
    case VideoState::kOutOfDate:
      return "out of date";
    case VideoState::kNotChecked:
      return "not checked";
    case VideoState::kNone:
      break;
  }
  return "none";
}

VideoStates::VideoStates(std::filesystem::path game, std::string list, const ShiftSettings& settings)
    : game_(std::move(game)), list_(std::move(list)), settings_(settings) {
  // The game's id is its directory's name, as for `video` without --game-id.
  if (const auto id = GameIdOf(game_, std::nullopt); id.ok())
    game_id_ = *id;
}

std::optional<bool> VideoStates::Current(const PublishedVideo& video, const EffectiveList& effective) {
  const std::string& archive = video.sidecar.archive_name;
  auto found = sources_.find(archive);
  if (found == sources_.end()) {
    // As `video` asks for it, with the archive named: the kinds of archive are not chosen among, and the list
    // is read with the caller's corrections below, not with the source's own.
    VideoSourceRequest request;
    request.game = game_;
    request.game_id = game_id_;
    request.list = list_;
    request.archive = archive;
    request.review = settings_.review;
    auto source = game_id_.empty()
        ? absl::StatusOr<VideoSource>(absl::InvalidArgumentError(
              "the game's id cannot be read from its directory, and the archives are named by it"))
        : OpenVideoSource(request);
    if (!source.ok())
      unchecked_.push_back(
          "whether the videos cut from " + archive +
          " are current is not checked: " + std::string(source.status().message()));
    found =
        sources_.emplace(archive, source.ok() ? std::optional<VideoSource>(std::move(*source)) : std::nullopt).first;
  }
  if (!found->second)
    return std::nullopt;
  // The list as the caller has it, which a command that is about to save knows before the file does.
  found->second->effective = effective;
  return IsCurrentCut(*found->second, video.sidecar, settings_.video);
}

VideoState VideoStates::StateOf(const PublishedVideo* video, const EffectiveList& effective) {
  if (!video)
    return VideoState::kNone;
  const std::optional<bool> current = Current(*video, effective);
  return !current ? VideoState::kNotChecked : *current ? VideoState::kCurrent : VideoState::kOutOfDate;
}

const char* VideoStateWord(const std::optional<bool>& current) {
  return !current ? "not checked" : *current ? "current" : "out of date";
}

const PublishedVideo* NewestVideo(
    const std::vector<PublishedVideo>& videos,
    const EffectivePlayer& player,
    const std::string& archive) {
  const PublishedVideo* newest = nullptr;
  for (const PublishedVideo& video : videos)
    if (video.present && video.sidecar.side == player.side && video.sidecar.number == player.number &&
        video.sidecar.form != "review" && (archive.empty() || video.sidecar.archive_name == archive))
      newest = &video;
  return newest;
}

absl::StatusOr<std::vector<PlayerKey>> OwnTeam(const LoadedRoster& roster) {
  if (roster.sha256.empty())
    return Refused(
        Refusal::kNoRoster,
        absl::NotFoundError(
            "the game has no roster, which says whose videos --own cuts: `hstream-shifts roster GAME --set SIDE=LIST "
            "--own SIDE` types one"));
  if (roster.roster.own.empty())
    return Refused(
        Refusal::kNoRoster,
        absl::NotFoundError(
            "the game's roster does not say which side is the owner's: `hstream-shifts roster GAME --own SIDE` "
            "does"));
  std::vector<PlayerKey> players;
  for (const RosterPlayer& player : roster.roster.side(roster.roster.own))
    if (player.dressed && !player.goalie)
      players.push_back({roster.roster.own, player.number});
  if (players.empty())
    return Refused(
        Refusal::kNoRoster,
        absl::NotFoundError("the game's roster lists no dressed skater of its own side, " + roster.roster.own));
  return players;
}

absl::StatusOr<std::vector<PlayerKey>> TeamOf(
    const EffectiveList& effective,
    const std::string& side,
    const std::string& list_name) {
  std::vector<PlayerKey> players;
  for (const EffectivePlayer& player : effective.players)
    if (player.side == side && player.role != "goalie" && !player.shifts.empty())
      players.push_back({player.side, player.number});
  if (players.empty())
    return absl::NotFoundError("the list " + list_name + " holds no shift of a " + side + " player");
  return players;
}

UnnamedTime UnnamedTimeOf(const ShiftList& list, const std::string& side) {
  UnnamedTime of_side{side};
  std::vector<Span> spans;
  for (const UnnamedRow& row : list.unnamed)
    if (row.side == side) {
      ++of_side.stretches;
      spans.push_back({row.start_ms, row.end_ms});
    }
  // Two empty places at one time are two stretches and one time.
  of_side.length_ms = CoveredMilliseconds(spans);
  return of_side;
}

std::vector<UnnamedTime> UnnamedTimes(const ShiftList& list) {
  std::vector<UnnamedTime> unnamed;
  for (const char* side : {"home", "away", ""}) {
    const UnnamedTime of_side = UnnamedTimeOf(list, side);
    if (of_side.stretches)
      unnamed.push_back(of_side);
  }
  return unnamed;
}

std::optional<double> UnnamedPercentOfPlay(const ShiftList& list, const UnnamedTime& unnamed) {
  const int64_t play = list.play ? CoveredMilliseconds(*list.play) : 0;
  if (play > 0)
    return 100.0 * static_cast<double>(unnamed.length_ms) / static_cast<double>(play);
  return std::nullopt;
}

std::string PlayerName(const PlayerKey& player) {
  return player.side + ":" + player.number;
}
std::string PlayerName(const EffectivePlayer& player) {
  return player.side + ":" + player.number;
}

std::string Counted(size_t count, const char* one, const char* many) {
  return std::to_string(count) + " " + (count == 1 ? one : many);
}

std::string PlayerWords(const PlayerSummary& summary, const ShiftList& list, bool goalie) {
  std::string words = goalie ? "goalie, " : "";
  if (summary.shifts == 0) {
    words += "no shifts";
  } else {
    // On the ice and in play are two lengths under two names: a stay holds the stoppages inside it.
    words += Counted(summary.shifts, "shift", "shifts") + (list.bounds == "stay" ? ", on ice " : ", clips ") +
        FormatTime(summary.on_ice_ms);
    if (list.play)
      words += ", in play " + FormatTime(summary.in_play_ms);
    // How much of his time lies in shifts his own number supports, where not all of it does: a player the
    // reader cannot see is shown as that, with his guesses counted.
    // The share is rounded down, so that it never reads 100% where a shift has no read.
    if (summary.read_ms < summary.on_ice_ms)
      words += ", read " + std::to_string(100 * summary.read_ms / summary.on_ice_ms) + "%";
    if (summary.unread > 0)
      words += ", " + std::to_string(summary.unread) + " without a read";
    if (summary.in_video != summary.shifts) {
      std::string why;
      if (summary.uncertain > 0)
        why += std::to_string(summary.uncertain) + " uncertain";
      if (summary.dropped > 0)
        why += (why.empty() ? "" : ", ") + std::to_string(summary.dropped) + " dropped";
      words += ", video holds " + std::to_string(summary.in_video) + ": " + why;
    }
    if (summary.to_review > 0)
      words += ", " + std::to_string(summary.to_review) + " to review";
  }
  if (summary.candidates > 0)
    words += ", " + Counted(summary.candidates, "candidate", "candidates");
  return words;
}

std::vector<std::string> CheckSentences(const ListChecks& checks, const ShiftList& list, const ShownTimes& times) {
  std::vector<std::string> lines;
  if (!checks.asserted_archive.empty())
    lines.push_back(
        "the archive " + checks.asserted_archive + " was paired with the run on a person's word, not by its name");
  if (checks.roster_changed)
    lines.push_back("the roster's numbers changed since this list was made with them");
  // Whether the list is old, where that was asked. A list that does not record what made it says nothing.
  if (checks.made_with.solver == MadeWith::kOther)
    lines.push_back("this list was solved by another version of the solver than this one: solved now, it may differ");
  if (checks.made_with.settings == MadeWith::kOther)
    lines.push_back("the solver's settings changed since this list was solved with them");
  if (checks.made_with.scanner == MadeWith::kOther)
    lines.push_back(
        "this list's evidence was read by another version of the scan than this one: scanned now, it may differ");
  if (checks.made_with.evidence == MadeWith::kOther)
    lines.push_back("the game's evidence is not the one this list was solved from: it was scanned anew since");
  for (const PlayerKey& player : checks.without_shift)
    lines.push_back(PlayerName(player) + " is on the roster and has no shift");
  for (const PlayerKey& player : checks.not_dressed_with_shift)
    lines.push_back(PlayerName(player) + " is on the roster as not dressed and has a shift");
  for (const PlayerKey& player : checks.not_on_roster)
    lines.push_back(PlayerName(player) + " has a shift and is not on the roster");
  for (const ListChecks::Crowded& crowded : checks.crowded)
    lines.push_back(
        crowded.side + ": more than " + std::to_string(kSkatersOnTheIce) + " skaters named in " +
        Counted(crowded.stretches, "stretch", "stretches") + (list.play ? " of play, " : ", ") +
        FormatTime(crowded.total_ms) + " in all; the longest from " +
        FormatTime(crowded.longest.start_ms - times.origin_ms) + " to " +
        FormatTime(crowded.longest.end_ms - times.origin_ms) + "; " + std::to_string(crowded.most) + " at most");
  for (const ListChecks::BackSoon& back : checks.back_soon)
    lines.push_back(
        PlayerName(back.player) + ": shifts " + std::to_string(back.first) + " and " + std::to_string(back.second) +
        " are " + Seconds(back.gap_ms) + " apart");
  for (const ListChecks::LongShift& longest : checks.long_shifts)
    lines.push_back(
        PlayerName(longest.player) + ": shift " + std::to_string(longest.shift) + " lasts " +
        FormatTime(longest.length_ms));
  return lines;
}

} // namespace hm::shifts
