#include "src/apps/hstream-ui/TelemetryDbPublisher.h"
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#include <QtCore/QCoreApplication>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QTemporaryDir>
#include <chrono>
#include <future>
#include <iostream>
#include <stdexcept>
#include "hstream/src/gst-plugins/gst-videoprep/playtracker/PlayTrackerTelemetryDb.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/recording/Database.h"
#include "src/apps/hstream-ui/TelemetryCsvPublisher.h"
using namespace hm::playtracker;
using namespace hm::ui_internal;
void check(bool condition, const std::string& message) {
  if (!condition)
    throw std::runtime_error(message);
}
void check_inventory(const QString& game, const QStringList& outputs) {
  QFile manifest(QDir(game).filePath("_hockeymon/manifest.json"));
  check(manifest.open(QIODevice::ReadOnly), "publication inventory is readable");
  const auto document = QJsonDocument::fromJson(manifest.readAll());
  check(document.isObject() && document.object().value("files").isArray(), "publication inventory is valid JSON");
  QStringList published;
  for (const auto& value : document.object().value("files").toArray()) {
    const auto entry = value.toObject();
    const auto path = entry.value("path").toString();
    check(QFileInfo::exists(QDir(game).filePath(path)), "inventory cannot retain deleted staging files");
    if (entry.value("role").toString() == "published")
      published.append(path);
  }
  for (const auto& output : outputs)
    check(published.contains(QFileInfo(output).fileName()), "inventory must retain the completed database");
}
int main(int argc, char** argv) {
  QCoreApplication app(argc, argv);
  try {
    QTemporaryDir root;
    check(root.isValid(), "temporary directory");
    const QString work = root.filePath("work"), game = root.filePath("game");
    QDir().mkpath(game);
    PlayTrackerTelemetryDb writer;
    check(writer.Start(work.toStdString(), {"s", "s"}, {"e", "e"}, {}, 2048, "game-one").ok(), "writer");
    const QString source = QString::fromStdString(writer.output_manifest());
    check(!publish_telemetry_database(source, game).ok, "reject incomplete source");
    TelemetrySample s;
    s.width = 100;
    s.height = 50;
    s.pts_ns = 0;
    s.policy_boxes.push_back({0, 0, 90, 40});
    check(writer.TryEnqueue(s), "sample");
    writer.MarkRunOutcome(TelemetryRunOutcome::kEndOfStream);
    writer.Stop();
    const auto first = publish_telemetry_database(source, game, QString("-2"));
    check(first.ok, first.error.toStdString());
    check_inventory(game, first.published_paths);
    check(
        QDir(game).entryList(QDir::Files) == QStringList{"game-one_telemetry-2.db"},
        "one database copied with recorded game ID and exact suffix");
    check(!telemetry_csv_destination_paths_available(game, "-2"), "video suffix selection sees database collisions");
    check(!publish_telemetry_database(source, game, QString("-2")).ok, "cannot overwrite previous recording");
    check(!publish_telemetry_database(source, game, QString("/../bad")).ok, "reject invalid suffix");
    for (const QString& suffix : {QString(""), QString("-0"), QString("-000")})
      check(!publish_telemetry_database(source, game, suffix).ok, "reject unnumbered and zero versions");
    const QString fresh_game = root.filePath("fresh-game");
    check(QDir().mkpath(fresh_game), "fresh game directory");
    const auto initial = publish_telemetry_database(source, fresh_game);
    check(initial.ok && initial.published_paths.front().endsWith("game-one_telemetry-1.db"), "first version is one");
    const auto padded = publish_telemetry_database(source, fresh_game, QString("-007"));
    check(
        padded.ok && padded.published_paths.front().endsWith("game-one_telemetry-007.db"),
        "preserve positive suffix spelling");
    check_inventory(fresh_game, initial.published_paths + padded.published_paths);
    const QString concurrent_game = root.filePath("concurrent-game");
    check(QDir().mkpath(concurrent_game), "concurrent publication directory");
    check(QDir(concurrent_game).mkpath("_hockeymon"), "publication state directory");
    const QByteArray lock_path =
        QFile::encodeName(QDir(concurrent_game).filePath("_hockeymon/.hm-output-publication.lock"));
    const int lock_fd = open(lock_path.constData(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    check(lock_fd >= 0 && flock(lock_fd, LOCK_EX) == 0, "hold shared publication lock");
    auto plain_job = std::async(
        std::launch::async, [&] { return publish_telemetry_database(source, concurrent_game, QString("-1")); });
    auto padded_job = std::async(
        std::launch::async, [&] { return publish_telemetry_database(source, concurrent_game, QString("-001")); });
    const bool plain_waiting = plain_job.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout;
    const bool padded_waiting = padded_job.wait_for(std::chrono::milliseconds(100)) == std::future_status::timeout;
    close(lock_fd);
    const auto plain_result = plain_job.get(), padded_result = padded_job.get();
    check(plain_waiting && padded_waiting, "database publishers honor the shared publication lock");
    check(plain_result.ok != padded_result.ok, "concurrent spellings cannot publish the same numeric version");
    check_inventory(concurrent_game, plain_result.ok ? plain_result.published_paths : padded_result.published_paths);
    check(QDir(concurrent_game).entryList({"*.db"}, QDir::Files).size() == 1, "one numeric version is visible");
    const QString symlink_target_game = root.filePath("symlink-target-game");
    const QString symlink_game = root.filePath("symlink-game");
    check(QDir().mkpath(symlink_target_game), "symlink target game directory");
    check(
        ::symlink(QFile::encodeName(symlink_target_game).constData(), QFile::encodeName(symlink_game).constData()) == 0,
        "symlink game directory");
    check(telemetry_csv_destination_paths_available(symlink_game, "-5"), "symlinked game directory suffix preflight");
    const auto through_symlink = publish_telemetry_database(source, symlink_game, QString("-5"));
    check(through_symlink.ok, through_symlink.error.toStdString());
    check_inventory(symlink_game, through_symlink.published_paths);
    check(
        QFileInfo::exists(QDir(symlink_target_game).filePath("game-one_telemetry-5.db")),
        "database published through symlinked game directory");
    check(
        !telemetry_csv_destination_paths_available(symlink_game, "-5"),
        "symlinked game directory suffix collision is visible after database publication");
    const auto second = publish_telemetry_database(source, game);
    check(
        second.ok && second.published_paths.front().endsWith("game-one_telemetry-3.db"),
        "standalone publication chooses an available suffix");
    const auto third = publish_telemetry_database(source, game);
    check(third.ok && third.published_paths.front().endsWith("game-one_telemetry-4.db"), "standalone next generation");
    QFile legacy(root.filePath("game/hstream_telemetry-12.db"));
    check(legacy.open(QIODevice::WriteOnly), "reserve legacy generation");
    legacy.close();
    check(!telemetry_csv_destination_paths_available(game, "-12"), "legacy database suffix remains occupied");
    check(!publish_telemetry_database(source, game, QString("-12")).ok, "reject fixed legacy database generation");
    check(
        !publish_telemetry_database(source, game, QString("-0012")).ok,
        "leading zeroes cannot bypass legacy generation collision");
    check(!QFileInfo::exists(QDir(game).filePath("game-one_telemetry-12.db")), "collision leaves no new marker");
    const auto after_legacy = publish_telemetry_database(source, game);
    check(
        after_legacy.ok && after_legacy.published_paths.front().endsWith("game-one_telemetry-13.db"),
        "numbering advances beyond legacy database generations");
    QFile sqlite_alias(root.filePath("game/hm_telemetry-014.sqlite"));
    check(sqlite_alias.open(QIODevice::WriteOnly), "reserve legacy SQLite generation");
    sqlite_alias.close();
    check(!publish_telemetry_database(source, game, QString("-14")).ok, "reject legacy SQLite generation alias");
    const QString sqlite3_source = root.filePath("recording.sqlite3");
    check(QFile::link(source, sqlite3_source), "link sqlite3 recording source");
    const auto through_dispatch = publish_telemetry_csvs(sqlite3_source, game, "-15");
    check(
        through_dispatch.ok && through_dispatch.published_paths.front().endsWith("game-one_telemetry-15.db"),
        "sqlite3 dispatch uses native database publication");
    hm::recording::Database copy(first.published_paths.front().toStdString());
    hm::recording::Database original(source.toStdString());
    hm::recording::Statement a(copy.get(), "SELECT run_id FROM runs"), b(original.get(), "SELECT run_id FROM runs");
    check(a.Next() && b.Next() && a.Text(0) == b.Text(0), "publication preserves recording GUID");
    namespace op = hm::game_operation;
    const auto revoked_game = root.filePath("revoked-game").toStdString();
    QDir().mkpath(QString::fromStdString(revoked_game));
    auto owner = op::LocalOwner("pipeline", "db-owner", "db-owner-token");
    {
      auto lock = op::Lock::Acquire(revoked_game);
      check(lock.ok() && (*lock)->Claim(owner).ok(), "Claim database owner");
      check((*lock)->Recover(owner.token, owner.revision, true, "test").ok(), "Revoke database owner");
    }
    op::RegisterAuthorization(revoked_game, owner.token);
    check(
        !publish_telemetry_database(source, QString::fromStdString(revoked_game)).ok,
        "Revoked database publication refused");
    check(
        QDir(QString::fromStdString(revoked_game)).entryList({"*.db"}, QDir::Files).empty(),
        "No revoked database published");
    check(QFileInfo::exists(source), "Revoked database source retained");
    op::ForgetAuthorization(revoked_game, owner.token);
    std::cout << "Database publication tests passed\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
