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
    auto* database = controls->findChild<QComboBox*>("telemetryReplayDatabase");
    auto* run = controls->findChild<QLineEdit*>("telemetryReplayRun");
    auto* look_ahead = controls->findChild<QCheckBox*>("lookAheadCameraCheck");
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
            controls->arguments().contains(followed) && !controls->arguments().contains(planned),
        "the baseline follows the play, and a camera is planned only over a recording");
    screenshot("qt-telemetry-before");
    mode->setCurrentIndex(mode->findData("detections"));
    Check(!controls->validateForRun().isEmpty(), "missing selection fails");
    database->setEditText("game_telemetry-1.db");
    Check(controls->validateForRun().isEmpty(), "selected source accepted for native validation");
    Check(controls->arguments().contains("--require-telemetry-replay"), "older runtimes must reject reuse launches");
    Check(
        controls->arguments().contains("--options=telemetry.reuse.mode=detections"),
        "detection replacement launch argument");
    // The status says that a camera is planned while one is, and not otherwise.
    auto* status = controls->findChild<QLabel*>("telemetryReplayStatus");
    const QString planning =
        "The Program camera is planned over the recording before the first frame; reading a "
        "game's camera rows takes up to a minute from a network drive.";
    // A camera needs the recording's tracks: with its detections alone the choice is kept and goes as off.
    look_ahead->setChecked(true);
    Check(
        !look_ahead->isEnabled() && !controls->plansCamera() && controls->arguments().contains(followed) &&
            !controls->arguments().contains(planned),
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
        controls->plansCamera() && controls->isDirty() && controls->arguments().contains(planned) &&
            !controls->arguments().contains(followed),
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
    // Another observation source keeps the box's state on the screen and plans nothing.
    mode->setCurrentIndex(mode->findData("off"));
    Check(
        look_ahead->isChecked() && !look_ahead->isEnabled() && !controls->plansCamera() &&
            controls->arguments().contains(followed),
        "without the recording the choice is kept and goes as off");
    {
      // Saved with that source, the game asks no run for a planned camera: a launch that replays nothing and
      // reads the saved settings alone would be refused one.
      YAML::Node without = YAML::Clone(saved);
      controls->applyChanges(without);
      Check(
          without["telemetry"]["reuse"]["mode"].as<std::string>() == "off" &&
              !without["rink"]["camera"]["look_ahead"]["enabled"].as<bool>() && controls->isDirty(),
          "saved without the recording, the planned camera is saved as off");
      const QSignalBlocker blocker(mode);
      mode->setCurrentIndex(mode->findData("detections"));
      YAML::Node detections = YAML::Clone(saved);
      controls->applyChanges(detections);
      Check(
          !detections["rink"]["camera"]["look_ahead"]["enabled"].as<bool>(),
          "saved with recorded detections alone, the planned camera is saved as off");
    }
    mode->setCurrentIndex(mode->findData("tracks"));
    Check(controls->plansCamera() && !controls->isDirty(), "the kept choice plans again with the recording");
    {
      // Settings written by hand that ask for a planned camera without the recording load with the box checked
      // and off. Nothing is unsaved, and the next save writes the key as off.
      YAML::Node odd = YAML::Clone(saved);
      odd["telemetry"]["reuse"]["mode"] = "off";
      controls->loadConfig(odd, directory.path());
      Check(
          look_ahead->isChecked() && !look_ahead->isEnabled() && !controls->plansCamera() && !controls->isDirty() &&
              controls->arguments().contains(followed),
          "a planned camera saved without its recording loads as off");
      YAML::Node repaired = YAML::Clone(odd);
      controls->applyChanges(repaired);
      Check(
          repaired["telemetry"]["reuse"]["mode"].as<std::string>() == "off" &&
              !repaired["rink"]["camera"]["look_ahead"]["enabled"].as<bool>(),
          "the next save writes a planned camera without its recording as off");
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
    controls->setEnabled(false);
    Check(
        !mode->isEnabled() && !database->isEnabled() && !run->isEnabled() && !look_ahead->isEnabled(),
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
