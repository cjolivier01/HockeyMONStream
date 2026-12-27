#pragma once

#include <QtCore/QString>
#include <QtCore/QVector>
#include <optional>

namespace hm::ui {

// A published destination archive in a game directory, together with whatever
// the publication-time sidecar recorded about the run that produced it.
struct ArchiveEntry {
  QString path;
  QString game_id;
  // "program", "program_4k" or "stitched". The on-disk filename spells the
  // program route "tracking"; this is the name the UI uses.
  QString kind;
  qint64 generation{0};
  // Game time of the archive's first frame. Archives do not carry the run's
  // --start-time, so this is only meaningful when start_time_known is set.
  qint64 start_time_ms{0};
  bool start_time_known{false};
  qint64 duration_ms{-1};
  int width{0};
  int height{0};
};

// One completed native run in a published telemetry generation. A stitched
// archive is optional because original-camera replay can supply the video.
struct CameraRecordingEntry {
  qint64 generation{0};
  QString database_path;
  QString run_id;
  QString started_utc;
  QString panorama_path;
  bool planned_camera{false};
  bool merged{false};
};

bool IsSqliteRecordingPath(const QString& path);

// Label for an archive kind, as shown in the UI.
QString ArchiveKindDisplayName(const QString& kind);

// Path of the sidecar that records an archive's game-time origin.
QString ArchiveSidecarPath(const QString& archive_path);

// Published archives for game_id under game_dir, best first: program, then
// program_4k, then stitched, each with the newest generation first. Entries
// still guarded by a .hstream-pin reservation are skipped.
QVector<ArchiveEntry> DiscoverArchives(const QString& game_dir, const QString& game_id);

// Completed positive-generation recordings for game_id, newest numeric
// generation first. Invalid, incomplete and other-game databases are skipped.
// At preparation, inspect only the generation the operator confirmed.
QVector<CameraRecordingEntry> DiscoverCameraRecordings(
    const QString& game_dir,
    const QString& game_id,
    std::optional<qint64> only_generation = std::nullopt);

// Recheck the exact run at launch. Custom recordings can come from outside the selected game.
bool HasCompletedRecording(const QString& database_path, const QString& run_id, const QString& game_id = {});

// Newest unplanned recording with a unique generation and one identified completed run. Ambiguous and planned
// recordings stay explicit.
std::optional<CameraRecordingEntry> LatestCameraRecording(const QVector<CameraRecordingEntry>& recordings);

// Fills the sidecar-backed fields of entry. Returns false and sets error when
// no sidecar exists or it cannot be read; the entry is left untouched in that
// case, so callers that only want the extra detail can ignore the failure.
bool LoadArchiveSidecar(const QString& archive_path, ArchiveEntry* entry, QString* error = nullptr);

// Writes entry.path's sidecar durably: temporary file, fsync, rename, then an
// fsync of the containing directory.
bool SaveArchiveSidecar(const ArchiveEntry& entry, QString* error = nullptr);

} // namespace hm::ui
