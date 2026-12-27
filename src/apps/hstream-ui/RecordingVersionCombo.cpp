#include "src/apps/hstream-ui/RecordingVersionCombo.h"

#include <QtWidgets/QComboBox>

namespace hm::ui {
namespace {

enum ItemRole {
  kDatabasePath = Qt::UserRole,
  kRunId,
  kStartedUtc,
  kPanoramaPath,
  kGeneration,
  kPlannedCamera,
  kMerged,
  kRecording,
  kLatest,
};

void AddRecording(QComboBox* combo, const QString& label, const CameraRecordingEntry& recording, bool latest) {
  combo->addItem(label);
  const int index = combo->count() - 1;
  combo->setItemData(index, recording.database_path, kDatabasePath);
  combo->setItemData(index, recording.run_id, kRunId);
  combo->setItemData(index, recording.started_utc, kStartedUtc);
  combo->setItemData(index, recording.panorama_path, kPanoramaPath);
  combo->setItemData(index, recording.generation, kGeneration);
  combo->setItemData(index, recording.planned_camera, kPlannedCamera);
  combo->setItemData(index, recording.merged, kMerged);
  combo->setItemData(index, true, kRecording);
  combo->setItemData(index, latest, kLatest);
}

} // namespace

int PopulateRecordingVersionCombo(QComboBox* combo, const QVector<CameraRecordingEntry>& recordings) {
  combo->clear();
  int latest_index = -1;
  if (const auto latest = LatestCameraRecording(recordings)) {
    AddRecording(combo, QString("Latest unplanned (%1)").arg(latest->generation), *latest, true);
    latest_index = 0;
  }
  for (const auto& recording : recordings) {
    const QString label = QString("Version %1%2 · %3")
                              .arg(recording.generation)
                              .arg(recording.planned_camera ? " · Lookahead" : "", recording.started_utc);
    AddRecording(combo, label, recording, false);
  }
  combo->addItem("Custom recording");
  return latest_index;
}

std::optional<CameraRecordingEntry> SelectedCameraRecording(const QComboBox* combo) {
  const int index = combo->currentIndex();
  if (index < 0 || !combo->itemData(index, kRecording).toBool())
    return std::nullopt;
  CameraRecordingEntry recording;
  recording.database_path = combo->itemData(index, kDatabasePath).toString();
  recording.run_id = combo->itemData(index, kRunId).toString();
  recording.started_utc = combo->itemData(index, kStartedUtc).toString();
  recording.panorama_path = combo->itemData(index, kPanoramaPath).toString();
  recording.generation = combo->itemData(index, kGeneration).toLongLong();
  recording.planned_camera = combo->itemData(index, kPlannedCamera).toBool();
  recording.merged = combo->itemData(index, kMerged).toBool();
  return recording;
}

bool LatestCameraRecordingSelected(const QComboBox* combo) {
  return combo->currentIndex() >= 0 && combo->itemData(combo->currentIndex(), kLatest).toBool();
}

int LatestCameraRecordingVersionIndex(const QComboBox* combo) {
  for (int index = 0; index < combo->count(); ++index)
    if (combo->itemData(index, kLatest).toBool())
      return index;
  return -1;
}

int FindCameraRecordingVersion(const QComboBox* combo, const QString& database_path, const QString& run_id) {
  int matched = -1;
  for (int index = 0; index < combo->count(); ++index) {
    if (!combo->itemData(index, kRecording).toBool() || combo->itemData(index, kLatest).toBool() ||
        combo->itemData(index, kDatabasePath).toString() != database_path)
      continue;
    if (!run_id.isEmpty()) {
      if (combo->itemData(index, kRunId).toString() == run_id)
        return index;
      continue;
    }
    if (combo->itemData(index, kMerged).toBool() ||
        (matched >= 0 && combo->itemData(matched, kRunId) != combo->itemData(index, kRunId)))
      return -1;
    matched = index;
  }
  return matched;
}

} // namespace hm::ui
