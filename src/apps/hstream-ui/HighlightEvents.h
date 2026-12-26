#pragma once

#include <QtCore/QString>
#include <QtCore/QVector>

#include "src/apps/hstream-ui/ArchiveCatalog.h"
#include "src/apps/hstream-ui/HighlightPlan.h"

namespace hm::ui {

// A run that kept its scoreboard readings (rink.scoreboard.readings.record) publishes them with its archives as
// `<game-id>_scoreboard-N.jsonl`. Highlights reads the goals from that file and adds a clip for each: nothing is
// decided while the game is encoded, and nothing here reads video.

// The timeline published with an archive: the file of the archive's game and number in the game directory.
// Empty when the run kept none.
QString ScoreboardTimelinePath(const QString& game_dir, const ArchiveEntry& archive);

struct ScoreboardGoalClips {
  // One clip for each goal that has one, in the order of the game, each with its event's id.
  QVector<HighlightInterval> clips;
  // Why there are none: the file does not read, is another run's, or the baseline lacks a setting.
  QString error;
};
// The goals of a timeline as clips of the lengths `hstream_ui.highlights` gives: a goal is three quarters into its
// clip, where the game clock stopped for it or, when the clock ran through it, a little before the board changed.
// A clip that would begin before `earliest_ms`, the later of the archive's start and the plan's, begins there, and a
// goal whose clip would end before it has none. Labels name the teams as the game's saved scoreboard does.
ScoreboardGoalClips LoadScoreboardGoalClips(
    const QString& timeline_path,
    const QString& game_dir,
    const ArchiveEntry& archive,
    qint64 earliest_ms);

// Adds each clip whose event the plan neither has nor had removed, after the plan's last clip that begins no
// later, or before its first clip when none does. A plan has an event when one of its clips carries the event's
// id. A clip without any id at the event's moment counts as the event's too: a build from before the ids saves a
// plan without them. Two goals placed at one moment are two events, and each gets its clip. Returns how many it
// added.
int MergeEventClips(HighlightPlan* plan, const QVector<HighlightInterval>& clips);

} // namespace hm::ui
