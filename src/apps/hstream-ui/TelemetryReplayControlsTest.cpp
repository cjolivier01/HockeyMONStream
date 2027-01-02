#include "src/apps/hstream-ui/TelemetryReplayControls.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QScrollBar>
#include <iostream>
#include <stdexcept>

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/recording/Database.h"
#include "hstream/src/libs/recording/Schema.h"

namespace {
void Check(bool okay, const char* message) {
  if (!okay)
    throw std::runtime_error(message);
}
} // namespace

int main(int argc, char** argv) {
  QApplication application(argc, argv);
  install_value_control_wheel_guard();
  try {
    const auto baseline = hm::baseline_config::load();
    Check(baseline.ok(), "baseline");
    QTemporaryDir directory;
    QFile file(directory.filePath("game_telemetry-1.db"));
    Check(file.open(QIODevice::WriteOnly), "fixture database");
    file.write("test");
    file.close();
    QScrollArea pane;
    auto* controls = new TelemetryReplayControls(baseline->values);
    pane.setWidget(controls);
    controls->resize(650, 800);
    pane.resize(700, 350);
    pane.show();
    controls->loadConfig(baseline->values, directory.path());
    auto* mode = controls->findChild<QComboBox*>("telemetryReplayMode");
    auto* recording_version = controls->findChild<QComboBox*>("telemetryReplayRecordingVersion");
    auto* database = controls->findChild<QComboBox*>("telemetryReplayDatabase");
    auto* run = controls->findChild<QLineEdit*>("telemetryReplayRun");
    auto* look_ahead = controls->findChild<QCheckBox*>("lookAheadCameraCheck");
    const auto arguments = [&] {
      QString error;
      const auto result = controls->arguments(&error);
      Check(error.isEmpty(), "valid telemetry arguments");
      return result;
    };
    const QString planned = "--options=rink.camera.look_ahead.enabled=true";
    const QString followed = "--options=rink.camera.look_ahead.enabled=false";
    const auto screenshot_dir = qEnvironmentVariable("HSTREAM_TELEMETRY_SCREENSHOTS");
    const auto screenshot = [&](const QString& name) {
      if (!screenshot_dir.isEmpty()) {
        QDir().mkpath(screenshot_dir);
        QTest::qWait(20);
        Check(controls->grab(QRect(0, 0, 650, 360)).save(screenshot_dir + "/" + name + ".png"), "save screenshot");
      }
    };
    Check(!controls->active() && !database->isEnabled() && !controls->isDirty(), "default state");
    Check(
        look_ahead && !look_ahead->isChecked() && !look_ahead->isEnabled() && !controls->plansCamera() &&
            arguments().contains(followed) && !arguments().contains(planned),
        "the baseline follows the play, and a camera is planned only over a recording");
    screenshot("qt-telemetry-before");
    mode->setCurrentIndex(mode->findData("detections"));
    Check(!controls->validateForRun().isEmpty(), "missing selection fails");
    database->setEditText("game_telemetry-1.db");
    Check(controls->validateForRun().isEmpty(), "selected source accepted for native validation");
    Check(arguments().contains("--require-telemetry-replay"), "older runtimes must reject reuse launches");
    Check(arguments().contains("--options=telemetry.reuse.mode=detections"), "detection replacement launch argument");
    // The status says that a camera is planned while one is, and not otherwise.
    auto* status = controls->findChild<QLabel*>("telemetryReplayStatus");
    const QString planning =
        "The Program camera is planned over the recording before the first frame; reading a "
        "game's camera rows takes up to a minute from a network drive.";
    // A camera needs the recording's tracks: with its detections alone the choice is kept and goes as off.
    look_ahead->setChecked(true);
    Check(
        !look_ahead->isEnabled() && !controls->plansCamera() && arguments().contains(followed) &&
            !arguments().contains(planned),
        "recorded detections alone plan no camera");
    Check(status && !status->text().contains(planning), "and the status does not say one is planned");
    look_ahead->setChecked(false);
    mode->setCurrentIndex(mode->findData("tracks"));
    Check(look_ahead->isEnabled() && !controls->plansCamera(), "recorded tracks offer the planned camera");
    Check(
        status->text().startsWith("Reuse recorded player IDs and boxes.") && !status->text().contains(planning),
        "recorded tracks without a planned camera say nothing of one");
    look_ahead->setChecked(true);
    Check(
        controls->plansCamera() && controls->isDirty() && arguments().contains(planned) &&
            !arguments().contains(followed),
        "the planned camera reaches the next run");
    Check(
        status->text().startsWith("Reuse recorded player IDs and boxes.") && status->text().endsWith(" " + planning),
        "the status says the camera is planned, after what it says of the tracks");
    // Rink-aware framing adjusts the follower the plan replaces: a launch with both is stopped here.
    const QStringList framing = {
        "--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=1",
        "--options=pipeline.ds-playtracker.private-properties.rink-camera-anticipate=1"};
    const QStringList no_framing = {"--options=pipeline.ds-playtracker.private-properties.rink-camera-enable=0"};
    Check(
        controls->cameraConflict(framing).contains("rink-aware framing") &&
            controls->cameraConflict(no_framing).isEmpty() && controls->cameraConflict({}).isEmpty(),
        "a planned camera and rink-aware framing do not launch together");
    look_ahead->setChecked(false);
    Check(controls->cameraConflict(framing).isEmpty(), "rink-aware framing launches with the follower");
    look_ahead->setChecked(true);
    run->setText("invalid;injected=1");
    Check(!controls->validateForRun().isEmpty(), "invalid run identifier fails");
    run->clear();
    YAML::Node saved = YAML::Clone(baseline->values);
    controls->applyChanges(saved);
    controls->loadConfig(saved, directory.path());
    screenshot("qt-telemetry-after");
    Check(controls->active() && !controls->isDirty() && mode->currentData() == "tracks", "save/reload selected tracks");
    Check(
        saved["rink"]["camera"]["look_ahead"]["enabled"].as<bool>() && look_ahead->isChecked() &&
            controls->plansCamera(),
        "save/reload the planned camera");
    // Another observation source keeps the box's state on the screen and plans nothing. Until the game is saved,
    // the recording selected again plans again.
    mode->setCurrentIndex(mode->findData("off"));
    Check(
        look_ahead->isChecked() && !look_ahead->isEnabled() && !controls->plansCamera() &&
            arguments().contains(followed),
        "without the recording the choice is kept and goes as off");
    mode->setCurrentIndex(mode->findData("tracks"));
    Check(controls->plansCamera() && !controls->isDirty(), "the kept choice plans again with the recording");
    for (const char* other : {"off", "detections"}) {
      // Saved with another source, the game asks no run for a planned camera: a launch that replays nothing and
      // reads the saved settings alone would be refused one. The window then loads what it saved and marks its
      // controls saved, so the box shows what the file holds, and the recording selected after that plans nothing
      // until the box is checked again.
      mode->setCurrentIndex(mode->findData(other));
      YAML::Node without = YAML::Clone(saved);
      controls->applyChanges(without);
      Check(
          without["telemetry"]["reuse"]["mode"].as<std::string>() == other &&
              !without["rink"]["camera"]["look_ahead"]["enabled"].as<bool>() && controls->isDirty(),
          "saved without the recording, the planned camera is saved as off");
      controls->loadConfig(without, directory.path());
      controls->markSaved();
      Check(!look_ahead->isChecked() && !controls->isDirty(), "a save beside another source shows what it wrote");
      mode->setCurrentIndex(mode->findData("tracks"));
      Check(
          !controls->plansCamera() && controls->isDirty(),
          "the recording selected after a save beside another source plans nothing by itself");
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      Check(controls->plansCamera() && !controls->isDirty(), "the saved recording plans again");
    }
    {
      // A save can leave its file visible with its durability unconfirmed: the window then marks its controls
      // saved and loads nothing. What that save wrote is what the file holds, and the next save writes against it.
      const auto key = [](const YAML::Node& config) {
        return config["rink"]["camera"]["look_ahead"]["enabled"].as<bool>();
      };
      look_ahead->setChecked(false);
      YAML::Node first = YAML::Clone(saved);
      controls->applyChanges(first);
      controls->markSaved();
      Check(!key(first) && !controls->isDirty(), "an uncheck is saved");
      look_ahead->setChecked(true);
      YAML::Node second = YAML::Clone(first);
      controls->applyChanges(second);
      controls->markSaved();
      Check(key(second), "a check after a save the window did not load is written");
      mode->setCurrentIndex(mode->findData("off"));
      YAML::Node third = YAML::Clone(second);
      controls->applyChanges(third);
      controls->markSaved();
      Check(
          third["telemetry"]["reuse"]["mode"].as<std::string>() == "off" && !key(third),
          "another source after a save the window did not load is saved without a planned camera");
      // A save that fails before its file is replaced marks nothing saved: the file holds what it held, and the
      // retry writes the same change again.
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      look_ahead->setChecked(false);
      YAML::Node failed = YAML::Clone(saved), retry = YAML::Clone(saved);
      controls->applyChanges(failed);
      controls->applyChanges(retry);
      Check(!key(failed) && !key(retry), "the retry of a save that wrote nothing writes the change again");
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      Check(controls->plansCamera() && !controls->isDirty(), "the saved recording plans again");
      // What a failed save would have written is not what the file holds, whatever comes after it but its own
      // retry. Here the box is checked again, as the file has it, and a save the window marks and does not load
      // follows; then an uncheck is saved.
      look_ahead->setChecked(false);
      YAML::Node wrote_nothing = YAML::Clone(saved);
      controls->applyChanges(wrote_nothing);
      look_ahead->setChecked(true);
      YAML::Node unconfirmed = YAML::Clone(saved);
      controls->applyChanges(unconfirmed);
      controls->markSaved();
      look_ahead->setChecked(false);
      YAML::Node unchecked = YAML::Clone(unconfirmed);
      controls->applyChanges(unchecked);
      Check(!key(unchecked), "after a failed save and a save the window marks, an uncheck is written");
      // Here the window loads the game after the failed save, in its own order, the load and then the mark: the box
      // shows what the file holds, and an uncheck is saved.
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      look_ahead->setChecked(false);
      YAML::Node failed_again = YAML::Clone(saved);
      controls->applyChanges(failed_again);
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      Check(look_ahead->isChecked(), "after a failed save, a load shows what the file holds");
      look_ahead->setChecked(false);
      YAML::Node after_load = YAML::Clone(saved);
      controls->applyChanges(after_load);
      Check(!key(after_load), "after a failed save and a load, an uncheck is written");
      // And here the load after the failed save is of settings written by hand, the key on beside another source:
      // the next save writes the key as off.
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      mode->setCurrentIndex(mode->findData("off"));
      YAML::Node failed_off = YAML::Clone(saved);
      controls->applyChanges(failed_off);
      YAML::Node by_hand = YAML::Clone(saved);
      by_hand["telemetry"]["reuse"]["mode"] = "detections";
      controls->loadConfig(by_hand, directory.path());
      controls->markSaved();
      YAML::Node repaired = YAML::Clone(by_hand);
      controls->applyChanges(repaired);
      Check(!key(repaired), "after a failed save, settings written by hand beside another source are saved as off");
      controls->loadConfig(saved, directory.path());
      controls->markSaved();
      Check(controls->plansCamera() && !controls->isDirty(), "the saved recording plans once more");
    }
    {
      // Settings written by hand that ask for a planned camera without the recording load with the box checked
      // and off. Nothing is unsaved, and the next save writes the key as off. The window marks its controls saved
      // after it loads a game, and after a save it loads what it saved and marks them again: the same order here.
      YAML::Node odd = YAML::Clone(saved);
      odd["telemetry"]["reuse"]["mode"] = "off";
      controls->loadConfig(odd, directory.path());
      controls->markSaved();
      Check(
          look_ahead->isChecked() && !look_ahead->isEnabled() && !controls->plansCamera() && !controls->isDirty() &&
              arguments().contains(followed),
          "a planned camera saved without its recording loads as off");
      YAML::Node repaired = YAML::Clone(odd);
      controls->applyChanges(repaired);
      Check(
          repaired["telemetry"]["reuse"]["mode"].as<std::string>() == "off" &&
              !repaired["rink"]["camera"]["look_ahead"]["enabled"].as<bool>(),
          "the next save writes a planned camera without its recording as off");
      controls->loadConfig(repaired, directory.path());
      controls->markSaved();
      YAML::Node again = YAML::Clone(odd);
      controls->applyChanges(again);
      Check(again["rink"]["camera"]["look_ahead"]["enabled"].as<bool>(), "and a save after that has nothing to write");
      controls->loadConfig(saved, directory.path());
      Check(controls->plansCamera() && !controls->isDirty(), "and the saved recording plans again");
      // The key as a configuration written by hand can spell it: 1 and 0 are the runner's too.
      for (const char* on : {"1", "true"}) {
        YAML::Node spelled = YAML::Clone(saved);
        spelled["rink"]["camera"]["look_ahead"]["enabled"] = YAML::Load(on);
        controls->loadConfig(spelled, directory.path());
        Check(look_ahead->isChecked() && controls->plansCamera(), "the key spelled on plans");
      }
      for (const char* off : {"0", "false"}) {
        YAML::Node spelled = YAML::Clone(saved);
        spelled["rink"]["camera"]["look_ahead"]["enabled"] = YAML::Load(off);
        controls->loadConfig(spelled, directory.path());
        Check(!look_ahead->isChecked() && !controls->plansCamera(), "the key spelled off plans nothing");
      }
      YAML::Node unreadable = YAML::Clone(saved);
      unreadable["rink"]["camera"]["look_ahead"]["enabled"] = "maybe";
      std::string refusal;
      try {
        controls->loadConfig(unreadable, directory.path());
      } catch (const std::exception& error) {
        refusal = error.what();
      }
      Check(
          refusal.find("rink.camera.look_ahead.enabled") != std::string::npos,
          "a value that is no switch is refused by the key's name");
      Check(
          !look_ahead->isChecked() && database->count() == 1 && mode->currentData() == "tracks",
          "and the refused settings leave the control as it was");
      YAML::Node numbered = YAML::Clone(baseline->values);
      numbered["rink"]["camera"]["look_ahead"]["enabled"] = YAML::Load("0");
      TelemetryReplayControls from_number(numbered);
      Check(
          !from_number.findChild<QCheckBox*>("lookAheadCameraCheck")->isChecked(),
          "defaults that spell the key 0 start the control");
      controls->loadConfig(saved, directory.path());
      Check(controls->plansCamera() && !controls->isDirty(), "and the saved recording plans once more");
    }
    {
      const auto publish = [&](int generation, const QString& label, const QString& run_id) {
        const QString path = directory.filePath(QString("game_telemetry%1-%2.db").arg(label).arg(generation));
        QFile empty(path);
        Check(empty.open(QIODevice::WriteOnly), "generation fixture database");
        empty.close();
        hm::recording::Database db(path.toStdString(), true);
        db.Exec(hm::recording::Schema());
        hm::recording::Statement insert(
            db.get(),
            "INSERT INTO runs(run_id,game_id,started_utc,producer,source_config,effective_config,completed) "
            "VALUES(?,?,?,?,?,?,1)");
        insert.Bind(1, run_id.toStdString());
        insert.Bind(2, QFileInfo(directory.path()).fileName().toStdString());
        insert.Bind(3, "2026-12-27T00:00:00Z");
        insert.Bind(4, "hstream");
        insert.Bind(5, "{}");
        insert.Bind(6, "{}");
        insert.Execute();
      };
      const QString ordinary_run = "11111111-1111-4111-8111-111111111111";
      const QString planned_run = "33333333-3333-4333-8333-333333333333";
      // The game stays open while a model run publishes its first completed recording. The choice must
      // already be visible before Play or Save gets a chance to validate the selection.
      Check(file.remove(), "remove invalid database fixture");
      controls->loadConfig(baseline->values, directory.path());
      Check(!recording_version->isEnabled() && recording_version->count() == 1, "no completed recordings at load");
      publish(2, "", ordinary_run);
      mode->setCurrentIndex(mode->findData("tracks"));
      screenshot("qt-telemetry-after-publication");
      Check(
          recording_version->isEnabled() && recording_version->currentText() == "Latest unplanned (2)" &&
              database->currentText() == "game_telemetry-2.db" && run->text() == ordinary_run,
          "switching to historical tracks discovers the first publication before validation");
      mode->setCurrentIndex(mode->findData("off"));
      Check(!controls->isDirty(), "discovery alone leaves the saved automatic selection unchanged");
      publish(3, "--lookahead", planned_run);
      mode->setCurrentIndex(mode->findData("detections"));
      Check(
          recording_version->currentText() == "Latest unplanned (2)" && recording_version->count() == 4 &&
              database->count() == 2 && run->text() == ordinary_run,
          "switching to historical detections lists a new planned generation without making it Latest");
      controls->loadConfig(baseline->values, directory.path());
      Check(
          recording_version->currentText() == "Latest unplanned (2)" &&
              database->currentText() == "game_telemetry-2.db" && run->text() == ordinary_run && !controls->isDirty(),
          "an empty saved selection resolves to the newest unplanned generation without staging an edit");
      mode->setCurrentIndex(mode->findData("tracks"));
      Check(
          controls->validateForRun().isEmpty() &&
              arguments().contains("--options=telemetry.reuse.database=game_telemetry-2.db") &&
              arguments().contains("--options=telemetry.reuse.run_id=" + ordinary_run),
          "Latest launches with its exact database and native run UUID");
      screenshot("qt-telemetry-generation-latest");
      YAML::Node automatic = YAML::Clone(baseline->values);
      controls->applyChanges(automatic);
      Check(
          automatic["telemetry"]["reuse"]["database"].as<std::string>().empty() &&
              automatic["telemetry"]["reuse"]["run_id"].as<std::string>().empty(),
          "Latest stays dynamic in saved settings");
      int planned_index = -1;
      for (int index = 0; index < recording_version->count(); ++index)
        if (recording_version->itemText(index).startsWith("Version 3 · Lookahead"))
          planned_index = index;
      Check(planned_index >= 0, "a planned generation remains explicitly selectable");
      recording_version->setCurrentIndex(planned_index);
      mode->setCurrentIndex(mode->findData("off"));
      mode->setCurrentIndex(mode->findData("tracks"));
      Check(
          controls->isDirty() && database->currentText() == "game_telemetry--lookahead-3.db" &&
              run->text() == planned_run &&
              arguments().contains("--options=telemetry.reuse.database=game_telemetry--lookahead-3.db") &&
              arguments().contains("--options=telemetry.reuse.run_id=" + planned_run),
          "an explicit planned generation binds its exact database and run");
      screenshot("qt-telemetry-generation-planned");
      YAML::Node pinned = YAML::Clone(baseline->values);
      controls->applyChanges(pinned);
      Check(
          pinned["telemetry"]["reuse"]["database"].as<std::string>() == "game_telemetry--lookahead-3.db" &&
              pinned["telemetry"]["reuse"]["run_id"].as<std::string>() == planned_run.toStdString(),
          "an explicit generation saves its concrete selection");
      controls->loadConfig(pinned, directory.path());
      Check(
          recording_version->currentText().startsWith("Version 3 · Lookahead") && !controls->isDirty(),
          "a saved explicit generation reloads as that version");
      publish(3, "--lookahead", ordinary_run);
      QString stale_error;
      Check(
          controls->validateForRun().contains("run is unavailable") && controls->arguments(&stale_error).isEmpty() &&
              stale_error.contains("run is unavailable"),
          "an explicit UUID must still exist in the database at launch");
      controls->loadConfig(pinned, directory.path());
      Check(!controls->validateForRun().isEmpty(), "a saved run that disappeared cannot launch as Custom");
      publish(3, "--lookahead", planned_run);
      controls->loadConfig(pinned, directory.path());
      database->setEditText("game_telemetry-2.db");
      mode->setCurrentIndex(mode->findData("off"));
      mode->setCurrentIndex(mode->findData("detections"));
      const auto manual_arguments = arguments();
      Check(
          run->text().isEmpty() && recording_version->currentText() == "Custom recording" &&
              controls->validateForRun().isEmpty() && manual_arguments.contains("--options=telemetry.reuse.run_id=") &&
              !manual_arguments.contains("--options=telemetry.reuse.run_id=" + planned_run),
          "a manual database change clears the previous run UUID");
      const QString newest_run = "44444444-4444-4444-8444-444444444444";
      controls->loadConfig(baseline->values, directory.path());
      mode->setCurrentIndex(mode->findData("tracks"));
      Check(controls->validateForRun().isEmpty(), "the first Latest candidate validates");
      publish(4, "", newest_run);
      const auto launch_arguments = arguments();
      Check(
          launch_arguments.contains("--options=telemetry.reuse.database=game_telemetry-4.db") &&
              launch_arguments.contains("--options=telemetry.reuse.run_id=" + newest_run) &&
              recording_version->currentText() == "Latest unplanned (4)",
          "Latest resolves again at launch after a newer unplanned generation is published");
      int rejected_generation = 5;
      for (const QString& rejected_run :
           {QString("not-a-uuid"),
            QString("00000000-0000-0000-0000-000000000000"),
            QString("   "),
            ordinary_run + " ",
            ordinary_run + "suffix"}) {
        publish(rejected_generation, "", rejected_run);
        QString error;
        const auto rejected_arguments = controls->arguments(&error);
        Check(
            error.contains("Recorded run must be a UUID") && rejected_arguments.isEmpty(),
            "argument construction validates the final Latest candidate instead of an earlier one");
        Check(
            QFile::remove(directory.filePath(QString("game_telemetry-%1.db").arg(rejected_generation))),
            "remove rejected Latest fixture");
        ++rejected_generation;
      }
      controls->loadConfig(baseline->values, directory.path());
      mode->setCurrentIndex(mode->findData("tracks"));
      look_ahead->setChecked(true);
      mode->setCurrentIndex(mode->findData("detections"));
      Check(look_ahead->isChecked(), "detection-only replay retains the planned-camera draft");
      const auto detection_arguments = arguments();
      Check(
          look_ahead->isChecked() && detection_arguments.contains(followed),
          "a catalog refresh preserves the draft while sending no planned camera");
      Check(controls->validateForRun().isEmpty() && look_ahead->isChecked(), "validation preserves the draft too");
      mode->setCurrentIndex(mode->findData("tracks"));
      Check(controls->plansCamera(), "the retained draft plans again with recorded tracks");
      controls->loadConfig(saved, directory.path());
      Check(controls->plansCamera() && !controls->isDirty(), "the original saved replay is restored");
    }
    controls->setEnabled(false);
    Check(
        !mode->isEnabled() && !recording_version->isEnabled() && !database->isEnabled() && !run->isEnabled() &&
            !look_ahead->isEnabled(),
        "run owns source choice");
    controls->setEnabled(true);
    QTest::qWait(20);
    const auto selected = mode->currentIndex();
    pane.verticalScrollBar()->setValue(0);
    QWheelEvent wheel(
        QPointF(5, 5),
        mode->mapToGlobal(QPoint(5, 5)),
        QPoint(),
        QPoint(0, -120),
        Qt::NoButton,
        Qt::NoModifier,
        Qt::NoScrollPhase,
        false);
    QApplication::sendEvent(mode, &wheel);
    Check(
        mode->currentIndex() == selected && pane.verticalScrollBar()->value() > 0,
        "wheel scrolls pane without changing replay mode");
    pane.verticalScrollBar()->setValue(0);
    const auto selected_recording = recording_version->currentIndex();
    QWheelEvent over_recording(
        QPointF(5, 5),
        recording_version->mapToGlobal(QPoint(5, 5)),
        QPoint(),
        QPoint(0, -120),
        Qt::NoButton,
        Qt::NoModifier,
        Qt::NoScrollPhase,
        false);
    QApplication::sendEvent(recording_version, &over_recording);
    Check(
        recording_version->currentIndex() == selected_recording && pane.verticalScrollBar()->value() > 0,
        "wheel scrolls pane without changing the recording generation");
    // A wheel over the checkbox scrolls the pane and plans nothing differently.
    pane.verticalScrollBar()->setValue(0);
    QWheelEvent over_camera(
        QPointF(5, 5),
        look_ahead->mapToGlobal(QPoint(5, 5)),
        QPoint(),
        QPoint(0, -120),
        Qt::NoButton,
        Qt::NoModifier,
        Qt::NoScrollPhase,
        false);
    QApplication::sendEvent(look_ahead, &over_camera);
    Check(
        look_ahead->isChecked() && pane.verticalScrollBar()->value() > 0,
        "wheel scrolls pane without changing the planned camera");
    controls->resetToDefaults();
    Check(!controls->active() && controls->isDirty(), "reset stages baseline");
    Check(!look_ahead->isChecked() && !controls->plansCamera(), "reset follows the play again");
    std::cout << "Telemetry controls checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
