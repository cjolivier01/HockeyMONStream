#include "src/apps/hstream-ui/HighlightTracking.h"
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <cmath>
#include <iostream>
#include "hstream/src/libs/recording/Database.h"
#include "src/apps/hstream-ui/HighlightScene.h"
using namespace hm::ui;
int main() {
  QTemporaryDir dir;
  const QString archive = dir.filePath("game-tracking_output-with-audio-7.mp4");
  const QString named = dir.filePath("game_telemetry-7.db");
  if (HighlightTrackingDatabasePath(dir.path(), "game", archive) != named)
    return 1;
  QFile legacy(dir.filePath("hstream_telemetry-7.db"));
  if (!legacy.open(QIODevice::WriteOnly))
    return 1;
  legacy.close();
  if (HighlightTrackingDatabasePath(dir.path(), "game", archive) != legacy.fileName())
    return 1;
  QFile current(named);
  if (!current.open(QIODevice::WriteOnly))
    return 1;
  current.close();
  if (HighlightTrackingDatabasePath(dir.path(), "game", archive) != named ||
      HighlightTrackingDatabasePath(dir.path(), "game", dir.filePath("game-stitched_output-with-audio-8.mp4")) !=
          dir.filePath("game_telemetry-8.db"))
    return 1;
  QFile padded(dir.filePath("game_telemetry-0007.db"));
  if (!padded.open(QIODevice::WriteOnly))
    return 1;
  padded.close();
  if (HighlightTrackingDatabasePath(dir.path(), "game", dir.filePath("game-tracking_output-with-audio-0007.mp4")) !=
      padded.fileName())
    return 1;
  QFile zero(dir.filePath("hstream_telemetry-0.db"));
  if (!zero.open(QIODevice::WriteOnly))
    return 1;
  zero.close();
  if (HighlightTrackingDatabasePath(dir.path(), "game", dir.filePath("game-tracking_output-with-audio-0.mp4")) !=
      zero.fileName())
    return 1;
  QFile bare(dir.filePath("hm_telemetry.db"));
  if (!bare.open(QIODevice::WriteOnly))
    return 1;
  bare.close();
  QFile first(dir.filePath("game_telemetry-1.db"));
  if (!first.open(QIODevice::WriteOnly))
    return 1;
  first.close();
  if (HighlightTrackingDatabasePath(dir.path(), "game", dir.filePath("game-tracking_output-with-audio.mp4")) !=
      bare.fileName())
    return 1;
  if (!bare.remove() ||
      !HighlightTrackingDatabasePath(dir.path(), "game", dir.filePath("game-tracking_output-with-audio.mp4")).isEmpty())
    return 1;
  QFile named_zero(dir.filePath("game_telemetry-0.db"));
  if (!named_zero.open(QIODevice::WriteOnly))
    return 1;
  named_zero.close();
  if (HighlightTrackingDatabasePath(dir.path(), "game", dir.filePath("game-tracking_output-with-audio.mp4")) !=
      named_zero.fileName())
    return 1;
  // An archive with an output label, as every run that planned its camera publishes: its database carries the
  // label too and is the name to expect where no database of its number is there. A database of its number without
  // the label is its run's as well, a game's numbers being one series, and is taken until the labelled one is there.
  const auto paired = [&](const QString& game, const QString& archive) {
    return HighlightTrackingDatabasePath(dir.path(), game, dir.filePath(archive));
  };
  const auto record = [&](const QString& name) {
    QFile recorded(dir.filePath(name));
    return recorded.open(QIODevice::WriteOnly);
  };
  const QString planned_archive = "game-program_8k_output-with-audio-lookahead-9.mp4";
  if (paired("game", planned_archive) != dir.filePath("game_telemetry-lookahead-9.db"))
    return 1;
  if (!record("game_telemetry-9.db") || paired("game", planned_archive) != dir.filePath("game_telemetry-9.db"))
    return 1;
  if (!record("game_telemetry-lookahead-9.db") ||
      paired("game", planned_archive) != dir.filePath("game_telemetry-lookahead-9.db"))
    return 1;
  // The label is the text between the route and the number, with capitals and digits, after `-with-audio` or
  // without it, for each of the five routes: the 8K archive above, and the stitched, 4K, tracking and mobile ones
  // here. A number written with leading zeros gets the database's own form, and an archive without a label the
  // database without one.
  if (paired("game", "game-stitched_output-with-audio-lookahead_camera_trial_2-0012.mp4") !=
          dir.filePath("game_telemetry-lookahead_camera_trial_2-12.db") ||
      paired("game", "game-program_4k_output-with-audio-lookahead_Trial_2-14.mp4") !=
          dir.filePath("game_telemetry-lookahead_Trial_2-14.db") ||
      paired("game", "game-tracking_output-lookahead-17.mp4") != dir.filePath("game_telemetry-lookahead-17.db") ||
      paired("game", "game-program_mobile_output-with-audio-lookahead-18.mp4") !=
          dir.filePath("game_telemetry-lookahead-18.db") ||
      paired("game", "game-tracking_output-with-audio-9.mp4") != dir.filePath("game_telemetry-9.db"))
    return 1;
  // A run's own label is read the same way, one that begins with a digit too. A label is one word behind one
  // dash and never a number: an archive with two dashes there, two words or two numbers is paired as one without a
  // label.
  if (paired("game", "game-program_8k_output-with-audio-camera_trial_2-31.mp4") !=
          dir.filePath("game_telemetry-camera_trial_2-31.db") ||
      paired("game", "game-stitched_output-Trial-32.mp4") != dir.filePath("game_telemetry-Trial-32.db") ||
      paired("game", "game-program_8k_output-with-audio-2nd-33.mp4") != dir.filePath("game_telemetry-2nd-33.db") ||
      paired("game", "game-program_8k_output-with-audio--trial-34.mp4") != dir.filePath("game_telemetry-34.db") ||
      paired("game", "game-program_8k_output-with-audio-a-b-35.mp4") != dir.filePath("game_telemetry-35.db") ||
      paired("game", "game-program_8k_output-with-audio-7-36.mp4") != dir.filePath("game_telemetry-36.db"))
    return 1;
  // Under leading zeros too, the labelled database of the number comes before the one without the label.
  if (!record("game_telemetry-12.db") || !record("game_telemetry-lookahead_camera_trial_2-12.db") ||
      paired("game", "game-stitched_output-with-audio-lookahead_camera_trial_2-0012.mp4") !=
          dir.filePath("game_telemetry-lookahead_camera_trial_2-12.db"))
    return 1;
  // The older stems are looked for under the label first, and then without it.
  if (!record("hm_telemetry-15.db") ||
      paired("game", "game-program_8k_output-with-audio-lookahead-15.mp4") != dir.filePath("hm_telemetry-15.db") ||
      !record("hstream_telemetry-lookahead-15.db") ||
      paired("game", "game-program_8k_output-with-audio-lookahead-15.mp4") !=
          dir.filePath("hstream_telemetry-lookahead-15.db"))
    return 1;
  // A label is read at its place in a name of the game, and nowhere else. A game's id can end in a hyphen, hold
  // two, or end in a route's name, with a hyphen after it or without: none of them makes a label. An archive of
  // another game has none for this one.
  if (paired("x-", "x--tracking_output-21.mp4") != dir.filePath("x-_telemetry-21.db") ||
      paired("a--b", "a--b-program_8k_output-with-audio-22.mp4") != dir.filePath("a--b_telemetry-22.db") ||
      paired("a--b", "a--b-program_8k_output-with-audio-lookahead-23.mp4") !=
          dir.filePath("a--b_telemetry-lookahead-23.db") ||
      paired("cup-stitched_output-", "cup-stitched_output--tracking_output-26.mp4") !=
          dir.filePath("cup-stitched_output-_telemetry-26.db") ||
      paired("cup-stitched_output", "cup-stitched_output-tracking_output-24.mp4") !=
          dir.filePath("cup-stitched_output_telemetry-24.db") ||
      paired("cup", "cup-stitched_output-tracking_output-25.mp4") !=
          dir.filePath("cup_telemetry-tracking_output-25.db") ||
      paired("game", "biggame-program_8k_output-with-audio-lookahead-30.mp4") != dir.filePath("game_telemetry-30.db"))
    return 1;
  // The game's id is in the name as the archive catalog writes it: as it stands where it holds a character a
  // pattern would read, with a path separator replaced, and without the white space around it.
  if (paired("a+b", "a+b-program_8k_output-with-audio-lookahead-27.mp4") !=
          dir.filePath("a+b_telemetry-lookahead-27.db") ||
      paired("a/b", "a_b-program_8k_output-with-audio-lookahead-28.mp4") !=
          dir.filePath("a_b_telemetry-lookahead-28.db") ||
      paired(" game ", "game-program_8k_output-with-audio-lookahead-29.mp4") !=
          dir.filePath(QString::fromStdString(hm::recording::TelemetryDatabaseStem(" game ")) + "-lookahead-29.db"))
    return 1;
  const QString path = dir.filePath("tracks.sqlite");
  QString error;
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly))
    return 1;
  file.close();
  hm::recording::Database db(path.toStdString(), true);
  db.Exec(hm::recording::Schema());
  db.Exec("INSERT INTO runs VALUES('run','game','2026-10-08','native','{}','{}',1,'success',3)");
  db.Exec("INSERT INTO runs VALUES('interrupted','game','2026-10-09','native','{}','{}',0,'incomplete',0)");
  db.Exec("INSERT INTO geometries VALUES('run',1,1000,500,'stitched','revision',NULL,NULL,NULL,'{}')");
  for (int i = 1; i <= 3; ++i) {
    const int time = i == 2 ? 1033 : 1000, seek = i == 3 ? 1 : 0;
    db.Exec(
        "INSERT INTO frames VALUES('run'," + std::to_string(i) + ",0," + std::to_string(i) + ",NULL,NULL," +
        std::to_string(time * 1000000) + ",NULL," + std::to_string(seek) + ",0,1,1,1)");
    db.Exec(
        "INSERT INTO tracks VALUES('run'," + std::to_string(i) + ",0,'42'," + std::to_string(i == 3 ? 700 : 200) +
        ",100,100,200,1,0,'{}')");
    db.Exec("INSERT INTO cameras VALUES('run'," + std::to_string(i) + ",'program',100,50,400,300)");
    db.Exec("INSERT INTO replay_frames VALUES('run'," + std::to_string(i) + ",0,0,1000,500,1,1,10,10)");
  }
  if (HighlightTrackingRuns(path, "game", &error) != QStringList{"run"} ||
      !HighlightTrackingRuns(path, "other", &error).isEmpty())
    return 1;
  QVector<HighlightTrackChoice> choices;
  if (!HighlightTrackingChoices(path, "run", "stitched", 1000, 0, &choices, &error) || choices.size() != 2) {
    std::cerr << error.toStdString();
    return 1;
  }
  HighlightAnnotation a;
  a.database = path;
  a.run_id = "run";
  a.archive_path = "archive.mp4";
  a.start_ms = 1000;
  a.end_ms = 2000;
  for (const auto& choice : choices)
    if (choice.seek == 0) {
      if (!CaptureHighlightTrack(&a, choice, "stitched", &error) || a.positions.size() != 2 ||
          a.positions[0].x != .25 || a.positions[1].time_ms != 1033) {
        std::cerr << "Capture crossed seek context\n";
        return 1;
      }
    }
  a.blink = false;
  if (HighlightAnchor(a, 1300)) {
    std::cerr << "Cue bridged recorded gap\n";
    return 1;
  }
  if (!HighlightTrackingChoices(path, "run", "program", 1000, 0, &choices, &error))
    return 1;
  for (const auto& choice : choices)
    if (choice.seek == 0) {
      if (!CaptureHighlightTrack(&a, choice, "program", &error))
        return 1;
      // Rotation is 4 degrees around camera center (300,200), then crop/scale.
      const double radians = 4 * M_PI / 180;
      const double expected = (300 - 50 * std::cos(radians) + 100 * std::sin(radians) - 100) / 400;
      if (std::abs(a.positions[0].x - expected) > 1e-8) {
        std::cerr << "Program rotation/crop mismatch\n";
        return 1;
      }
      const QPointF shoulder(
          (300 - 5 * std::cos(radians) + 95 * std::sin(radians) - 100) / 400,
          (200 - 5 * std::sin(radians) - 95 * std::cos(radians) - 50) / 300);
      if (!choice.box.contains(shoulder)) {
        std::cerr << "Rotated player shoulder excluded from click selection\n";
        return 1;
      }
    }
  if (HighlightTrackingChoices(path, "run", "stitched", 5000, 0, &choices, &error)) {
    std::cerr << "Missing time accepted\n";
    return 1;
  }
  return 0;
}
