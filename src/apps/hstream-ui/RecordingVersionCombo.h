#pragma once

#include <optional>
#include "src/apps/hstream-ui/ArchiveCatalog.h"

class QComboBox;
class QString;

namespace hm::ui {

int PopulateRecordingVersionCombo(QComboBox* combo, const QVector<CameraRecordingEntry>& recordings);
std::optional<CameraRecordingEntry> SelectedCameraRecording(const QComboBox* combo);
bool LatestCameraRecordingSelected(const QComboBox* combo);
int LatestCameraRecordingVersionIndex(const QComboBox* combo);
int FindCameraRecordingVersion(const QComboBox* combo, const QString& database_path, const QString& run_id = {});

} // namespace hm::ui
