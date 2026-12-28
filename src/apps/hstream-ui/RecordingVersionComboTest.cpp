#include "src/apps/hstream-ui/RecordingVersionCombo.h"

#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <iostream>
#include <stdexcept>

namespace {

hm::ui::CameraRecordingEntry Recording(
    qint64 generation,
    const QString& database,
    const QString& run,
    bool planned = false) {
  hm::ui::CameraRecordingEntry recording;
  recording.generation = generation;
  recording.database_path = database;
  recording.run_id = run;
  recording.started_utc = "2026-12-27T00:00:00Z";
  recording.planned_camera = planned;
  return recording;
}

void Check(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

} // namespace

int main(int argc, char** argv) {
  QApplication application(argc, argv);
  try {
    const QString merged = "/game/game_telemetry-4.db";
    const QVector<hm::ui::CameraRecordingEntry> recordings = {
        Recording(6, "/game/game_telemetry-6.db", "run-duplicate-a"),
        Recording(6, "/other/game_telemetry-6.db", "run-duplicate-b"),
        Recording(5, "/game/game_telemetry--lookahead-5.db", "run-planned-a", true),
        Recording(5, "/game/game_telemetry--lookahead-5.db", "run-ordinary-b", true),
        Recording(4, merged, "run-a"),
        Recording(4, merged, "run-b"),
        Recording(3, "/game/game_telemetry--lookahead-3.db", "run-planned", true),
        Recording(2, "/game/game_telemetry-2.db", "run-two"),
    };
    QComboBox combo;
    Check(hm::ui::PopulateRecordingVersionCombo(&combo, recordings) == 0, "Latest row");
    Check(combo.count() == 10 && combo.itemText(0) == "Latest unplanned (2)", "Latest unplanned label and all rows");
    Check(hm::ui::LatestCameraRecordingSelected(&combo), "Latest selected");
    Check(hm::ui::SelectedCameraRecording(&combo)->run_id == "run-two", "Latest binds an exact run");
    const int second = hm::ui::FindCameraRecordingVersion(&combo, merged, "run-b");
    Check(second > 0, "a later run in a merged database is found");
    combo.setCurrentIndex(second);
    Check(hm::ui::SelectedCameraRecording(&combo)->run_id == "run-b", "the exact merged run is selected");
    Check(hm::ui::FindCameraRecordingVersion(&combo, merged) == -1, "an unspecified merged run stays custom");
    Check(
        hm::ui::FindCameraRecordingVersion(&combo, "/game/game_telemetry-2.db") > 0,
        "a unique database run is found without a UUID");
    combo.setCurrentIndex(combo.count() - 1);
    Check(!hm::ui::SelectedCameraRecording(&combo), "Custom recording has no catalog binding");

    QComboBox duplicates;
    Check(
        hm::ui::PopulateRecordingVersionCombo(&duplicates, {recordings[0], recordings[1]}) == -1,
        "duplicate generations have no Latest row");
    QComboBox empty_ids;
    Check(
        hm::ui::PopulateRecordingVersionCombo(
            &empty_ids,
            {Recording(7, "/game/game_telemetry-7.db", ""), Recording(2, "/game/game_telemetry-2.db", "run-two")}) ==
                0 &&
            hm::ui::SelectedCameraRecording(&empty_ids)->run_id == "run-two",
        "an empty native run ID cannot become Latest");
    QComboBox planned_only;
    Check(
        hm::ui::PopulateRecordingVersionCombo(&planned_only, {recordings[6]}) == -1,
        "a planned-only catalog has no Latest row");
    Check(
        hm::ui::LatestCameraRecordingVersionIndex(&planned_only) == -1 && planned_only.count() == 2,
        "the explicit planned row and Custom remain");
    std::cout << "Recording version combo checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
