#include "src/apps/hstream-ui/HighlightEvents.h"

#include <QtCore/QDir>
#include <QtCore/QRegularExpression>
#include <algorithm>
#include <cmath>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameStorage.h"
#include "hstream/src/libs/common/OutputLabel.h"
#include "hstream/src/libs/scoreboard/GameTimeline.h"
#include "yaml-cpp/yaml.h"

namespace hm::ui {
namespace {
// A clip length of `hstream_ui.highlights`, in milliseconds. The baseline has no compiled-in fallback.
bool clip_length(const YAML::Node& baseline, const char* key, qint64* milliseconds, QString* error) {
  double seconds = 0;
  try {
    seconds = baseline["hstream_ui"]["highlights"][key].as<double>();
  } catch (const YAML::Exception&) {
  }
  if (!(seconds > 0) || seconds > 600) {
    *error = QString("hstream_ui.highlights.%1 must be a number of seconds above 0 and at most 600").arg(key);
    return false;
  }
  *milliseconds = static_cast<qint64>(std::llround(seconds * 1000));
  return true;
}
// The name the game's saved scoreboard gives a side, or else the baseline's, which has no compiled-in fallback.
bool team_name(
    const YAML::Node& baseline,
    const YAML::Node& game,
    const char* side,
    std::string* name,
    QString* error) {
  for (const auto& layer : {game, baseline}) {
    try {
      const auto node = layer["rink"]["scoreboard"]["teams"][side]["name"];
      if (node.IsDefined() && node.IsScalar() && !node.Scalar().empty()) {
        *name = node.Scalar();
        return true;
      }
    } catch (const YAML::Exception&) {
    }
  }
  *error = QString("rink.scoreboard.teams.%1.name of the baseline must be a team's name").arg(side);
  return false;
}
} // namespace

QString ScoreboardTimelinePath(const QString& game_dir, const ArchiveEntry& archive) {
  if (archive.generation <= 0 || archive.game_id.isEmpty())
    return {};
  // An output label sits between the stem and the number, as in the archive's own name, in either published form.
  const QRegularExpression name(
      "\\A" + QRegularExpression::escape(archive.game_id) + "_scoreboard" + hm::output_label::kPublishedPattern + "?-" +
      QString::number(archive.generation) + "\\.jsonl\\z");
  const QDir directory(game_dir);
  for (const QString& entry : directory.entryList(QDir::Files, QDir::Name)) {
    if (name.match(entry).hasMatch())
      return directory.filePath(entry);
  }
  return {};
}

ScoreboardGoalClips LoadScoreboardGoalClips(
    const QString& timeline_path,
    const QString& game_dir,
    const ArchiveEntry& archive,
    qint64 earliest_ms) {
  ScoreboardGoalClips result;
  const auto baseline = hm::baseline_config::load();
  if (!baseline.ok()) {
    result.error = QString::fromStdString(baseline.status().ToString());
    return result;
  }
  const auto settings = hm::scoreboard::ResolveGameEventSettings(baseline->values);
  if (!settings.ok()) {
    result.error = QString::fromStdString(std::string(settings.status().message()));
    return result;
  }
  qint64 goal_ms = 0, unanchored_ms = 0;
  if (!clip_length(baseline->values, "goal_seconds", &goal_ms, &result.error) ||
      !clip_length(baseline->values, "unanchored_goal_seconds", &unanchored_ms, &result.error))
    return result;
  // Any file a run can write, whatever its configuration set the limit to.
  const auto timeline =
      hm::scoreboard::ReadTimeline(timeline_path.toStdString(), hm::scoreboard::kMaximumTimelineBytes);
  if (!timeline.ok()) {
    result.error = QString::fromStdString(std::string(timeline.status().message()));
    return result;
  }
  if (timeline->header) {
    // The name gives the game and the number; the header says whose run wrote the file.
    if (QString::fromStdString(timeline->header->game_id) != archive.game_id) {
      result.error = "The scoreboard timeline beside this archive is another game's.";
      return result;
    }
    if (archive.start_time_known && timeline->header->start_time_ms != archive.start_time_ms) {
      result.error = "The scoreboard timeline beside this archive is of a run with another start.";
      return result;
    }
  }
  YAML::Node game;
  try {
    game = YAML::LoadFile(hm::game_storage::StatePath(game_dir.toStdString(), "config.yaml").string());
  } catch (const YAML::Exception&) {
  }
  std::string home, away;
  if (!team_name(baseline->values, game, "home", &home, &result.error) ||
      !team_name(baseline->values, game, "away", &away, &result.error))
    return result;
  const auto events = hm::scoreboard::DeriveGameEvents(*timeline, *settings);
  if (!events.ok()) {
    result.error = QString::fromStdString(std::string(events.status().message()));
    return result;
  }
  for (const auto& event : events->events) {
    if (event.kind != "goal")
      continue;
    HighlightInterval clip;
    clip.label = QString::fromStdString(hm::scoreboard::EventLabel(event, home, away));
    clip.event_id = QString::fromStdString(event.id);
    // An id a plan would refuse, which no board of two-digit scores gives: the plan could not be saved with it.
    if (!ValidHighlightEventId(clip.event_id))
      continue;
    clip.event_mode = true;
    clip.event_ms = event.time_ns / 1'000'000;
    clip.duration_ms = event.at_clock_stop ? goal_ms : unanchored_ms;
    if (!NormalizeHighlightInterval(&clip))
      continue;
    if (clip.start_ms < earliest_ms) {
      // A goal in the archive's first seconds: the clip is what the archive has of it.
      clip.event_mode = false;
      clip.start_ms = earliest_ms;
      if (!NormalizeHighlightInterval(&clip))
        continue;
    }
    result.clips.append(clip);
  }
  return result;
}

int MergeEventClips(HighlightPlan* plan, const QVector<HighlightInterval>& clips) {
  int added = 0;
  for (const auto& clip : clips) {
    if (clip.event_id.isEmpty() || plan->dismissed_events.contains(clip.event_id))
      continue;
    const bool present = std::any_of(plan->intervals.begin(), plan->intervals.end(), [&](const auto& item) {
      if (item.is_card)
        return false;
      if (!item.event_id.isEmpty())
        return item.event_id == clip.event_id;
      // A clip without an id at the event's moment: a build from before the ids saved the plan and dropped them.
      return item.event_mode && clip.event_mode && item.event_ms == clip.event_ms;
    });
    if (present || plan->intervals.size() >= 1000)
      continue;
    // After the last clip that begins no later, so the plan's own order stays and the goals fall in by time.
    // With no such clip, before the first clip: cards that open the reel stay first.
    int at = -1, first_clip = plan->intervals.size();
    for (int index = 0; index < plan->intervals.size(); ++index) {
      if (plan->intervals[index].is_card)
        continue;
      first_clip = std::min(first_clip, index);
      if (plan->intervals[index].start_ms <= clip.start_ms)
        at = index + 1;
    }
    plan->intervals.insert(at < 0 ? first_clip : at, clip);
    ++added;
  }
  return added;
}

} // namespace hm::ui
