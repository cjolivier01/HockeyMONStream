// hstream-shifts video: one MP4 a player, the clips of his shifts in a list of the game, copied out of an
// archive of the game into GAME/shifts/ without decoding.
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftSettings.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "src/apps/hstream-shifts/Commands.h"
#include "src/apps/hstream-shifts/Progress.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;
// How often a player's plan is made again because the game's documents changed under it.
constexpr int kMaximumPlans = 4;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts video: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? "stopped; the video in work was not written" : std::string(status.message()));
  return ExitStatusOf(status);
}

std::string Count(size_t count, const char* one, const char* many) {
  return std::to_string(count) + " " + (count == 1 ? one : many);
}

std::string Name(const shifts::PlayerKey& player) {
  return player.side + ":" + player.number;
}

// How many of a player's shifts a video holds, and why the others are left out.
std::string Held(const shifts::PlayerVideoPlan& plan, shifts::Inclusion inclusion) {
  const shifts::ClipPlan& clips = plan.clips;
  const size_t shown_candidates = plan.sidecar.candidates.size();
  std::string text = Name(plan.player) + ": " + std::to_string(clips.clips.size() - shown_candidates) + " of " +
      Count(clips.shifts, "shift", "shifts");
  // A review file shows the player's open candidates beside his shifts.
  if (clips.candidates > 0)
    text += " and " + std::to_string(shown_candidates) + " of " + Count(clips.candidates, "candidate", "candidates");
  std::string why;
  const auto add = [&](size_t count, const std::string& what) {
    if (count > 0)
      why += (why.empty() ? "" : ", ") + std::to_string(count) + " " + what;
  };
  add(clips.not_taken, inclusion == shifts::Inclusion::kUncertain ? "not for review" : "left out as uncertain");
  add(clips.dropped, "dropped");
  add(clips.outside, "outside the archive");
  add(plan.unstartable, "with no picture in the archive that a cut can begin on");
  return why.empty() ? text : text + ": " + why;
}

// A length in seconds and milliseconds: 2.070.
std::string Seconds(int64_t ms) {
  return std::to_string(ms / 1000) + "." + std::to_string(1000 + ms % 1000).substr(1);
}

// What a video is: its length, its ranges, its bytes, and how early its ranges begin. A cut begins on the IDR
// picture before what was asked, so a video of an archive whose IDR pictures are far apart is longer than its
// clips, and this is where a person sees it.
std::string Size(const shifts::PlayerVideoPlan& plan) {
  int64_t early = 0, most = 0;
  for (size_t i = 0; i < plan.asked.size(); ++i) {
    const int64_t by = std::max<int64_t>(0, plan.asked[i].start_ms - plan.sidecar.ranges[i].start_ms);
    early += by;
    most = std::max(most, by);
  }
  return shifts::FormatTime(plan.sidecar.duration_ms) + " of video in " +
      Count(plan.sidecar.ranges.size(), "range", "ranges") + ", " + std::to_string(plan.splice.bytes) +
      " bytes; its ranges begin " + Seconds(early / static_cast<int64_t>(plan.asked.size())) +
      " s early on average and " + Seconds(most) + " s at most";
}

// One player's export, with the lines of a cut while it lasts: one a second whatever the export waits in,
// from the copy's first write until the export returns. `stage=video` while the video is copied, then
// `stage=publish`, or `stage=discard` where what was staged is given up; each line names the player. The
// second thread has said its last line when this returns.
absl::StatusOr<shifts::ExportedVideo> Export(
    const shifts::VideoSource& source,
    const shifts::PlayerVideoPlan& plan,
    shifts::VideoExport how) {
  std::optional<Progress> progress;
  how.stage = [&](shifts::VideoStage stage) {
    if (stage == shifts::VideoStage::kCopy)
      progress.emplace(plan.splice.bytes, "video", " player=" + Name(plan.player));
    else if (stage == shifts::VideoStage::kPublish)
      progress->Publish();
    else
      progress->Discard();
  };
  how.progress = [&](uint64_t done, uint64_t) { progress->Copied(done); };
  return shifts::ExportPlayerVideo(source, plan, how);
}
} // namespace

int Video(const std::vector<std::string>& words) {
  // --player may be given more than once: one video a player.
  std::vector<std::string> named, rest;
  bool options = true;
  for (size_t i = 0; i < words.size(); ++i) {
    const std::string& word = words[i];
    if (options && word == "--player") {
      if (i + 1 >= words.size())
        throw UsageError{"--player needs a value"};
      named.push_back(words[++i]);
    } else if (options && word.rfind("--player=", 0) == 0) {
      named.push_back(word.substr(9));
    } else {
      options = options && word != "--";
      rest.push_back(word);
    }
  }
  const Arguments arguments(
      rest,
      {"--team", "--shifts", "--run", "--route", "--archive", "--game-id"},
      {"--own", "--include-uncertain", "--only-uncertain", "--no-trim", "--dry-run"});
  if (arguments.plain().size() != 1)
    throw UsageError{"video takes a game directory"};
  const fs::path game = arguments.plain()[0];
  std::vector<shifts::PlayerKey> players;
  for (const std::string& text : named) {
    const auto player = shifts::ParsePlayerKey(text);
    if (!player)
      throw UsageError{"--player is SIDE:NUMBER, such as home:17"};
    for (const shifts::PlayerKey& before : players)
      if (before.side == player->side && before.number == player->number)
        throw UsageError{"--player names " + Name(*player) + " twice"};
    players.push_back(*player);
  }
  const auto team = arguments.Value("--team");
  if (team && !shifts::IsSide(*team))
    throw UsageError{"--team is home or away"};
  const bool own = arguments.Flag("--own");
  if (!players.empty() + team.has_value() + own != 1)
    throw UsageError{"video takes whose videos to cut: --player SIDE:NUMBER, once a player, --own or --team SIDE"};
  shifts::VideoSourceRequest request;
  request.game = game;
  request.list = arguments.Value("--shifts").value_or("");
  if (const auto run = arguments.Value("--run")) {
    if (!request.list.empty())
      throw UsageError{"--shifts names a list and --run a run's: one of the two"};
    request.run = RunNumber(*run);
  }
  request.route = arguments.Value("--route").value_or("");
  request.archive = arguments.Value("--archive").value_or("");
  if (arguments.Value("--route") && arguments.Value("--archive"))
    throw UsageError{"--route names a kind of archive and --archive a file: one of the two"};
  if (arguments.Value("--route") && !shifts::IsVideoRoute(request.route))
    throw UsageError{"--route is program_4k, program, program_mobile or stitched"};
  if (arguments.Value("--archive") && request.archive.empty())
    throw UsageError{"--archive names a file of the game directory"};
  const bool dry_run = arguments.Flag("--dry-run");
  if (arguments.Flag("--include-uncertain") && arguments.Flag("--only-uncertain"))
    throw UsageError{"--include-uncertain and --only-uncertain: one of the two"};
  const shifts::Inclusion inclusion = arguments.Flag("--include-uncertain") ? shifts::Inclusion::kAll
      : arguments.Flag("--only-uncertain")                                  ? shifts::Inclusion::kUncertain
                                                                            : shifts::Inclusion::kCertain;
  request.game_id = GameIdOf(game, arguments.Value("--game-id"));

  // Every value comes from the baseline, and none has a fallback here.
  const auto baseline = baseline_config::load();
  if (!baseline.ok()) {
    Say(std::string(baseline.status().message()));
    return kConfiguration;
  }
  const auto of_baseline = [&](const std::string& fault) {
    Say(fault + " (the baseline is " + baseline->path.string() + ")");
    return kConfiguration;
  };
  auto video = shifts::ResolveVideoSettings(baseline->values);
  if (!video.ok())
    return of_baseline(std::string(video.status().message()));
  const auto correct = shifts::ResolveCorrectionSettings(baseline->values);
  if (!correct.ok())
    return of_baseline(std::string(correct.status().message()));
  const auto review = shifts::ResolveReviewSettings(baseline->values);
  if (!review.ok())
    return of_baseline(std::string(review.status().message()));
  std::string fault;
  const auto patience = AdmissionPatience(*baseline, &fault);
  if (!patience) {
    Say(fault);
    return kConfiguration;
  }
  if (arguments.Flag("--no-trim"))
    video->trim_to_play = false;
  request.routes = video->routes;
  request.correct = *correct;
  request.review = *review;

  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  auto source = shifts::OpenVideoSource(request);
  if (!source.ok())
    return Fail(source.status());
  // What a dry run prints is its result, as what `list` prints is: it ends well only when all of it is
  // written, and it is stopped where it prints. What a cut prints tells of the files it writes, which are its
  // result: it goes on where nobody reads its lines.
  const auto print = [&](const std::string& text) {
    if (dry_run)
      return PrintCommandResult(text, "the plan");
    std::cout << text << std::flush;
    return absl::OkStatus();
  };
  // A plan that could not be printed, or that was stopped while it was: said in the writer's words.
  const auto unprinted = [](const absl::Status& printed) {
    Say(std::string(printed.message()));
    return ExitStatusOf(printed);
  };
  const auto introduce = [&] {
    for (const std::string& note : source->notes)
      Say(note);
    return print(
        "list " + source->list_name + ", archive " + source->archive_name + ", which begins at " +
        shifts::FormatTime(source->times.start_ms) + " of the game (" + source->start_source + ")\n");
  };
  if (const absl::Status introduced = introduce(); !introduced.ok())
    return unprinted(introduced);

  // The own team is every dressed skater of the side the game's roster calls the owner's.
  if (own) {
    const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
    if (!roster.ok())
      return Fail(roster.status());
    if (roster->sha256.empty())
      return Fail(absl::NotFoundError(
          "the game has no roster, which says whose videos --own cuts: `hstream-shifts roster GAME --set SIDE=LIST "
          "--own SIDE` types one"));
    if (roster->roster.own.empty())
      return Fail(absl::NotFoundError(
          "the game's roster does not say which side is the owner's: `hstream-shifts roster GAME --own SIDE` does"));
    for (const shifts::RosterPlayer& player : roster->roster.side(roster->roster.own))
      if (player.dressed && !player.goalie)
        players.push_back({roster->roster.own, player.number});
    if (players.empty())
      return Fail(
          absl::NotFoundError("the game's roster lists no dressed skater of its own side, " + roster->roster.own));
  }
  // A team is every player of the side that the list or a statement gives a shift, but its goalies.
  const bool whole_team = team.has_value() || own;
  if (team) {
    for (const shifts::EffectivePlayer& player : source->effective.players)
      if (player.side == *team && player.role != "goalie" && !player.shifts.empty())
        players.push_back({player.side, player.number});
    if (players.empty())
      return Fail(absl::NotFoundError("the list " + source->list_name + " holds no shift of a " + *team + " player"));
  }

  shifts::VideoExport how;
  how.patience = *patience;
  how.waiting.wait = !NoWait();
  how.waiting.cancelled = StopRequested;
  how.waiting.told = [] { Say("waiting for another shift command that changes this game"); };

  size_t written = 0, current = 0, nothing = 0;
  int status = kDone;
  const auto finish = [&](int result) {
    // Once, when the command has written its last video: a refresh rescans all of the game's private state.
    if (written > 0)
      if (const absl::Status refreshed = game_storage::RefreshManifest(game, "shifts"); !refreshed.ok()) {
        Say("the videos are written, but the game's inventory could not be refreshed: " +
            std::string(refreshed.message()));
        result = result == kDone ? kFailed : result;
      }
    return result;
  };
  for (const shifts::PlayerKey& player : players) {
    for (int attempt = 1;; ++attempt) {
      // A cut is asked to stop before each player's plan. A dry run is stopped where it prints, which it does
      // for every player it plans: its writer looks.
      if (!dry_run && StopRequested())
        return finish(Fail(absl::CancelledError("")));
      const auto plan = shifts::PlanPlayerVideo(*source, player, *video, inclusion);
      if (!plan.ok()) {
        // A player the list does not hold was named: the others are still cut, and the status says so.
        if (!absl::IsNotFound(plan.status()))
          return finish(Fail(plan.status()));
        if (own) {
          // A roster's player without a shift in the list is one line, as any player of a team with nothing
          // to cut is.
          if (const absl::Status printed = print(Name(player) + " has no shift\n"); !printed.ok())
            return finish(unprinted(printed));
          ++nothing;
          break;
        }
        Say(std::string(plan.status().message()));
        status = status == kDone ? kMissing : status;
        break;
      }
      for (const std::string& note : plan->notes)
        Say(Name(player) + ": " + note);
      if (plan->clips.clips.empty()) {
        // Nothing of his to cut. For a player who was named that is a refusal; in a team it is one line.
        if (const absl::Status printed = print(plan->nothing + "\n"); !printed.ok())
          return finish(unprinted(printed));
        ++nothing;
        if (!whole_team)
          status = status == kDone ? kRefused : status;
        break;
      }
      std::string lines = Held(*plan, inclusion) + "\n";
      if (dry_run) {
        // The sidecar holds the shifts and the candidates apart, each in the plan's order.
        size_t shift_row = 0, candidate_row = 0;
        for (const shifts::Clip& clip : plan->clips.clips) {
          const bool candidate = clip.candidate > 0;
          const int64_t at_ms =
              candidate ? plan->sidecar.candidates[candidate_row++].at_ms : plan->sidecar.clips[shift_row++].at_ms;
          lines += (candidate ? "  candidate c" + std::to_string(clip.candidate) + ": one decoder shows him "
                              : "  shift " + std::to_string(clip.shift) + ": on the ice ") +
              shifts::FormatTime(clip.stay_start_ms) + " to " + shifts::FormatTime(clip.stay_end_ms) + ", shown from " +
              shifts::FormatTime(clip.start_ms) + " for " + shifts::FormatTime(clip.length_ms) + ", at " +
              shifts::FormatTime(at_ms) + " of the video" +
              (candidate ? std::string() : std::string(", ") + shifts::ShiftStateName(clip.state)) + "\n";
        }
        // Five things the cut refuses before it stages the video's first byte are refused here, in the cut's
        // words (CheckPlayerVideoExport). What only a write can tell is not asked: a plan is printed for a game
        // that an operation owns, and for one in which the cut could not make GAME/shifts.
        if (plan->current.empty()) {
          how.created_utc = NowUtc();
          if (const absl::Status refused = shifts::CheckPlayerVideoExport(*source, *plan, how); !refused.ok())
            return finish(Fail(refused));
        }
        const auto free = shifts::FreeBytes(game);
        if (!free.ok())
          return finish(Fail(free.status()));
        const fs::path videos = game / shifts::kVideoDirectory;
        lines += Name(player) + ": " +
            (plan->current.empty() ? "would write " + (videos / plan->next_name).string()
                                   : "current: " + (videos / plan->current).string()) +
            ": " + Size(*plan) + "; " + std::to_string(*free) + " bytes are free\n";
        if (const absl::Status printed = print(lines); !printed.ok())
          return finish(unprinted(printed));
        break;
      }
      if (!plan->current.empty()) {
        std::cout << lines + Name(player) + ": current: " + (game / shifts::kVideoDirectory / plan->current).string() +
                "\n"
                  << std::flush;
        ++current;
        break;
      }
      std::cout << lines << std::flush;
      how.created_utc = NowUtc();
      const auto exported = Export(*source, *plan, how);
      if (!exported.ok())
        return finish(Fail(exported.status()));
      if (exported->outcome == shifts::VideoOutcome::kStale) {
        // The game's list or its corrections changed while the plan was made: read them again.
        if (attempt >= kMaximumPlans)
          return finish(Fail(absl::AbortedError(
              "the game's shift documents changed " + std::to_string(kMaximumPlans) + " times while the video of " +
              Name(player) + " was planned: try again")));
        Say("the game's shift documents changed: reading them again");
        source = shifts::OpenVideoSource(request);
        if (!source.ok())
          return finish(Fail(source.status()));
        // No dry run comes here, and a cut's lines are printed whoever reads them.
        if (const absl::Status introduced = introduce(); !introduced.ok())
          return finish(unprinted(introduced));
        continue;
      }
      if (exported->outcome == shifts::VideoOutcome::kCurrent) {
        std::cout << Name(player) + ": current: " + exported->file.string() + "\n" << std::flush;
        ++current;
        break;
      }
      std::cout << Name(player) + ": wrote " + exported->file.string() + ": " + Size(*plan) + "\n" << std::flush;
      ++written;
      break;
    }
  }
  if (players.size() > 1 && !dry_run)
    std::cout << Count(written, "video", "videos") + " written, " + std::to_string(current) + " current, " +
            Count(nothing, "player", "players") + " with nothing to cut\n"
              << std::flush;
  return finish(status);
}
} // namespace hm::shifts_tool
