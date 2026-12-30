// What `list` and `correct` share: a game's list with its corrections applied, the settings both read and the
// words both say of a player.
#include "src/apps/hstream-shifts/Shown.h"

#include <iostream>
#include <utility>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "src/apps/hstream-shifts/Commands.h"

namespace hm::shifts_tool {

std::optional<ShiftSettings> ReadShiftSettings(const std::string& command, bool writes) {
  const auto say = [&](const std::string& text) { std::cerr << "hstream-shifts " + command + ": " + text + "\n"; };
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    say(std::string(baseline.status().message()));
    return std::nullopt;
  }
  ShiftSettings settings;
  absl::Status fault;
  if (const auto video = shifts::ResolveVideoSettings(baseline->values); video.ok())
    settings.video = *video;
  else
    fault = video.status();
  if (const auto correct = shifts::ResolveCorrectionSettings(baseline->values); correct.ok())
    settings.correct = *correct;
  else if (fault.ok())
    fault = correct.status();
  if (const auto review = shifts::ResolveReviewSettings(baseline->values); review.ok())
    settings.review = *review;
  else if (fault.ok())
    fault = review.status();
  if (!fault.ok()) {
    say(std::string(fault.message()) + " (the baseline is " + baseline->path.string() + ")");
    return std::nullopt;
  }
  if (writes) {
    std::string said;
    const auto patience = AdmissionPatience(*baseline, &said);
    if (!patience) {
      say(said);
      return std::nullopt;
    }
    settings.patience = *patience;
  }
  return settings;
}

absl::StatusOr<ShownList> OpenShownList(
    const std::filesystem::path& game,
    const std::string& named,
    const std::optional<int64_t>& run,
    const shifts::CorrectionSettings& correct) {
  ShownList shown;
  const auto chosen = shifts::ChooseList(game, named, run);
  if (!chosen.ok())
    return chosen.status();
  shown.chosen = *chosen;
  auto list = shifts::ReadShiftList(shifts::ListPath(game, chosen->name));
  if (!list.ok())
    return list.status();
  shown.list = std::move(*list);
  auto corrections = shifts::LoadCorrections(shifts::CorrectionsPath(game));
  if (!corrections.ok())
    return corrections.status();
  shown.corrections = std::move(*corrections);
  if (!shown.corrections.sha256.empty()) {
    bool compared = false;
    if (const absl::Status clock =
            shifts::CheckSameClock(shown.corrections.corrections.clock, shown.list.clock, &compared);
        !clock.ok())
      return clock;
    if (!compared)
      shown.notes.push_back(
          "the game's corrections and the list " + chosen->name +
          " state nothing of their clocks that can be compared: that they are on one clock is taken on trust");
  }
  shown.effective = shifts::EffectiveShifts(shown.list, shown.corrections.corrections, correct);
  return shown;
}

VideoStates::VideoStates(std::filesystem::path game, std::string list, const ShiftSettings& settings)
    : game_(std::move(game)), list_(std::move(list)), settings_(settings) {
  // The game's id is its directory's name, as for `video` without --game-id.
  try {
    game_id_ = GameIdOf(game_, std::nullopt);
  } catch (const UsageError&) {
    game_id_.clear();
  }
}

std::optional<bool> VideoStates::Current(const shifts::PublishedVideo& video, const shifts::EffectiveList& effective) {
  const std::string& archive = video.sidecar.archive_name;
  auto found = sources_.find(archive);
  if (found == sources_.end()) {
    // As `video` asks for it, with the archive named: the kinds of archive are not chosen among, and the list
    // is read with the caller's corrections below, not with the source's own.
    shifts::VideoSourceRequest request;
    request.game = game_;
    request.game_id = game_id_;
    request.list = list_;
    request.archive = archive;
    request.review = settings_.review;
    auto source = game_id_.empty()
        ? absl::StatusOr<shifts::VideoSource>(absl::InvalidArgumentError(
              "the game's id cannot be read from its directory, and the archives are named by it"))
        : shifts::OpenVideoSource(request);
    if (!source.ok())
      unchecked_.push_back(
          "whether the videos cut from " + archive +
          " are current is not checked: " + std::string(source.status().message()));
    found =
        sources_.emplace(archive, source.ok() ? std::optional<shifts::VideoSource>(std::move(*source)) : std::nullopt)
            .first;
  }
  if (!found->second)
    return std::nullopt;
  // The list as the caller has it, which a command that is about to save knows before the file does.
  found->second->effective = effective;
  return shifts::IsCurrentCut(*found->second, video.sidecar, settings_.video);
}

const char* VideoStateWord(const std::optional<bool>& current) {
  return !current ? "not checked" : *current ? "current" : "out of date";
}

std::string PlayerName(const shifts::PlayerKey& player) {
  return player.side + ":" + player.number;
}
std::string PlayerName(const shifts::EffectivePlayer& player) {
  return player.side + ":" + player.number;
}

std::string Counted(size_t count, const char* one, const char* many) {
  return std::to_string(count) + " " + (count == 1 ? one : many);
}

std::string PlayerWords(const shifts::PlayerSummary& summary, const shifts::ShiftList& list, bool goalie) {
  std::string words = goalie ? "goalie, " : "";
  if (summary.shifts == 0) {
    words += "no shifts";
  } else {
    // On the ice and in play are two lengths under two names: a stay holds the stoppages inside it.
    words += Counted(summary.shifts, "shift", "shifts") + (list.bounds == "stay" ? ", on ice " : ", clips ") +
        shifts::FormatTime(summary.on_ice_ms);
    if (list.play)
      words += ", in play " + shifts::FormatTime(summary.in_play_ms);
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

} // namespace hm::shifts_tool
