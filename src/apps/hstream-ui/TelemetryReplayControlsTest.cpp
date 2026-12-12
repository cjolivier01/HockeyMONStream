#include "src/apps/hstream-ui/TelemetryReplayControls.h"
#include "src/apps/hstream-ui/ValueControlWheel.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QTemporaryDir>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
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
    const auto screenshot_dir = qEnvironmentVariable("HSTREAM_TELEMETRY_SCREENSHOTS");
    const auto screenshot = [&](const QString& name) {
      if (!screenshot_dir.isEmpty()) {
        QDir().mkpath(screenshot_dir);
        QTest::qWait(20);
        Check(controls->grab(QRect(0, 0, 650, 320)).save(screenshot_dir + "/" + name + ".png"), "save screenshot");
      }
    };
    Check(!controls->active() && !database->isEnabled() && !controls->isDirty(), "default state");
    screenshot("qt-telemetry-before");
    mode->setCurrentIndex(mode->findData("detections"));
    Check(!controls->validateForRun().isEmpty(), "missing selection fails");
    database->setEditText("game_telemetry-1.db");
    Check(controls->validateForRun().isEmpty(), "selected source accepted for native validation");
    Check(controls->arguments().contains("--require-telemetry-replay"), "older runtimes must reject reuse launches");
    Check(
        controls->arguments().contains("--options=telemetry.reuse.mode=detections"),
        "detection replacement launch argument");
    mode->setCurrentIndex(mode->findData("tracks"));
    run->setText("invalid;injected=1");
    Check(!controls->validateForRun().isEmpty(), "invalid run identifier fails");
    run->clear();
    YAML::Node saved = YAML::Clone(baseline->values);
    controls->applyChanges(saved);
    controls->loadConfig(saved, directory.path());
    screenshot("qt-telemetry-after");
    Check(controls->active() && !controls->isDirty() && mode->currentData() == "tracks", "save/reload selected tracks");
    controls->setEnabled(false);
    Check(!mode->isEnabled() && !database->isEnabled() && !run->isEnabled(), "run owns source choice");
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
    controls->resetToDefaults();
    Check(!controls->active() && controls->isDirty(), "reset stages baseline");
    std::cout << "Telemetry controls checks passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
