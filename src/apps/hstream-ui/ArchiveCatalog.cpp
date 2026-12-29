#include "src/apps/hstream-ui/ArchiveCatalog.h"

#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/recording/PublishedArchives.h"
#include "hstream/src/libs/recording/PublishedRecordings.h"
#include "src/apps/hstream-ui/HighlightPlan.h"

#include <string>

#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#endif

namespace hm::ui {
namespace {

bool fail(QString* error, const QString& message) {
  if (error)
    *error = message;
  return false;
}

QString safe_game_id(const QString& game_id) {
  QString safe = game_id.trimmed();
  safe.replace(QRegularExpression(R"([\\/]+)"), "_");
  return safe;
}

bool write_file_durably(const QString& path, const QByteArray& contents, QString* error) {
  const QString temporary_path = path + ".partial";
  {
    QFile file(temporary_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
      return fail(error, QString("Could not open %1: %2").arg(temporary_path, file.errorString()));
    const bool written = file.write(contents) == contents.size() && file.flush();
#ifdef Q_OS_UNIX
    const bool synced = written && ::fsync(file.handle()) == 0;
#else
    const bool synced = written;
#endif
    file.close();
    if (!synced) {
      QFile::remove(temporary_path);
      return fail(error, QString("Could not write %1").arg(temporary_path));
    }
  }
#ifdef Q_OS_UNIX
  if (::rename(QFile::encodeName(temporary_path).constData(), QFile::encodeName(path).constData()) != 0) {
    const QString reason = QString::fromLocal8Bit(std::strerror(errno));
    QFile::remove(temporary_path);
    return fail(error, QString("Could not replace %1: %2").arg(path, reason));
  }
  const int directory_fd =
      ::open(QFile::encodeName(QFileInfo(path).absolutePath()).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (directory_fd >= 0) {
    ::fsync(directory_fd);
    ::close(directory_fd);
  }
#else
  QFile::remove(path);
  if (!QFile::rename(temporary_path, path)) {
    QFile::remove(temporary_path);
    return fail(error, QString("Could not replace %1").arg(path));
  }
#endif
  return true;
}

} // namespace

bool IsSqliteRecordingPath(const QString& path) {
  return hm::recording::IsSqliteRecordingPath(path.toStdString());
}

QString ArchiveKindDisplayName(const QString& kind) {
  if (kind == "program")
    return "Program";
  if (kind == "program_4k")
    return "4K Program";
  if (kind == "program_mobile")
    return "Mobile Program";
  if (kind == "stitched")
    return "Stitched";
  return kind;
}

QString ArchiveSidecarPath(const QString& archive_path) {
  return archive_path + QLatin1String(hm::recording::kArchiveSidecarSuffix);
}

QVector<ArchiveEntry> DiscoverArchives(const QString& game_dir, const QString& game_id) {
  QVector<ArchiveEntry> entries;
  if (game_dir.isEmpty())
    return entries;
  // Which names are a game's archives, which files of the directory count and in which order they stand is the
  // recording library's to say (`PublishedArchives.h`), so that a tool without Qt reads a game as this catalog
  // does.
  const QDir directory(game_dir);
  for (const auto& archive : hm::recording::DiscoverPublishedArchives(game_dir.toStdString(), game_id.toStdString())) {
    ArchiveEntry entry;
    entry.path = directory.filePath(QString::fromStdString(archive.name));
    entry.game_id = game_id;
    entry.kind = QString::fromStdString(archive.kind);
    entry.generation = archive.generation;
    if (archive.start_time_ms) {
      entry.start_time_ms = *archive.start_time_ms;
      entry.start_time_known = true;
      entry.duration_ms = archive.duration_ms;
      entry.width = archive.width;
      entry.height = archive.height;
    }
    entries.push_back(entry);
  }
  return entries;
}

QVector<CameraRecordingEntry> DiscoverCameraRecordings(
    const QString& game_dir,
    const QString& game_id,
    std::optional<qint64> only_generation) {
  QVector<CameraRecordingEntry> result;
  const QString safe = safe_game_id(game_id);
  if (safe.isEmpty() || game_dir.isEmpty())
    return result;
  const auto archives = DiscoverArchives(game_dir, game_id);
  for (const auto& row : hm::recording::DiscoverPublishedRecordings(
           game_dir.toStdString(), game_id.toStdString(), only_generation)) {
    CameraRecordingEntry entry;
    entry.generation = row.generation;
    entry.database_path = QString::fromStdString(row.database_path);
    entry.run_id = QString::fromStdString(row.run_id);
    entry.started_utc = QString::fromStdString(row.started_utc);
    entry.merged = row.merged;
    entry.planned_camera = row.planned_camera;
    result.push_back(entry);
  }
  const QString canonical_stem = QString::fromStdString(hm::recording::TelemetryDatabaseStem(game_id.toStdString()));
  for (int index = 0; index < result.size(); ++index) {
    auto& entry = result[index];
    const bool unique_generation = (index == 0 || result[index - 1].generation != entry.generation) &&
        (index + 1 == result.size() || result[index + 1].generation != entry.generation);
    const QString filename = QFileInfo(entry.database_path).fileName();
    const QRegularExpression canonical_pattern(
        "^" + QRegularExpression::escape(canonical_stem) + "(?:--[A-Za-z0-9_]+)?-" + QString::number(entry.generation) +
        "\\.(?:db|sqlite|sqlite3)$");
    const bool canonical_identity = canonical_pattern.match(filename).hasMatch();
    if (!unique_generation || !canonical_identity || entry.merged)
      continue;
    const ArchiveEntry* panorama = nullptr;
    for (const auto& archive : archives) {
      if (archive.kind != "stitched" || archive.generation != entry.generation)
        continue;
      if (panorama) {
        panorama = nullptr;
        break;
      }
      panorama = &archive;
    }
    if (panorama)
      entry.panorama_path = panorama->path;
  }
  return result;
}

bool HasCompletedRecording(const QString& database_path, const QString& run_id, const QString& game_id) {
  if (run_id.isEmpty())
    return false;
  try {
    hm::recording::Database db(database_path.toStdString());
    db.Validate();
    hm::recording::Statement run(db.get(), "SELECT game_id FROM runs WHERE completed=1 AND run_id=? LIMIT 1");
    run.Bind(1, run_id.toStdString());
    return run.Next() && (game_id.isEmpty() || run.Text(0) == game_id.toStdString());
  } catch (const std::exception&) {
    return false;
  }
}

std::optional<CameraRecordingEntry> LatestCameraRecording(const QVector<CameraRecordingEntry>& recordings) {
  return hm::recording::LatestUnplanned(recordings);
}

bool LoadArchiveSidecar(const QString& archive_path, ArchiveEntry* entry, QString* error) {
  if (!entry)
    return fail(error, "No archive entry destination was supplied");
  // One reader of a sidecar, for the desktop and for a tool without Qt (`PublishedArchives.h`).
  const auto sidecar = hm::recording::ReadArchiveSidecar(archive_path.toStdString());
  if (!sidecar.ok())
    return fail(error, QString::fromStdString(std::string(sidecar.status().message())));
  entry->start_time_ms = sidecar->start_time_ms;
  entry->start_time_known = true;
  if (sidecar->duration_ms)
    entry->duration_ms = *sidecar->duration_ms;
  if (sidecar->width)
    entry->width = *sidecar->width;
  if (sidecar->height)
    entry->height = *sidecar->height;
  if (sidecar->game_id && entry->game_id.isEmpty())
    entry->game_id = QString::fromStdString(*sidecar->game_id);
  if (sidecar->kind && entry->kind.isEmpty())
    entry->kind = QString::fromStdString(*sidecar->kind);
  return true;
}

bool SaveArchiveSidecar(const ArchiveEntry& entry, QString* error) {
  if (entry.path.isEmpty())
    return fail(error, "No archive path was supplied");
  QJsonObject root{
      {"schema", 1},
      {"game_id", entry.game_id},
      {"kind", entry.kind},
      {"start_time", FormatHighlightTime(entry.start_time_ms)},
      {"start_time_ms", entry.start_time_ms},
  };
  if (entry.duration_ms >= 0)
    root.insert("duration_ms", entry.duration_ms);
  if (entry.width > 0 && entry.height > 0) {
    root.insert("width", entry.width);
    root.insert("height", entry.height);
  }
  return write_file_durably(ArchiveSidecarPath(entry.path), QJsonDocument(root).toJson(QJsonDocument::Indented), error);
}

} // namespace hm::ui
