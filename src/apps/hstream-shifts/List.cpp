// hstream-shifts list: what one of a game's lists says once the game's corrections are applied to it. Who has
// how many shifts, how long on the ice and how much of that in play, what a video of his holds and what is
// left to look at; one player's shifts a line each; the shifts and candidates to review first; a player's
// clips as times a clipper takes; a video's chapters as a host's description takes them.
#include <limits.h>
#include <poll.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "hstream/src/libs/shifts/EffectiveShifts.h"
#include "hstream/src/libs/shifts/ShiftClips.h"
#include "hstream/src/libs/shifts/ShiftCorrections.h"
#include "hstream/src/libs/shifts/ShiftJson.h"
#include "hstream/src/libs/shifts/ShiftList.h"
#include "hstream/src/libs/shifts/ShiftReview.h"
#include "hstream/src/libs/shifts/ShiftRoster.h"
#include "hstream/src/libs/shifts/ShiftStorage.h"
#include "hstream/src/libs/shifts/ShiftTime.h"
#include "hstream/src/libs/shifts/ShiftVideos.h"
#include "src/apps/hstream-shifts/Commands.h"
#include "src/apps/hstream-shifts/Shown.h"

namespace hm::shifts_tool {
namespace {
namespace fs = std::filesystem;
using shifts::json::Node;

// How long a `list` whose output is not ready for more waits before it looks for a stop again. A signal ends
// the wait at once; this is how soon a line `q`, or the end of an input that is followed, is seen.
constexpr int kStopLookMs = 100;

void Say(const std::string& text) {
  std::cerr << "hstream-shifts list: " + text + "\n";
}
int Fail(const absl::Status& status) {
  Say(absl::IsCancelled(status) ? std::string("stopped before the list was printed to its end")
                                : std::string(status.message()));
  return ExitStatusOf(status);
}

// Writes what `list` prints. That text is the command's result, so the command ends well only when all of it is
// written: a write that fails is the command's failure, said with the system's word. A stop is looked for
// before every piece, and every tenth of a second while the output is not ready for one, as the pipe to a pager
// is that nobody scrolls. A piece is at most PIPE_BUF bytes, which a pipe that is ready takes whole and at once:
// behind a pipe the command waits where it sees a stop, not inside a write.
absl::Status PrintResult(std::string_view text) {
  while (!text.empty()) {
    if (StopRequested())
      return absl::CancelledError("");
    struct pollfd output {};
    output.fd = STDOUT_FILENO;
    output.events = POLLOUT;
    const int ready = ::poll(&output, 1, kStopLookMs);
    if (ready == 0 || (ready < 0 && errno == EINTR))
      continue;
    const ssize_t count = ::write(STDOUT_FILENO, text.data(), std::min<size_t>(text.size(), PIPE_BUF));
    if (count >= 0)
      text.remove_prefix(static_cast<size_t>(count));
    else if (errno != EINTR)
      return absl::UnknownError(std::string("cannot write the list to the standard output: ") + std::strerror(errno));
  }
  return absl::OkStatus();
}

// What `list` says of the time nobody was named for: a side's, or that of numbers both sides wear.
struct Unnamed {
  std::string side;
  size_t stretches = 0;
  int64_t length_ms = 0;
};

// What an imported list was imported from, by its format.
const char* ImportedFrom(const std::string& format) {
  if (format == "table")
    return "a table";
  if (format == "times")
    return "a player's times";
  if (format == "rows")
    return "a file of shift rows";
  return "a detector's list";
}

std::string Joined(const std::vector<std::string>& numbers) {
  std::string text;
  for (const std::string& number : numbers)
    text += (text.empty() ? "" : ", ") + number;
  return text;
}

// A text in a column so wide, with two blanks after it.
std::string Column(const std::string& text, size_t width, bool right = false) {
  const std::string blanks(width - std::min(width, text.size()), ' ');
  return (right ? blanks + text : text + blanks) + "  ";
}

std::string Confidence(double confidence) {
  char text[16];
  std::snprintf(text, sizeof(text), "%.2f", confidence);
  return text;
}

// A length in seconds and milliseconds: `12.000 s`.
std::string Seconds(int64_t ms) {
  return std::to_string(ms / 1000) + "." + std::to_string(1000 + ms % 1000).substr(1) + " s";
}

// Where the times a person is shown are counted from: the list's own archive, where it names one, since that
// is what a player shows while the archive plays; else the game's clock.
struct Times {
  int64_t origin_ms = 0;
  std::string said;
};
Times TimesOf(const shifts::ShiftList& list) {
  if (list.clock.origin_ns && list.source.archive)
    return {*list.clock.origin_ns / 1'000'000, "times are positions in " + list.source.archive->name};
  return {0, "times are game time"};
}

// The column that says which period a span of game time begins in: `period 2`, blank where the list has none
// for it, and no column at all in a list without periods.
std::string PeriodOf(const shifts::ShiftList& list, int64_t start_ms, int64_t end_ms) {
  if (list.periods.empty())
    return {};
  for (const shifts::Period& period : list.periods)
    if (period.start_ms < end_ms && period.end_ms > start_ms)
      return Column("period " + std::to_string(period.number), 8);
  return Column("", 8);
}

// What a line says of a shift after its number: its period, where it begins, how long it is, how sure the
// list is of it, how many reads support it, and what became of it.
std::string ShiftWords(
    const shifts::EffectiveShift& shift,
    const shifts::ShiftList& list,
    const Times& times,
    const ShiftSettings& settings) {
  const std::string reads = shift.inferred ? "no read"
      : shift.reads                        ? Counted(static_cast<size_t>(*shift.reads), "read", "reads")
                                           : std::string();
  std::string state = shifts::ShiftStateName(shift.state);
  if (shift.state != shifts::ShiftState::kDropped && !shifts::InPlayersVideo(shift, settings.video))
    state += ", not in the video";
  if (shifts::ForReview(shift, settings.video, settings.review))
    state += ", for review";
  return PeriodOf(list, shift.start_ms, shift.end_ms) +
      Column(shifts::FormatTime(shift.start_ms - times.origin_ms), 12) +
      Column(shifts::FormatTime(shift.end_ms - shift.start_ms), 12) + Column(Confidence(shift.confidence), 4) +
      Column(reads, 8) + state;
}
std::string CandidateWords(const shifts::Candidate& candidate, const shifts::ShiftList& list, const Times& times) {
  return PeriodOf(list, candidate.start_ms, candidate.end_ms) +
      Column(shifts::FormatTime(candidate.start_ms - times.origin_ms), 12) +
      Column(shifts::FormatTime(candidate.end_ms - candidate.start_ms), 12) +
      Column(Confidence(candidate.confidence), 4) +
      Column(candidate.reads ? Counted(static_cast<size_t>(*candidate.reads), "read", "reads") : std::string(), 8) +
      "shown by " + candidate.decoder +
      // In a list that carries play: a candidate in an intermission or after the last whistle.
      (list.play && shifts::PlayedMilliseconds({{candidate.start_ms, candidate.end_ms}}, *list.play) == 0
           ? ", no play in it"
           : "");
}

// The newest video of a player that stands in the game's video directory and is no review file; null where
// he has none.
const shifts::PublishedVideo* NewestVideo(
    const std::vector<shifts::PublishedVideo>& videos,
    const shifts::EffectivePlayer& player,
    const std::string& archive = {}) {
  const shifts::PublishedVideo* newest = nullptr;
  for (const shifts::PublishedVideo& video : videos)
    if (video.present && video.sidecar.side == player.side && video.sidecar.number == player.number &&
        video.sidecar.form != "review" && (archive.empty() || video.sidecar.archive_name == archive))
      newest = &video;
  return newest;
}

// H:MM:SS or M:SS, as a video host's description writes where a chapter begins.
std::string ChapterTime(int64_t ms) {
  const int64_t seconds = ms / 1000;
  const std::string two = std::to_string(100 + seconds % 60).substr(1);
  if (seconds < 3600)
    return std::to_string(seconds / 60) + ":" + two;
  return std::to_string(seconds / 3600) + ":" + std::to_string(100 + seconds / 60 % 60).substr(1) + ":" + two;
}

// HH:MM:SS of a position in whole seconds.
std::string ClockTime(int64_t seconds) {
  return shifts::FormatTime(seconds * 1000).substr(0, 8);
}

// --format times: a player's planned clips as `HH:MM:SS HH:MM:SS` lines, positions in the archive a video of
// his would be cut from, in whole seconds that hold each clip whole.
int PrintTimes(
    const fs::path& game,
    const shifts::PlayerKey& key,
    const Arguments& arguments,
    const std::string& named,
    const std::optional<int64_t>& run,
    const ShiftSettings& settings) {
  shifts::VideoSourceRequest request;
  request.game = game;
  request.game_id = GameIdOf(game, arguments.Value("--game-id"));
  request.list = named;
  request.run = run;
  request.archive = arguments.Value("--archive").value_or("");
  request.routes = settings.video.routes;
  request.correct = settings.correct;
  const auto source = shifts::OpenVideoSource(request);
  if (!source.ok())
    return Fail(source.status());
  for (const std::string& note : source->notes)
    Say(note);
  const shifts::EffectivePlayer* player = shifts::FindPlayer(source->effective, key);
  if (!player)
    return Fail(absl::NotFoundError("the list " + source->list_name + " holds no player " + PlayerName(key)));
  const shifts::ClipPlan plan = shifts::PlanClips(
      *player, source->list, settings.video, shifts::Inclusion::kCertain, source->times, settings.review);
  Say("the clips of " + PlayerName(key) + " in the list " + source->list_name + " as positions in " +
      source->archive_name + ", which begins at " + shifts::FormatTime(source->times.start_ms) + " of the game (" +
      source->start_source + ")");
  // Whole seconds that hold each range, and two ranges that then touch as one.
  const int64_t last = (source->times.end_ms - source->times.start_ms + 999) / 1000;
  std::vector<std::pair<int64_t, int64_t>> ranges;
  for (const shifts::ClipRange& range : plan.ranges) {
    const int64_t start = (range.start_ms - source->times.start_ms) / 1000;
    const int64_t end = std::min(last, (range.end_ms - source->times.start_ms + 999) / 1000);
    if (!ranges.empty() && start <= ranges.back().second)
      ranges.back().second = std::max(ranges.back().second, end);
    else
      ranges.emplace_back(start, end);
  }
  std::string text;
  for (const auto& [start, end] : ranges)
    text += ClockTime(start) + " " + ClockTime(end) + "\n";
  if (const absl::Status printed = PrintResult(text); !printed.ok())
    return Fail(printed);
  if (ranges.empty()) {
    Say(PlayerName(key) + " has no shift a video of his holds");
    return kRefused;
  }
  return kDone;
}

// --format chapters: the index of the player's newest video as `0:00 Shift 1 · Period 1` lines.
int PrintChapters(const fs::path& game, const shifts::PlayerKey& key, const Arguments& arguments) {
  const shifts::PublishedVideos found = shifts::ListVideos(game);
  shifts::EffectivePlayer player;
  player.side = key.side;
  player.number = key.number;
  const std::string archive = fs::path(arguments.Value("--archive").value_or("")).filename().string();
  const shifts::PublishedVideo* video = NewestVideo(found.videos, player, archive);
  if (!video)
    return Fail(absl::NotFoundError(
        PlayerName(key) + " has no video in " + (game / shifts::kVideoDirectory).string() +
        (archive.empty() ? "" : " that was cut from " + archive) + ": `hstream-shifts video` cuts one"));
  Say("the chapters of " + video->file_name);
  std::string text;
  for (size_t i = 0; i < video->sidecar.clips.size(); ++i) {
    const shifts::VideoClip& clip = video->sidecar.clips[i];
    // A host wants the first chapter at the video's start, and the video's first seconds lead into its first
    // shift anyway.
    text += ChapterTime(i == 0 ? 0 : clip.at_ms) + " " + clip.title + "\n";
  }
  const absl::Status printed = PrintResult(text);
  return printed.ok() ? kDone : Fail(printed);
}
} // namespace

int List(const std::vector<std::string>& words) {
  const Arguments arguments(
      words, {"--shifts", "--run", "--player", "--review", "--format", "--archive", "--game-id"}, {"--json"});
  if (arguments.plain().size() != 1)
    throw UsageError{"list takes a game directory"};
  const fs::path game = arguments.plain()[0];
  const std::string named = arguments.Value("--shifts").value_or("");
  std::optional<int64_t> run;
  if (const auto text = arguments.Value("--run")) {
    if (!named.empty())
      throw UsageError{"--shifts names a list and --run a run's: one of the two"};
    run = RunNumber(*text);
  }
  std::optional<shifts::PlayerKey> key;
  if (const auto text = arguments.Value("--player")) {
    key = shifts::ParsePlayerKey(*text);
    if (!key)
      throw UsageError{"--player is SIDE:NUMBER, such as home:17"};
  }
  size_t review = 0;
  if (const auto text = arguments.Value("--review")) {
    bool digits = !text->empty() && text->size() <= 6;
    for (const char digit : *text) {
      digits = digits && digit >= '0' && digit <= '9';
      review = review * 10 + static_cast<size_t>(digit - '0');
    }
    if (!digits || review == 0)
      throw UsageError{"--review is how many shifts to show: a number from 1 to 999999"};
  }
  const auto format = arguments.Value("--format");
  if (format && *format != "times" && *format != "chapters")
    throw UsageError{"--format is times or chapters"};
  if (format && !key)
    throw UsageError{"--format prints one player's clips or chapters: name him with --player SIDE:NUMBER"};
  if (arguments.Value("--review") && (key || arguments.Flag("--json")))
    throw UsageError{"--review shows the game's shifts to look at: it goes with neither --player nor --json"};
  if (arguments.Flag("--json") && key)
    throw UsageError{"--json prints the whole list's summary: it goes without --player"};
  if (arguments.Value("--archive") && !format)
    throw UsageError{"--archive goes with --format"};
  if (arguments.Value("--archive") && arguments.Value("--archive")->empty())
    throw UsageError{"--archive names a file of the game directory"};
  if (arguments.Value("--game-id") && (!format || *format != "times"))
    throw UsageError{"--game-id goes with --format times"};

  std::error_code error;
  if (!fs::is_directory(game, error))
    return Fail(absl::NotFoundError(game.string() + " is not a game directory"));
  if (format && *format == "chapters")
    return PrintChapters(game, *key, arguments);
  // Every value comes from the baseline, and none has a fallback here.
  const auto settings = ReadShiftSettings("list", false);
  if (!settings)
    return kConfiguration;
  if (format)
    return PrintTimes(game, *key, arguments, named, run, *settings);

  const auto shown = OpenShownList(game, named, run, settings->correct);
  if (!shown.ok())
    return Fail(shown.status());
  for (const std::string& note : shown->notes)
    Say(note);
  const shifts::ShiftList& list = shown->list;
  const shifts::EffectiveList& effective = shown->effective;
  const std::string& name = shown->chosen.name;
  const Times times = TimesOf(list);
  const shifts::PublishedVideos found = shifts::ListVideos(game);
  for (const std::string& unread : found.unread)
    Say(unread + " does not read as a video's sidecar and is passed over");

  if (review > 0) {
    // The shifts to look at, the least sure first, and beside them the candidates, the surest first: where
    // the time nobody is named for mostly is.
    const auto shifts_to_review = shifts::ShiftsToReview(effective, settings->video, settings->review);
    const auto candidates = shifts::CandidatesToReview(list, effective);
    std::string text = name + ": " + std::to_string(std::min(review, shifts_to_review.size())) + " of " +
        Counted(shifts_to_review.size(), "shift", "shifts") + " for review, the least sure first\n";
    for (size_t i = 0; i < shifts_to_review.size() && i < review; ++i) {
      const shifts::ShiftToReview& row = shifts_to_review[i];
      text += "  " + Column(PlayerName(*row.player), 7) + Column(std::to_string(row.shift->number), 4, true) +
          ShiftWords(*row.shift, list, times, *settings) + "\n";
    }
    if (!candidates.empty()) {
      size_t idle = 0;
      for (const shifts::CandidateToReview& row : candidates)
        idle += !row.in_play;
      text += std::to_string(std::min(review, candidates.size())) + " of " +
          Counted(candidates.size(), "candidate", "candidates") + ", the surest first" +
          (idle > 0 ? ", the " + std::to_string(idle) + " with no play in them last" : "") +
          ": what one decoder shows and the vote drops\n";
      for (size_t i = 0; i < candidates.size() && i < review; ++i) {
        const shifts::CandidateToReview& row = candidates[i];
        text += "  " + Column(PlayerName(*row.player), 7) +
            Column("c" + std::to_string(row.candidate.number), 4, true) +
            CandidateWords(*row.candidate.candidate, list, times) + "\n";
      }
    }
    const absl::Status printed = PrintResult(text + times.said + "\n");
    return printed.ok() ? kDone : Fail(printed);
  }

  if (key) {
    const shifts::EffectivePlayer* player = shifts::FindPlayer(effective, *key);
    if (!player)
      return Fail(absl::NotFoundError("the list " + name + " holds no player " + PlayerName(*key)));
    const shifts::Player* listed = shifts::ListedPlayer(list, *player);
    std::string text =
        PlayerName(*key) + " in " + name + ": " +
        PlayerWords(
            shifts::Summarize(*player, list, settings->video, settings->review), list, player->role == "goalie") +
        "\n";
    for (const shifts::EffectiveShift& shift : player->shifts)
      text += "  " + Column(std::to_string(shift.number), 4, true) + ShiftWords(shift, list, times, *settings) + "\n";
    if (listed)
      for (const shifts::NumberedCandidate& open : shifts::OpenCandidates(*listed, *player))
        text += "  " + Column("c" + std::to_string(open.number), 4, true) +
            CandidateWords(*open.candidate, list, times) + "\n";
    text += times.said + "\n";
    // Each video of his under GAME/shifts, and whether a cut made now would write it again as it is.
    VideoStates states(game, name, *settings);
    for (const shifts::PublishedVideo& video : found.videos)
      if (video.present && video.sidecar.side == key->side && video.sidecar.number == key->number)
        text += video.file_name + ": " + VideoStateWord(states.Current(video, effective)) + "\n";
    for (const std::string& unchecked : states.unchecked())
      Say(unchecked);
    const absl::Status printed = PrintResult(text);
    return printed.ok() ? kDone : Fail(printed);
  }

  const bool stays = list.bounds == "stay";
  std::vector<Unnamed> unnamed;
  for (const char* side : {"home", "away", ""}) {
    Unnamed of_side{side};
    std::vector<shifts::Span> spans;
    for (const shifts::UnnamedRow& row : list.unnamed)
      if (row.side == side) {
        ++of_side.stretches;
        spans.push_back({row.start_ms, row.end_ms});
      }
    // Two empty places at one time are two stretches and one time.
    of_side.length_ms = shifts::CoveredMilliseconds(spans);
    if (of_side.stretches)
      unnamed.push_back(of_side);
  }
  std::vector<shifts::PlayerSummary> summaries;
  for (const shifts::EffectivePlayer& player : effective.players)
    summaries.push_back(shifts::Summarize(player, list, settings->video, settings->review));

  if (arguments.Flag("--json")) {
    Node document = Node::Object();
    document.Set("schema", Node::Text("hstream-shifts-summary-v1"));
    document.Set("list", Node::Text(name));
    document.Set("game_id", Node::Text(list.game_id));
    document.Set("created_utc", Node::Text(list.created_utc));
    document.Set("source", Node::Text(list.source.kind));
    document.Set("bounds", Node::Text(list.bounds));
    Node players = Node::Array();
    for (size_t i = 0; i < effective.players.size(); ++i) {
      const shifts::EffectivePlayer& of = effective.players[i];
      const shifts::PlayerSummary& summary = summaries[i];
      const auto count = [](size_t number) { return Node::Whole(static_cast<int64_t>(number)); };
      Node player = Node::Object();
      player.Set("side", Node::Text(of.side));
      player.Set("number", Node::Text(of.number));
      if (!of.role.empty())
        player.Set("role", Node::Text(of.role));
      player.Set("shifts", count(summary.shifts));
      player.Set(stays ? "on_ice_ms" : "clips_ms", Node::Whole(summary.on_ice_ms));
      if (list.play)
        player.Set("in_play_ms", Node::Whole(summary.in_play_ms));
      player.Set("read_ms", Node::Whole(summary.read_ms));
      player.Set("inferred", count(summary.unread));
      player.Set("in_video", count(summary.in_video));
      player.Set("uncertain", count(summary.uncertain));
      player.Set("dropped", count(summary.dropped));
      player.Set("to_review", count(summary.to_review));
      player.Set("candidates", count(summary.candidates));
      players.Add(player);
    }
    document.Set("players", players);
    Node left = Node::Array();
    for (const Unnamed& of_side : unnamed) {
      Node row = Node::Object();
      if (!of_side.side.empty())
        row.Set("side", Node::Text(of_side.side));
      row.Set("stretches", Node::Whole(static_cast<int64_t>(of_side.stretches)));
      row.Set("length_ms", Node::Whole(of_side.length_ms));
      left.Add(row);
    }
    document.Set("unnamed", left);
    Node warnings = Node::Array();
    for (const std::string& warning : list.warnings)
      warnings.Add(Node::Text(warning));
    document.Set("warnings", warnings);
    const absl::Status printed = PrintResult(shifts::json::Print(document));
    return printed.ok() ? kDone : Fail(printed);
  }

  std::string text = name + ": game " + list.game_id + ", ";
  if (list.source.kind == "imported")
    text += std::string("imported from ") + ImportedFrom(list.source.format);
  else
    text += "detected in run " + list.source.run_id + " of " + list.source.database;
  text += ", made " + list.created_utc + "\n";
  text += stays ? "an interval is a stay on the ice\n" : "an interval is a clip, cut as it stands\n";
  if (list.clock.origin_ns)
    text += (list.source.archive ? "the archive " + list.source.archive->name : std::string("the run")) +
        " begins at " + shifts::FormatTime(*list.clock.origin_ns / 1'000'000) + " of the game (" +
        list.clock.origin_source + ")\n";
  // What a person said of the game, as far as it is applied; nothing of what was taken back, so that a list
  // with every word taken back reads as the list without one.
  size_t applied = 0, satisfied = 0;
  for (const shifts::StatementEffect effect : effective.statements) {
    applied += effect != shifts::StatementEffect::kUndone;
    satisfied += effect == shifts::StatementEffect::kSatisfied;
  }
  if (applied > 0)
    text += "corrections: " + Counted(applied, "statement applies", "statements apply") +
        (satisfied > 0 ? ", " + std::to_string(satisfied) + " of them to what this list says already" : "") + "\n";
  // Of a player's newest video, whether a cut made now would write it again as it is.
  VideoStates states(game, name, *settings);
  for (const auto& [side, report] : {std::pair{"home", &list.home}, std::pair{"away", &list.away}}) {
    bool any = false;
    for (size_t i = 0; i < effective.players.size(); ++i) {
      const shifts::EffectivePlayer& player = effective.players[i];
      if (player.side != side)
        continue;
      if (!any) {
        // The sweaters a detector matched to the side, as a colour: no two teams are simply dark and light.
        std::string sweaters;
        if (report->has_value() && (*report)->sweater_rgb) {
          char colour[16];
          const auto& rgb = *(*report)->sweater_rgb;
          std::snprintf(
              colour,
              sizeof(colour),
              "#%02x%02x%02x",
              static_cast<unsigned>(rgb[0]) & 0xFF,
              static_cast<unsigned>(rgb[1]) & 0xFF,
              static_cast<unsigned>(rgb[2]) & 0xFF);
          sweaters = std::string(": sweaters ") + colour;
          if (!(*report)->decided_by.empty())
            sweaters += ", told apart by " + (*report)->decided_by;
        }
        text += std::string(side) + sweaters + "\n";
      }
      any = true;
      std::string line = "  " + player.number + std::string(4 - std::min<size_t>(player.number.size(), 3), ' ') +
          PlayerWords(summaries[i], list, player.role == "goalie");
      if (const shifts::PublishedVideo* video = NewestVideo(found.videos, player))
        line += std::string(", video ") + VideoStateWord(states.Current(*video, effective));
      text += line + "\n";
    }
  }
  for (const Unnamed& of_side : unnamed)
    text += "unnamed, " + (of_side.side.empty() ? std::string("of a number both sides wear") : of_side.side) + ": " +
        Counted(of_side.stretches, "stretch", "stretches") + " over " + shifts::FormatTime(of_side.length_ms) + "\n";
  if (!list.periods.empty()) {
    // A period is an estimate from the play, never a game clock; said once, where periods are printed.
    text += "periods estimated from the play (" + list.play_source + "):";
    for (const shifts::Period& period : list.periods)
      text += " " + std::to_string(period.number) + " from " + shifts::FormatTime(period.start_ms) + " to " +
          shifts::FormatTime(period.end_ms) + (&period == &list.periods.back() ? "" : ";");
    text += "\n";
  }
  for (const auto& [side, report] : {std::pair{"home", &list.home}, std::pair{"away", &list.away}}) {
    if (!report->has_value())
      continue;
    const shifts::TeamReport& team = **report;
    std::vector<std::string> discovered;
    for (const shifts::DiscoveredNumber& number : team.discovered)
      discovered.push_back(number.number);
    if (!discovered.empty())
      text += std::string(side) + ", found and not on the roster: " + Joined(discovered) + "\n";
    if (!team.replaced.empty())
      text += std::string(side) + ", on the roster and replaced: " + Joined(team.replaced) + "\n";
    if (!team.never_read.empty())
      text += std::string(side) + ", on the roster and never read: " + Joined(team.never_read) + "\n";
  }
  if (!list.off_roster.empty()) {
    std::vector<std::string> numbers;
    for (const shifts::OffRosterRow& row : list.off_roster)
      numbers.push_back(row.number + (row.side.empty() ? "" : " (" + row.side + ")"));
    text += "read often and on no roster: " + Joined(numbers) + "\n";
  }

  // The checks that find a wrong list fast: each a question for a person, with the game's roster where it
  // has one.
  const auto roster = shifts::LoadRoster(shifts::RosterPath(game));
  if (!roster.ok())
    return Fail(roster.status());
  const bool has_roster = !roster->sha256.empty();
  const shifts::ListChecks checks =
      shifts::CheckList(list, effective, has_roster ? &roster->roster : nullptr, settings->video, settings->review);
  std::vector<std::string> lines;
  if (list.source.archive && list.source.archive->pairing == "asserted")
    lines.push_back(
        "the archive " + list.source.archive->name + " was paired with the run on a person's word, not by its name");
  if (has_roster && list.source.generator && !list.source.generator->roster_sha256.empty() &&
      list.source.generator->roster_sha256 != shifts::RosterSha256(roster->roster))
    lines.push_back("the roster's numbers changed since this list was made with them");
  for (const shifts::PlayerKey& player : checks.without_shift)
    lines.push_back(PlayerName(player) + " is on the roster and has no shift");
  for (const shifts::PlayerKey& player : checks.not_dressed_with_shift)
    lines.push_back(PlayerName(player) + " is on the roster as not dressed and has a shift");
  for (const shifts::PlayerKey& player : checks.not_on_roster)
    lines.push_back(PlayerName(player) + " has a shift and is not on the roster");
  for (const shifts::ListChecks::Crowded& crowded : checks.crowded)
    lines.push_back(
        crowded.side + ": more than " + std::to_string(shifts::kSkatersOnTheIce) + " skaters named in " +
        Counted(crowded.stretches, "stretch", "stretches") + (list.play ? " of play, " : ", ") +
        shifts::FormatTime(crowded.total_ms) + " in all; the longest from " +
        shifts::FormatTime(crowded.longest.start_ms - times.origin_ms) + " to " +
        shifts::FormatTime(crowded.longest.end_ms - times.origin_ms) + "; " + std::to_string(crowded.most) +
        " at most");
  for (const shifts::ListChecks::BackSoon& back : checks.back_soon)
    lines.push_back(
        PlayerName(back.player) + ": shifts " + std::to_string(back.first) + " and " + std::to_string(back.second) +
        " are " + Seconds(back.gap_ms) + " apart");
  for (const shifts::ListChecks::LongShift& longest : checks.long_shifts)
    lines.push_back(
        PlayerName(longest.player) + ": shift " + std::to_string(longest.shift) + " lasts " +
        shifts::FormatTime(longest.length_ms));
  if (!lines.empty()) {
    text += "to check (" + times.said + ")\n";
    for (const std::string& line : lines)
      text += "  " + line + "\n";
  }
  for (const std::string& warning : list.warnings)
    text += "warning: " + warning + "\n";
  for (const std::string& unchecked : states.unchecked())
    Say(unchecked);
  const absl::Status printed = PrintResult(text);
  return printed.ok() ? kDone : Fail(printed);
}
} // namespace hm::shifts_tool
