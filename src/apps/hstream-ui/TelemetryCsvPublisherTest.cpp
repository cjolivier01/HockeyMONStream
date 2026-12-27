#include "src/apps/hstream-ui/TelemetryCsvPublisher.h"
#include "hstream/src/libs/common/GameOperationOwner.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <mutex>
#include <thread>

namespace {

bool write_file(const QString& path, const QByteArray& contents) {
  QFile output(path);
  return output.open(QIODevice::WriteOnly | QIODevice::NewOnly) && output.write(contents) == contents.size() &&
      output.flush();
}

bool expect(bool condition, const char* message) {
  if (!condition)
    std::cerr << message << '\n';
  return condition;
}

bool expect_no_staging_files(const QString& directory) {
  bool valid = true;
  for (const QString& entry : QDir(directory).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot)) {
    valid &= expect(!entry.startsWith('.'), "game directory must not retain hidden telemetry staging files");
    valid &= expect(
        !entry.startsWith("hstream-telemetry-stage-v1-"),
        "game directory must not retain owned telemetry staging directories");
  }
  return valid;
}

struct MarkerCloseRace {
  std::mutex mutex;
  std::condition_variable changed;
  bool marker_closed{false};
  bool second_waiting_for_lock{false};
  bool second_acquired_lock{false};
  bool second_was_blocked{false};
};

void pause_after_marker_close(void* context) {
  auto* race = static_cast<MarkerCloseRace*>(context);
  std::unique_lock<std::mutex> lock(race->mutex);
  race->marker_closed = true;
  race->changed.notify_all();
  if (!race->changed.wait_for(lock, std::chrono::seconds(5), [&]() { return race->second_waiting_for_lock; }))
    return;
  race->second_was_blocked =
      !race->changed.wait_for(lock, std::chrono::milliseconds(200), [&]() { return race->second_acquired_lock; });
}

void note_before_publication_lock(void* context) {
  auto* race = static_cast<MarkerCloseRace*>(context);
  std::lock_guard<std::mutex> lock(race->mutex);
  race->second_waiting_for_lock = true;
  race->changed.notify_all();
}

void note_after_publication_lock(void* context) {
  auto* race = static_cast<MarkerCloseRace*>(context);
  std::lock_guard<std::mutex> lock(race->mutex);
  race->second_acquired_lock = true;
  race->changed.notify_all();
}

bool archive_generation_test(const QString& root) {
  const QString game = QDir(root).filePath("generation-game");
  if (!QDir().mkpath(game))
    return false;
  using hm::ui_internal::next_archive_generation;
  bool ok = expect(next_archive_generation(game) == 1, "first archive must start at one");
  for (const auto& name : {"game-tracking_output-with-audio.mp4", "rink_mask_0.png"})
    ok &= write_file(QDir(game).filePath(name), "legacy");
  ok &= expect(next_archive_generation(game) == 1, "legacy bare outputs must allow generation one");
  for (const auto& name :
       {"game-tracking_output-with-audio-1.mp4",
        "game-tracking_output-with-audio-3.mp4",
        "game-stitched_output-with-audio-3.mp4",
        "game-stitched_output-with-audio-4.mp4"})
    ok &= write_file(QDir(game).filePath(name), "old video");
  ok &= expect(next_archive_generation(game) == 5, "tracking and stitched archives must share a high watermark");
  ok &= write_file(QDir(game).filePath("game-program_8k_output-with-audio-7.mp4"), "new Program video");
  ok &=
      expect(next_archive_generation(game) == 8, "8K Program archives must reserve generations alongside legacy files");
  ok &= write_file(QDir(game).filePath("camera-12.csv"), "old CSV");
  ok &= expect(next_archive_generation(game) == 13, "orphan companion must reserve its generation");
  ok &= QFile::link(QDir(game).filePath("missing"), QDir(game).filePath("rink_mask_0-17.png"));
  ok &= expect(next_archive_generation(game) == 18, "dangling mask must reserve its generation");
  ok &= expect(
      !hm::ui_internal::telemetry_csv_destination_paths_available(game, "-17"),
      "mask collisions must prevent publication");
  ok &= write_file(QDir(game).filePath("game-stitched_output-with-audio-1001.mp4"), "old video");
  ok &= expect(next_archive_generation(game) == 1002, "generation count must not stop at 999");
  write_file(QDir(game).filePath("game-program_8k_output-with-audio-camera_trial-1100.mp4"), "archive");
  ok &= expect(next_archive_generation(game) == 1101, "labels must share the archive generation sequence");
  // A run that planned its camera has the label `lookahead`, or `lookahead_label`, on its archives and its database.
  write_file(QDir(game).filePath("game-program_8k_output-with-audio-lookahead-1200.mp4"), "archive");
  ok &= expect(next_archive_generation(game) == 1201, "a planned run's archive must reserve its generation");
  write_file(QDir(game).filePath("game_telemetry-lookahead_camera_trial-1300.db"), "database");
  ok &= expect(next_archive_generation(game) == 1301, "a planned run's database must reserve its generation");
  // The companions carry a label at the same place.
  write_file(QDir(game).filePath("tracking-camera_trial-1400.csv"), "companion");
  ok &= expect(next_archive_generation(game) == 1401, "a labelled companion must reserve its generation");
  write_file(QDir(game).filePath("rink_mask_0-camera_trial-1500.png"), "mask");
  ok &= expect(next_archive_generation(game) == 1501, "a labelled mask must reserve its generation");
  // A label is one word behind one dash: a name with two dashes there, or two words, is none of these files.
  for (const char* name :
       {"game-program_8k_output-with-audio--camera_trial-1600.mp4",
        "game_telemetry--camera_trial-1700.db",
        "tracking--camera_trial-1800.csv",
        "rink_mask_0-a-b-1900.png"})
    write_file(QDir(game).filePath(name), "other");
  ok &= expect(next_archive_generation(game) == 1501, "a name that holds no label's form reserves nothing");
  write_file(QDir(game).filePath("game_telemetry-2000.sqlite3"), "database");
  ok &= expect(next_archive_generation(game) == 2001, "a sqlite3 database must reserve its generation");
  return ok;
}

struct RinkMaskReuse {
  QByteArray working_directory;
  bool blocked{false};
  bool linked{false};
};

void try_reuse_rink_mask(void* context) {
  auto* reuse = static_cast<RinkMaskReuse*>(context);
  const int directory_fd = ::open(reuse->working_directory.constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory_fd < 0)
    return;
  const int lock_fd = ::openat(directory_fd, ".hstream-telemetry.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (lock_fd >= 0) {
    if (::flock(lock_fd, LOCK_EX | LOCK_NB) == 0) {
      reuse->linked = ::linkat(directory_fd, "rink_mask_0-3.png", directory_fd, "rink_mask_0-4.png", 0) == 0;
    } else {
      reuse->blocked = errno == EWOULDBLOCK;
    }
    ::close(lock_fd);
  }
  ::close(directory_fd);
}

bool replay_publication_test(const QString& root) {
  const QString working = QDir(root).filePath("replay-working");
  const QString game = QDir(root).filePath("replay-game");
  if (!QDir().mkpath(working) || !QDir().mkpath(game))
    return false;
  QJsonObject compatibility;
  for (const auto& stem : {"tracking", "detections", "camera", "camera_fast"}) {
    const QString filename = QString(stem) + "-3.csv";
    if (!write_file(QDir(working).filePath(filename), "1,2,3,4,5\n"))
      return false;
    compatibility[QString(stem) + "_csv"] = QJsonObject{{"file", filename}};
  }
  const QStringList configs = {
      "play_tracker_source-3.yaml", "play_tracker_effective-3.yaml", "play_tracker_runtime_tuning-3-1.yaml"};
  for (const auto& name : configs) {
    if (!write_file(QDir(working).filePath(name), "play-tracker: {}\n"))
      return false;
  }
  const QByteArray events =
      "Event,SampleBoundary,Kind,Key,Value,Artifact\n"
      "0,1,base-config,config-file,\"path,with,commas\",play_tracker_source-3.yaml\n"
      "1,12,runtime-tuning,runtime-tuning-config-file,\"a\"\"b\",play_tracker_runtime_tuning-3-1.yaml\n";
  if (!write_file(QDir(working).filePath("hstream_config_events-3.csv"), events) ||
      !write_file(QDir(working).filePath("hstream_frame_index-3.csv"), "index\n") ||
      !write_file(QDir(working).filePath("hstream_replay-3.jsonl"), "{\"schema\":1}\n"))
    return false;
  if (!write_file(QDir(working).filePath("rink_mask_0-3.png"), "run mask"))
    return false;
  QJsonObject manifest{
      {"completed", true},
      {"publication_state", "committed"},
      {"hm_compatibility", compatibility},
      {"sidecars",
       QJsonObject{
           {"frame_index", "hstream_frame_index-3.csv"},
           {"config_events", "hstream_config_events-3.csv"},
           {"replay", "hstream_replay-3.jsonl"},
           {"rink_mask", "rink_mask_0-3.png"}}},
      {"config_provenance", QJsonObject{{"source_artifact", configs[0]}, {"effective_artifact", configs[1]}}}};
  const QString path = QDir(working).filePath("hstream_telemetry-3.json");
  if (!write_file(path, QJsonDocument(manifest).toJson()))
    return false;
  hm::ui_internal::TelemetryCsvPublicationTestHooks hooks;
  hooks.force_named_temporary_files = true;
  RinkMaskReuse reuse{QFile::encodeName(working)};
  hooks.callback_context = &reuse;
  hooks.after_staging_copy = try_reuse_rink_mask;
  const auto result = hm::ui_internal::publish_telemetry_csvs(path, game, "-8", &hooks);
  bool ok = expect(result.ok, result.error.toStdString().c_str()) &&
      expect(result.published_paths.size() == 12, "replay publication must include manifest and every config artifact");
  ok &= expect(reuse.blocked && !reuse.linked, "mask reuse must wait while publication validates its working snapshot");
  try_reuse_rink_mask(&reuse);
  ok &= expect(reuse.linked, "mask reuse must proceed after publication releases its source snapshot lock");
  hooks.after_staging_copy = nullptr;
  QFile copied_manifest(QDir(game).filePath("hstream_telemetry-8.json"));
  ok &= expect(copied_manifest.open(QIODevice::ReadOnly), "copied replay manifest must be readable");
  const auto published = QJsonDocument::fromJson(copied_manifest.readAll()).object();
  QFile mask(QDir(game).filePath("rink_mask_0-8.png"));
  ok &= expect(
      mask.open(QIODevice::ReadOnly) && mask.readAll() == "run mask" &&
          published.value("sidecars").toObject().value("rink_mask").toString() == "rink_mask_0-8.png",
      "published rink mask and manifest must match the video suffix");
  ok &= expect(
      published.value("sidecars").toObject().value("replay").toString() == "hstream_replay-8.jsonl",
      "copied manifest must point to published replay generation");
  ok &= expect(
      published.value("config_provenance").toObject().value("source_artifact").toString() ==
          "play_tracker_source-8.yaml",
      "copied config paths must use destination generation");
  QFile copied_events(QDir(game).filePath("hstream_config_events-8.csv"));
  ok &= expect(copied_events.open(QIODevice::ReadOnly), "copied config events must be readable");
  const QByteArray copied_contents = copied_events.readAll();
  ok &= expect(
      copied_contents.contains("play_tracker_runtime_tuning-8-1.yaml") &&
          copied_contents.contains("\"path,with,commas\"") && copied_contents.contains("\"a\"\"b\""),
      "event rewrite must preserve quoted values and remap referenced tuning artifacts");
  ok &= expect(
      QFileInfo::exists(QDir(game).filePath("play_tracker_runtime_tuning-8-1.yaml")),
      "referenced runtime tuning must be published");
  QFile original_events(QDir(working).filePath("hstream_config_events-3.csv"));
  ok &= expect(
      original_events.open(QIODevice::ReadOnly) && original_events.readAll() == events,
      "publication must preserve original working provenance");
  ok &= expect_no_staging_files(game);
  const QString collision = QDir(root).filePath("replay-collision");
  QDir().mkpath(collision);
  write_file(QDir(collision).filePath("hstream_replay-8.jsonl"), "existing");
  ok &= expect(
      !hm::ui_internal::telemetry_csv_destination_paths_available(collision, "-8"),
      "orphan replay metadata must reserve its generation");
  const auto failed = hm::ui_internal::publish_telemetry_csvs(path, collision, "-8", &hooks);
  ok &= expect(
      !failed.ok && !QFileInfo::exists(QDir(collision).filePath("tracking-8.csv")),
      "replay collision must prevent the tracking commit");
  ok &= expect_no_staging_files(collision);
  return ok;
}

} // namespace

int main(int argc, char** argv) {
  // Opt-in integration exercise against a real completed recording. The
  // published manifest can then be passed to playtracker_replay_test --recording.
  if (argc == 5 && std::string(argv[1]) == "--publish") {
    const QString destination = QString::fromLocal8Bit(argv[3]);
    if (!QDir().mkpath(destination))
      return 1;
    const auto result = hm::ui_internal::publish_telemetry_csvs(
        QString::fromLocal8Bit(argv[2]), destination, QString::fromLocal8Bit(argv[4]));
    if (!result.ok)
      std::cerr << result.error.toStdString() << '\n';
    return result.ok ? 0 : 1;
  }
  QTemporaryDir root;
  if (!expect(root.isValid(), "temporary directory must be available"))
    return 1;
  if (!archive_generation_test(root.path()))
    return 1;
  const QString working = QDir(root.path()).filePath("working/game");
  const QString game = QDir(root.path()).filePath("game");
  if (!expect(QDir().mkpath(working) && QDir().mkpath(game), "test directories must be created"))
    return 1;

  const std::array<QString, 6> stems = {
      "tracking", "detections", "camera", "camera_fast", "hstream_frame_index", "hstream_config_events"};
  for (const QString& stem : stems) {
    if (!expect(
            write_file(QDir(working).filePath(stem + "-7.csv"), (stem + " contents\n").toUtf8()),
            "working telemetry fixture must be written")) {
      return 1;
    }
  }
  const QByteArray manifest = R"json({
  "publication_state": "committed",
  "completed": true,
  "eligible_for_training": false,
  "hm_compatibility": {
    "tracking_csv": {"file": "tracking-7.csv"},
    "detections_csv": {"file": "detections-7.csv"},
    "camera_csv": {"file": "camera-7.csv"},
    "camera_fast_csv": {"file": "camera_fast-7.csv"}
  },
  "sidecars": {
    "frame_index": "hstream_frame_index-7.csv",
    "config_events": "hstream_config_events-7.csv"
  }
})json";
  const QString manifest_path = QDir(working).filePath("hstream_telemetry-7.json");
  if (!expect(write_file(manifest_path, manifest), "telemetry manifest fixture must be written"))
    return 1;

  bool valid = expect(
      hm::ui_internal::telemetry_csv_destination_paths_available(game, "-2"),
      "an unused telemetry suffix must be available before archive publication");
  hm::ui_internal::TelemetryCsvPublicationTestHooks named_fallback;
  named_fallback.force_named_temporary_files = true;
  {
    namespace op = hm::game_operation;
    const auto revoked_game = QDir(root.path()).filePath("revoked-game").toStdString();
    QDir().mkpath(QString::fromStdString(revoked_game));
    struct Recovery {
      std::string game;
      op::Owner owner;
      bool revoked{false};
    } recovery{revoked_game, op::LocalOwner("pipeline", "csv-owner", "csv-owner-token")};
    {
      auto lock = op::Lock::Acquire(revoked_game);
      if (!expect(lock.ok() && (*lock)->Claim(recovery.owner).ok(), "Claim CSV owner"))
        return 1;
    }
    op::RegisterAuthorization(revoked_game, recovery.owner.token);
    auto hooks = named_fallback;
    hooks.callback_context = &recovery;
    hooks.after_staging_copy = [](void* context) {
      auto& recovery = *static_cast<Recovery*>(context);
      auto lock = op::Lock::Acquire(recovery.game, false);
      recovery.revoked =
          lock.ok() && (*lock)->Recover(recovery.owner.token, recovery.owner.revision, true, "after copy").ok();
    };
    const auto denied =
        hm::ui_internal::publish_telemetry_csvs(manifest_path, QString::fromStdString(revoked_game), "-1", &hooks);
    valid &= expect(recovery.revoked && !denied.ok, "Revocation during CSV copy denies publication");
    valid &= expect(
        QDir(QString::fromStdString(revoked_game)).entryList({"*.csv"}, QDir::Files).empty(),
        "Revoked CSVs stay unpublished");
    valid &= expect(QFileInfo::exists(manifest_path), "Revoked CSV working inputs retained");
    op::ForgetAuthorization(revoked_game, recovery.owner.token);
  }
  const auto published = hm::ui_internal::publish_telemetry_csvs(manifest_path, game, "-2");
  valid &= expect(published.ok, published.error.toStdString().c_str()) &&
      expect(published.published_paths.size() == 6, "all six CSVs must be copied");
  valid &= expect(
      !hm::ui_internal::telemetry_csv_destination_paths_available(game, "-2"),
      "a suffix with existing telemetry inputs must be skipped when naming the archive");
  for (const QString& stem : stems) {
    const QString source = QDir(working).filePath(stem + "-7.csv");
    const QString destination = QDir(game).filePath(stem + "-2.csv");
    struct stat source_stat{};
    struct stat destination_stat{};
    valid &= expect(QFileInfo::exists(destination), "non-hidden game CSV must exist");
    valid &= expect(
        ::stat(QFile::encodeName(source).constData(), &source_stat) == 0 &&
            ::stat(QFile::encodeName(destination).constData(), &destination_stat) == 0 &&
            (source_stat.st_dev != destination_stat.st_dev || source_stat.st_ino != destination_stat.st_ino),
        "game CSV must be a copy, not a hard link to working storage");
  }
  valid &= expect(
      hm::ui_internal::finalized_archive_csv_suffix(
          QDir(game).filePath("sabercats-16a-tracking_output-with-audio-2.mp4"), "sabercats-16a") == "-2",
      "CSV suffix must match the finalized video suffix");
  valid &= expect(
      hm::ui_internal::finalized_archive_csv_suffix(
          QDir(game).filePath("sabercats-16a-tracking_output-with-audio.mp4"), "sabercats-16a") == "",
      "legacy unnumbered video names remain readable");
  valid &= expect(
      hm::ui_internal::finalized_archive_csv_suffix(
          QDir(game).filePath("sabercats-16a-program_8k_output-with-audio-8.mp4"), "sabercats-16a") == "-8",
      "8K Program archives must retain their telemetry generation");
  for (const QString& suffix : {QString(""), QString("-0"), QString("-000")}) {
    valid &= expect(
        !hm::ui_internal::telemetry_csv_destination_paths_available(game, suffix),
        "new publication must require a positive version");
    valid &= expect(
        !hm::ui_internal::publish_telemetry_csvs(manifest_path, game, suffix).ok,
        "CSV publication must reject unnumbered and zero versions");
  }
  valid &= expect(
      hm::ui_internal::finalized_archive_csv_suffix(QDir(game).filePath("unrelated.mp4"), "sabercats-16a").isNull(),
      "unrelated video names must not produce a CSV suffix");
  valid &= expect(
      hm::ui_internal::finalized_archive_csv_suffix(
          QDir(game).filePath("sabercats-16a-program_8k_output-with-audio-lookahead-9.mp4"), "sabercats-16a") == "-9" &&
          hm::ui_internal::finalized_archive_csv_suffix(
              QDir(game).filePath("sabercats-16a-program_8k_output-with-audio-lookahead_trial-10.mp4"),
              "sabercats-16a") == "-10" &&
          hm::ui_internal::finalized_archive_csv_suffix(
              QDir(game).filePath("sabercats-16a-program_8k_output-with-audio-trial-11.mp4"), "sabercats-16a") == "-11",
      "a labelled archive's number is read behind its label");
  valid &= expect(
      hm::ui_internal::finalized_archive_csv_suffix(
          QDir(game).filePath("sabercats-16a-program_8k_output-with-audio--trial-12.mp4"), "sabercats-16a")
              .isNull() &&
          hm::ui_internal::finalized_archive_csv_suffix(
              QDir(game).filePath("sabercats-16a-program_8k_output-with-audio-a-b-12.mp4"), "sabercats-16a")
              .isNull() &&
          hm::ui_internal::finalized_archive_csv_suffix(
              QDir(game).filePath("sabercats-16a-program_8k_output-with-audio-7-12.mp4"), "sabercats-16a")
              .isNull(),
      "two dashes, two words and two numbers are no label");

  const QString fallback_game = QDir(root.path()).filePath("fallback-game");
  valid &= expect(QDir().mkpath(fallback_game), "named fallback game directory must be created");
  const auto fallback_published =
      hm::ui_internal::publish_telemetry_csvs(manifest_path, fallback_game, "-6", &named_fallback);
  valid &= expect(fallback_published.ok, fallback_published.error.toStdString().c_str()) &&
      expect(fallback_published.published_paths.size() == 6, "named fallback must copy all six CSVs");
  for (const QString& stem : stems) {
    valid &=
        expect(QFileInfo::exists(QDir(fallback_game).filePath(stem + "-6.csv")), "named fallback game CSV must exist");
  }
  valid &= expect_no_staging_files(fallback_game);

  const QString symlink_target_game = QDir(root.path()).filePath("symlink-target-game");
  const QString symlink_game = QDir(root.path()).filePath("symlink-game");
  valid &= expect(QDir().mkpath(symlink_target_game), "symlink target game directory must be created");
  valid &= expect(
      ::symlink(QFile::encodeName(symlink_target_game).constData(), QFile::encodeName(symlink_game).constData()) == 0,
      "symlink game directory must be created");
  valid &= expect(
      hm::ui_internal::telemetry_csv_destination_paths_available(symlink_game, "-4"),
      "an unused telemetry suffix must be available through a symlinked game directory");
  const auto symlink_published = hm::ui_internal::publish_telemetry_csvs(manifest_path, symlink_game, "-4");
  valid &= expect(symlink_published.ok, symlink_published.error.toStdString().c_str()) &&
      expect(QFileInfo::exists(QDir(symlink_target_game).filePath("tracking-4.csv")), "symlink target CSV must exist");
  valid &= expect(
      !hm::ui_internal::telemetry_csv_destination_paths_available(symlink_game, "-4"),
      "a published telemetry suffix must be unavailable through a symlinked game directory");

  const QString unowned_game = QDir(root.path()).filePath("unowned-game");
  const QString unowned_stage =
      QDir(unowned_game).filePath("hstream-telemetry-stage-v1-00000000000000000000000000000000");
  const QString unowned_marker = QDir(unowned_stage).filePath("ownership");
  valid &= expect(QDir().mkpath(unowned_stage), "unowned staging-like directory must be created");
  valid &= expect(write_file(unowned_marker, "unowned contents\n"), "unowned staging-like marker must be written");
  const auto preserved_unowned =
      hm::ui_internal::publish_telemetry_csvs(manifest_path, unowned_game, "-8", &named_fallback);
  QFile unowned_marker_file(unowned_marker);
  const bool unowned_marker_opened = unowned_marker_file.open(QIODevice::ReadOnly);
  valid &= expect(preserved_unowned.ok, preserved_unowned.error.toStdString().c_str());
  valid &= expect(
      unowned_marker_opened && unowned_marker_file.readAll() == "unowned contents\n",
      "publication recovery must preserve staging-like state without a valid ownership marker");

  const QString recovery_game = QDir(root.path()).filePath("recovery-game");
  valid &= expect(QDir().mkpath(recovery_game), "crash recovery game directory must be created");
  hm::ui_internal::TelemetryCsvPublicationTestHooks abandoned_staging = named_fallback;
  abandoned_staging.abandon_named_staging_after_copy = true;
  const auto abandoned =
      hm::ui_internal::publish_telemetry_csvs(manifest_path, recovery_game, "-6", &abandoned_staging);
  valid &= expect(!abandoned.ok, "simulated interruption must abandon owned staging state");
  valid &= expect(
      QDir(recovery_game)
              .entryList(QStringList{"hstream-telemetry-stage-v1-*"}, QDir::Dirs | QDir::NoDotAndDotDot)
              .size() == 1,
      "simulated interruption must leave one recoverable staging directory");
  const auto recovered = hm::ui_internal::publish_telemetry_csvs(manifest_path, recovery_game, "-7", &named_fallback);
  valid &= expect(recovered.ok, recovered.error.toStdString().c_str());
  valid &= expect_no_staging_files(recovery_game);
  for (const QString& stem : stems) {
    valid &= expect(
        !QFileInfo::exists(QDir(recovery_game).filePath(stem + "-6.csv")),
        "recovery must not publish the abandoned suffix");
    valid &= expect(
        QFileInfo::exists(QDir(recovery_game).filePath(stem + "-7.csv")),
        "new-suffix publication must succeed after stale staging recovery");
  }

  const QString concurrent_game = QDir(root.path()).filePath("concurrent-game");
  valid &= expect(QDir().mkpath(concurrent_game), "concurrent publication game directory must be created");
  MarkerCloseRace marker_close_race;
  hm::ui_internal::TelemetryCsvPublicationTestHooks first_concurrent = named_fallback;
  first_concurrent.callback_context = &marker_close_race;
  first_concurrent.after_named_marker_close = pause_after_marker_close;
  hm::ui_internal::TelemetryCsvPublicationTestHooks second_concurrent = named_fallback;
  second_concurrent.callback_context = &marker_close_race;
  second_concurrent.before_publication_lock = note_before_publication_lock;
  second_concurrent.after_publication_lock = note_after_publication_lock;
  hm::ui_internal::TelemetryCsvPublicationResult first_concurrent_result;
  hm::ui_internal::TelemetryCsvPublicationResult second_concurrent_result;
  std::thread first_publisher([&]() {
    first_concurrent_result =
        hm::ui_internal::publish_telemetry_csvs(manifest_path, concurrent_game, "-9", &first_concurrent);
  });
  {
    std::unique_lock<std::mutex> lock(marker_close_race.mutex);
    valid &= expect(
        marker_close_race.changed.wait_for(
            lock, std::chrono::seconds(5), [&]() { return marker_close_race.marker_closed; }),
        "first publisher must reach the closed-marker cleanup window");
  }
  std::thread second_publisher([&]() {
    second_concurrent_result =
        hm::ui_internal::publish_telemetry_csvs(manifest_path, concurrent_game, "-10", &second_concurrent);
  });
  first_publisher.join();
  second_publisher.join();
  valid &= expect(first_concurrent_result.ok, first_concurrent_result.error.toStdString().c_str());
  valid &= expect(second_concurrent_result.ok, second_concurrent_result.error.toStdString().c_str());
  valid &= expect(
      marker_close_race.second_was_blocked,
      "a second publisher must remain blocked while the first removes its closed ownership marker");
  struct stat publication_lock_info{};
  valid &= expect(
      ::stat(
          QFile::encodeName(QDir(concurrent_game).filePath("hstream-telemetry-publication.lock")).constData(),
          &publication_lock_info) == 0 &&
          S_ISREG(publication_lock_info.st_mode) && (publication_lock_info.st_mode & 0777) == (S_IRUSR | S_IWUSR) &&
          publication_lock_info.st_nlink == 1 && publication_lock_info.st_size == 0,
      "publication serialization must use a persistent, private regular lock file");
  valid &= expect_no_staging_files(concurrent_game);

  const auto collision = hm::ui_internal::publish_telemetry_csvs(manifest_path, game, "-2", &named_fallback);
  valid &= expect(!collision.ok, "copy publication must never replace an existing game CSV");
  valid &= expect_no_staging_files(game);

  const QString tracking_source = QDir(working).filePath("tracking-7.csv");
  const QString saved_tracking_source = tracking_source + ".saved";
  valid &= expect(QFile::rename(tracking_source, saved_tracking_source), "tracking source must be hidden from copier");
  const auto incomplete_copy = hm::ui_internal::publish_telemetry_csvs(manifest_path, game, "-3", &named_fallback);
  valid &= expect(!incomplete_copy.ok, "a missing source must fail named fallback publication");
  valid &= expect_no_staging_files(game);
  for (const QString& stem : stems) {
    valid &= expect(
        !QFileInfo::exists(QDir(game).filePath(stem + "-3.csv")), "a copy failure must not publish any game CSV");
  }
  valid &= expect(QFile::rename(saved_tracking_source, tracking_source), "tracking source fixture must be restored");

  const QString rollback_game = QDir(root.path()).filePath("rollback-game");
  valid &= expect(QDir().mkpath(rollback_game), "rollback test game directory must be created");
  const QString foreign_tracking = QDir(rollback_game).filePath("tracking-4.csv");
  valid &= expect(write_file(foreign_tracking, "foreign tracking\n"), "foreign tracking fixture must be written");
  const auto tracking_collision =
      hm::ui_internal::publish_telemetry_csvs(manifest_path, rollback_game, "-4", &named_fallback);
  QFile foreign_tracking_file(foreign_tracking);
  const bool foreign_tracking_opened = foreign_tracking_file.open(QIODevice::ReadOnly);
  valid &= expect(!tracking_collision.ok, "tracking collision must fail the whole CSV publication");
  valid &= expect(
      foreign_tracking_opened && foreign_tracking_file.readAll() == "foreign tracking\n",
      "tracking collision must preserve the existing discovery marker");
  for (const QString& stem : stems) {
    if (stem == "tracking")
      continue;
    valid &= expect(
        !QFileInfo::exists(QDir(rollback_game).filePath(stem + "-4.csv")),
        "tracking collision must roll back every copied companion CSV");
  }

  valid &= expect_no_staging_files(rollback_game);

  const QString ambiguous_game = QDir(root.path()).filePath("ambiguous-game");
  valid &= expect(QDir().mkpath(ambiguous_game), "ambiguous rollback game directory must be created");
  hm::ui_internal::TelemetryCsvPublicationTestHooks ambiguous_rollback = named_fallback;
  ambiguous_rollback.fail_tracking_commit_sync = true;
  ambiguous_rollback.rollback_identity_error_filename = "tracking-5.csv";
  const auto ambiguous =
      hm::ui_internal::publish_telemetry_csvs(manifest_path, ambiguous_game, "-5", &ambiguous_rollback);
  valid &= expect(!ambiguous.ok, "an ambiguous tracking rollback must report publication failure");
  valid &= expect(
      ambiguous.error.contains("retaining complete telemetry set"),
      "ambiguous tracking rollback must report that the complete set was retained");
  for (const QString& stem : stems) {
    valid &= expect(
        QFileInfo::exists(QDir(ambiguous_game).filePath(stem + "-5.csv")),
        "ambiguous tracking rollback must retain every companion CSV");
  }
  valid &= expect_no_staging_files(ambiguous_game);
  valid &= replay_publication_test(root.path());
  return valid ? 0 : 1;
}
