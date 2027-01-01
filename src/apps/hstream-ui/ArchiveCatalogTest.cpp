#include "src/apps/hstream-ui/ArchiveCatalog.h"
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include "hstream/src/libs/recording/Database.h"

#include <iostream>

#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>

namespace {

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << "FAIL: " << message << '\n';
  return condition;
}

bool write_file(const QString& path, const QByteArray& contents) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(contents) == contents.size();
}

} // namespace

int main() {
  using hm::ui::ArchiveEntry;
  using hm::ui::ArchiveKindDisplayName;
  using hm::ui::ArchiveSidecarPath;
  using hm::ui::DiscoverArchives;
  using hm::ui::LoadArchiveSidecar;
  using hm::ui::SaveArchiveSidecar;

  bool ok = true;
  QTemporaryDir directory;
  ok &= expect(directory.isValid(), "temporary test directory must be available");
  if (!directory.isValid())
    return 1;
  QDir(directory.path()).mkpath("_hockeymon");
  const auto path_for = [&directory](const QString& name) {
    return directory.filePath(name.endsWith(".hstream-pin") ? "_hockeymon/" + name : name);
  };

  ok &= expect(
      write_file(path_for("gse-16a-tracking_output-with-audio-1.mp4"), "a") &&
          write_file(path_for("gse-16a-program_8k_output-with-audio-2.mp4"), "a") &&
          write_file(path_for("gse-16a-program_4k_output-with-audio-1.mp4"), "a") &&
          write_file(path_for("gse-16a-stitched_output.mp4"), "a") &&
          write_file(path_for("gse-16a-tracking_output-with-audio-9.mp4"), "a") &&
          write_file(path_for("gse-16a-tracking_output-with-audio-9.mp4.hstream-pin"), "pinned") &&
          write_file(path_for("gse-16a-tracking_output-with-audio-8.mp4"), "") &&
          write_file(path_for("gse-16a-tracking_output-partial.mp4"), "a") &&
          write_file(path_for("other-game-tracking_output-with-audio-1.mp4"), "a"),
      "archive fixtures must be writable");

  QVector<ArchiveEntry> archives = DiscoverArchives(directory.path(), "gse-16a");
  ok &= expect(archives.size() == 4, "only well-formed, unpinned, non-empty archives for this game may be discovered");
  if (archives.size() == 4) {
    ok &= expect(
        archives.at(0).kind == "program" && archives.at(0).generation == 2,
        "the newest full-resolution program archive must sort first");
    ok &= expect(
        archives.at(1).kind == "program" && archives.at(1).generation == 1,
        "older generations of the same kind must follow the newest");
    ok &= expect(
        archives.at(2).kind == "program_4k" && archives.at(2).generation == 1,
        "the 4K reduction must rank below the full-resolution program");
    ok &= expect(
        archives.at(3).kind == "stitched" && archives.at(3).generation == 0,
        "an archive without a generation suffix must read as generation zero");
    ok &= expect(
        archives.at(0).game_id == "gse-16a" &&
            archives.at(0).path == path_for("gse-16a-program_8k_output-with-audio-2.mp4"),
        "discovery must report the full path and the requested game id");
    ok &= expect(
        !archives.at(0).start_time_known && archives.at(0).start_time_ms == 0 && archives.at(0).duration_ms == -1,
        "an archive with no sidecar must report an unknown start time");
  }

  {
    QTemporaryDir labeled;
    for (const auto& name : {"game-program_8k_output-with-audio--first-8.mp4",
                             "game-program_8k_output-with-audio--trial_2-10.mp4",
                             "game-program_8k_output-with-audio-9.mp4"})
      ok &= expect(write_file(QDir(labeled.path()).filePath(name), "video"), "Write labeled archive");
    const auto found = DiscoverArchives(labeled.path(), "game");
    ok &= expect(found.size() == 3 && found[0].generation == 10 && found[1].generation == 9 &&
                 found[2].generation == 8, "Labeled archives sort by numeric generation");
  }

  // A game id is free text, so it can hold the characters a shell glob would
  // read as wildcards.
  ok &= expect(
      write_file(path_for("gse[1]?x-tracking_output-with-audio-1.mp4"), "a"),
      "an archive for a game id with glob characters must be writable");
  const QVector<ArchiveEntry> bracketed = DiscoverArchives(directory.path(), "gse[1]?x");
  ok &= expect(
      bracketed.size() == 1 && bracketed.at(0).kind == "program" && bracketed.at(0).generation == 1,
      "a game id with glob characters must still find its archive");
  ok &= expect(
      DiscoverArchives(directory.path(), "gse-16a").size() == 4, "another game's archive must not leak into this one");

  ok &= expect(
      ArchiveSidecarPath("/games/x.mp4") == "/games/x.mp4.hstream-archive.json",
      "the sidecar must sit beside the archive under a predictable name");

  ArchiveEntry saved;
  saved.path = path_for("gse-16a-program_4k_output-with-audio-1.mp4");
  saved.game_id = "gse-16a";
  saved.kind = "program_4k";
  saved.generation = 1;
  saved.start_time_ms = 596000;
  saved.start_time_known = true;
  saved.duration_ms = 172757;
  saved.width = 3840;
  saved.height = 2160;
  QString error;
  ok &= expect(SaveArchiveSidecar(saved, &error), "a sidecar must save durably beside its archive");

  ArchiveEntry loaded;
  ok &= expect(LoadArchiveSidecar(saved.path, &loaded, &error), "a freshly written sidecar must load");
  ok &= expect(
      loaded.start_time_known && loaded.start_time_ms == 596000 && loaded.duration_ms == 172757 &&
          loaded.width == 3840 && loaded.height == 2160 && loaded.game_id == "gse-16a" && loaded.kind == "program_4k",
      "the sidecar round trip must preserve the run offset, duration, and geometry");

  QFile sidecar(ArchiveSidecarPath(saved.path));
  ok &= expect(sidecar.open(QIODevice::ReadOnly), "the written sidecar must be readable");
  const QJsonObject written = QJsonDocument::fromJson(sidecar.readAll()).object();
  sidecar.close();
  ok &= expect(
      written.value("start_time").toString() == "00:09:56",
      "the sidecar must carry a human-readable start time alongside the milliseconds");

  archives = DiscoverArchives(directory.path(), "gse-16a");
  ok &= expect(
      archives.size() == 4 && archives.at(2).start_time_known && archives.at(2).start_time_ms == 596000 &&
          archives.at(2).duration_ms == 172757 && archives.at(2).width == 3840 && archives.at(2).height == 2160,
      "discovery must fold a present sidecar into the entry");
  ok &= expect(
      !QFile::exists(ArchiveSidecarPath(saved.path) + ".partial"),
      "a durable sidecar write must leave no partial file behind");

  ok &= expect(
      write_file(
          ArchiveSidecarPath(saved.path), QJsonDocument(QJsonObject{{"schema", 2}, {"start_time_ms", 1}}).toJson()),
      "an unsupported-schema fixture must be writable");
  ArchiveEntry rejected;
  ok &= expect(
      !LoadArchiveSidecar(saved.path, &rejected, &error) && !error.isEmpty() && !rejected.start_time_known,
      "an unsupported sidecar schema must be refused rather than guessed at");
  ok &= expect(
      write_file(ArchiveSidecarPath(saved.path), QJsonDocument(QJsonObject{{"schema", 1}}).toJson()),
      "a start-time-less fixture must be writable");
  ok &= expect(
      !LoadArchiveSidecar(saved.path, &rejected, &error) && !rejected.start_time_known,
      "a sidecar without a start time must not pass as a known offset");
  ok &= expect(
      !LoadArchiveSidecar(path_for("gse-16a-stitched_output.mp4"), &rejected, &error),
      "a missing sidecar must fail rather than report a zero offset as known");

  ok &= expect(
      write_file(path_for("a_b-tracking_output-with-audio-1.mp4"), "a") &&
          DiscoverArchives(directory.path(), "a/b").size() == 1,
      "game ids containing separators must map onto the same sanitized filenames publication writes");
  ok &= expect(
      DiscoverArchives(directory.path(), "").isEmpty() && DiscoverArchives("", "gse-16a").isEmpty(),
      "discovery without a game or directory must find nothing");

  // An archive is its game's whatever the case of its extension.
  ok &= expect(
      write_file(path_for("game-b-program_4k_output-with-audio-3.MP4"), "a") &&
          write_file(path_for("game-b-stitched_output-with-audio-3.Mp4"), "a"),
      "archives with a capital extension must be writable");
  const QVector<ArchiveEntry> upper = DiscoverArchives(directory.path(), "game-b");
  ok &= expect(
      upper.size() == 2 && upper.at(0).kind == "program_4k" && upper.at(0).generation == 3 &&
          upper.at(0).path == path_for("game-b-program_4k_output-with-audio-3.MP4") && upper.at(1).kind == "stitched" &&
          upper.at(1).generation == 3,
      "an archive named .MP4 must be discovered like one named .mp4");

  // A start that a writer spelled as a real number is the same start; one between two milliseconds is none.
  for (const QByteArray& start : {QByteArray("350000.0"), QByteArray("3.5e5")}) {
    ok &= expect(
        write_file(ArchiveSidecarPath(saved.path), "{\"schema\": 1, \"start_time_ms\": " + start + "}\n"),
        "a real-number start fixture must be writable");
    ArchiveEntry real;
    ok &= expect(
        LoadArchiveSidecar(saved.path, &real, &error) && real.start_time_known && real.start_time_ms == 350000,
        "a sidecar start written 350000.0 must read as 350000 milliseconds");
  }
  ok &= expect(
      write_file(ArchiveSidecarPath(saved.path), "{\"schema\": 1, \"start_time_ms\": 350000.5}\n") &&
          !LoadArchiveSidecar(saved.path, &rejected, &error) && !rejected.start_time_known,
      "a sidecar start between two milliseconds must not pass as a known offset");

  // A game id is trimmed before it is matched, and reported as it was asked for.
  const QVector<ArchiveEntry> spaced = DiscoverArchives(directory.path(), "game-b ");
  ok &= expect(
      spaced.size() == 2 && spaced.at(0).game_id == "game-b " &&
          spaced.at(0).path == path_for("game-b-program_4k_output-with-audio-3.MP4"),
      "a game id with a trailing space must find the game's archives");

  ok &= expect(
      ArchiveKindDisplayName("program") == "Program" && ArchiveKindDisplayName("program_4k") == "4K Program" &&
          ArchiveKindDisplayName("stitched") == "Stitched" && ArchiveKindDisplayName("other") == "other",
      "kind display names must stay readable and pass unknown kinds through");

  QTemporaryDir published;
  ok &= expect(published.isValid(), "published recording test directory must be available");
  const auto recording_database = [&](int generation,
                                      const QString& run,
                                      const QString& game,
                                      bool completed,
                                      const QString& started = "2026-12-08T00:00:00Z",
                                      const QString& prefix = "game",
                                      const QString& label = {}) {
    const QString path = published.filePath(QString("%1_telemetry%2-%3.db").arg(prefix, label).arg(generation));
    if (!write_file(path, ""))
      throw std::runtime_error("Cannot create recording database fixture");
    hm::recording::Database db(path.toStdString(), true);
    db.Exec(hm::recording::Schema());
    hm::recording::Statement insert(
        db.get(),
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "VALUES(?,?,?,?,?,?,?)");
    insert.Bind(1, run.toStdString());
    insert.Bind(2, game.toStdString());
    insert.Bind(3, started.toStdString());
    insert.Bind(4, "hstream");
    insert.Bind(5, "{}");
    insert.Bind(6, "{}");
    insert.Bind(7, completed ? 1 : 0);
    insert.Execute();
  };
  recording_database(2, "run-two", "game", true);
  recording_database(10, "run-ten", "game", true, "2025-01-01T00:00:00Z");
  recording_database(11, "run-incomplete", "game", false);
  recording_database(12, "run-other", "other", true);
  recording_database(1, "run-one", "game", true);
  ok &= expect(
      write_file(published.filePath("game-stitched_output-with-audio-1.mp4"), "one") &&
          write_file(published.filePath("game-stitched_output-with-audio-2.mp4"), "two") &&
          write_file(published.filePath("game-stitched_output-with-audio-10.mp4"), "ten") &&
          write_file(published.filePath("game-stitched_output-1.mp4"), "ambiguous"),
      "recording archive fixtures must be writable");
  const auto recordings = hm::ui::DiscoverCameraRecordings(published.path(), "game");
  ok &= expect(recordings.size() == 3, "discovery includes only completed recordings for the selected game");
  if (recordings.size() == 3) {
    ok &= expect(
        recordings[0].generation == 10 && recordings[0].run_id == "run-ten" &&
            recordings[0].panorama_path.endsWith("-10.mp4"),
        "Latest uses the highest numeric generation rather than timestamps");
    ok &= expect(
        recordings[1].generation == 2 && recordings[1].database_path.endsWith("_telemetry-2.db") &&
            recordings[1].panorama_path.endsWith("-2.mp4"),
        "a recording binds its exact database and stitched generation");
    ok &= expect(
        recordings[2].generation == 1 && recordings[2].run_id == "run-one" && recordings[2].panorama_path.isEmpty(),
        "older generations remain selectable and ambiguous archives stay unbound");
  }
  recording_database(20, "run-merged-a", "game", true);
  {
    const QString path = published.filePath("game_telemetry-20.db");
    hm::recording::Database db(path.toStdString(), true);
    db.Exec(
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "SELECT 'run-merged-b',game_id,started_utc,producer,source_config,effective_config,completed FROM runs");
  }
  recording_database(21, "run-foreign", "game", true, "2026-12-08T00:00:00Z", "foreign");
  ok &= expect(
      write_file(published.filePath("game-stitched_output-with-audio-20.mp4"), "merged") &&
          write_file(published.filePath("game-stitched_output-with-audio-21.mp4"), "foreign"),
      "merged and foreign archive fixtures must be writable");
  const auto ambiguous_identities = hm::ui::DiscoverCameraRecordings(published.path(), "game");
  ok &= expect(ambiguous_identities.size() == 6, "merged and foreign completed runs remain discoverable");
  int merged = 0, foreign = 0;
  for (const auto& entry : ambiguous_identities) {
    if (entry.generation == 20) {
      ++merged;
      ok &= expect(entry.panorama_path.isEmpty(), "a merged database cannot bind one archive to multiple runs");
    }
    if (entry.generation == 21) {
      ++foreign;
      ok &= expect(entry.panorama_path.isEmpty(), "a foreign database prefix cannot borrow the game's archive");
    }
  }
  ok &= expect(merged == 2 && foreign == 1, "merged and foreign fixtures remain visible for explicit media selection");
  QVector<hm::ui::CameraRecordingEntry> merged_only;
  for (const auto& entry : ambiguous_identities)
    if (entry.generation == 20)
      merged_only.push_back(entry);
  ok &= expect(!hm::ui::LatestCameraRecording(merged_only), "a merged database has no automatic Latest candidate");
  ok &= expect(
      hm::ui::DiscoverCameraRecordings(published.path(), "missing").isEmpty(),
      "recording discovery does not borrow another game's telemetry");
  // A run's label stands on its database and on its archive, behind two dashes: its own, or a planned run's
  // `lookahead` and `lookahead_label`. The recording is the game's, with its database's own identity, and binds
  // its stitched archive.
  recording_database(30, "run-planned", "game", true, "2026-12-09T00:00:00Z", "game", "--lookahead");
  recording_database(31, "run-planned-labelled", "game", true, "2026-12-09T00:00:00Z", "game", "--lookahead_trial_2");
  recording_database(32, "run-labelled", "game", true, "2026-12-09T00:00:00Z", "game", "--trial_2");
  ok &= expect(
      write_file(published.filePath("game-stitched_output-with-audio--lookahead-30.mp4"), "planned") &&
          write_file(published.filePath("game-stitched_output-with-audio--lookahead_trial_2-31.mp4"), "planned") &&
          write_file(published.filePath("game-stitched_output-with-audio--trial_2-32.mp4"), "labelled"),
      "a labelled run's archive fixtures must be writable");
  int labelled = 0;
  for (const auto& entry : hm::ui::DiscoverCameraRecordings(published.path(), "game")) {
    if (entry.generation < 30 || entry.generation > 32)
      continue;
    ++labelled;
    const QString label = entry.generation == 30 ? "--lookahead-30"
        : entry.generation == 31                 ? "--lookahead_trial_2-31"
                                                 : "--trial_2-32";
    ok &= expect(
        entry.database_path.endsWith("game_telemetry" + label + ".db") &&
            entry.panorama_path.endsWith("game-stitched_output-with-audio" + label + ".mp4"),
        "a labelled run's recording binds its database and its stitched archive");
  }
  ok &= expect(labelled == 3, "a labelled run's recordings are discovered");
  recording_database(34, "run-duplicate-a", "game", true, "2026-12-09T00:00:00Z", "game");
  recording_database(34, "run-duplicate-b", "game", true, "2026-12-09T00:00:00Z", "foreign");
  recording_database(35, "run-local", "game", true);
  {
    hm::recording::Database db(published.filePath("game_telemetry-35.db").toStdString(), true);
    db.Exec(
        "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
        "SELECT 'run-away','other',started_utc,producer,source_config,effective_config,completed FROM runs");
  }
  ok &= expect(write_file(published.filePath("game-stitched_output-35.mp4"), "mixed"), "mixed-game panorama");
  const auto with_labels = hm::ui::DiscoverCameraRecordings(published.path(), "game");
  ok &= expect(
      !with_labels.isEmpty() && with_labels.front().run_id == "run-local" && with_labels.front().merged &&
          with_labels.front().panorama_path.isEmpty(),
      "a mixed-game database keeps the matching run explicit and its panorama unbound");
  QVector<hm::ui::CameraRecordingEntry> planned_only, duplicate_generations;
  int ordinary = 0;
  for (const auto& entry : with_labels) {
    if (entry.generation == 34)
      duplicate_generations.push_back(entry);
    if (entry.generation == 30 || entry.generation == 31) {
      ok &= expect(entry.planned_camera, "a lookahead recording is marked planned");
      planned_only.push_back(entry);
    }
    if (entry.generation == 32) {
      ++ordinary;
      ok &= expect(!entry.planned_camera, "an ordinary label remains eligible");
    }
  }
  ok &= expect(
      duplicate_generations.size() == 2 && !hm::ui::LatestCameraRecording(duplicate_generations),
      "duplicate generations in separate single-run databases have no automatic Latest candidate");
  const auto latest = hm::ui::LatestCameraRecording(with_labels);
  ok &= expect(latest && latest->generation == 32, "Latest chooses the newest unplanned recording");
  ok &= expect(
      ordinary == 1 && !hm::ui::LatestCameraRecording(planned_only),
      "Latest has no implicit choice when every recording planned its camera");
  return ok ? 0 : 1;
}
