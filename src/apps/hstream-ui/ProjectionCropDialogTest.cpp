#include "src/apps/hstream-ui/ProjectionCropDialog.h"
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include "src/apps/hstream-ui/AnsiLogFormat.h"

#include <QtTest/qtest_widgets.h>
#include <QtTest/qtestmouse.h>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QTemporaryDir>
#include <QtGui/QPainter>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QToolButton>

#include <cmath>
#include <iostream>

namespace {
bool expect(bool ok, const char* message) {
  if (!ok)
    std::cerr << message << '\n';
  return ok;
}
bool write(const QString& path, const QByteArray& contents, bool executable = false) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  const bool ok = file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
  if (ok && executable)
    file.setPermissions(file.permissions() | QFile::ExeOwner);
  return ok;
}
QByteArray readContents(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
bool waitUntil(const std::function<bool()>& condition, int timeout = 5000) {
  for (int elapsed = 0; elapsed < timeout; elapsed += 20) {
    if (condition())
      return true;
    QTest::qWait(20);
  }
  return condition();
}

// One timing record of a dialog step, as the run log receives it.
bool timedRecord(const QString& record, const QString& step, const QString& detail = {}) {
  return QRegularExpression(QString("^HSTREAM_TIMING scope=dialog step=%1 ms=[0-9]+\\.[0-9]%2$")
                                .arg(step, detail.isEmpty() ? QString() : " detail=" + detail))
      .match(record)
      .hasMatch();
}

// The desktop's log view colours a line by the words in it. A timing record is
// an ordinary line, also when its step found nothing to work on.
bool ordinaryLogLine(const QString& record) {
  return hm::ui::log_message_color(record, false, true).isEmpty() &&
      hm::ui::log_message_color(record, false, false).isEmpty();
}
} // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  hm::stitching::StitchProjectionFraming framing;
  framing.crop = {0.05, 0.95, 0.20, 0.90};
  hm::stitching::StitchCameraSelection camera;
  // Real offline integration/visual check: explicit game path and screenshot path.
  if (argc == 3) {
    framing.auto_fov = true;
    framing.rotation_degrees = {0, -32.511, 2.861};
    ProjectionCropDialog dialog(QString::fromLocal8Bit(argv[1]), framing, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    if (!waitUntil([&]() { return !dialog.sourceRevision().isEmpty(); }, 65000)) {
      std::cerr << dialog.findChild<QLabel*>("projectionCropStatus")->text().toStdString() << '\n';
      return 1;
    }
    dialog.findChild<QCheckBox*>("projectionCropKeepWidth")->setChecked(true);
    QTest::qWait(500);
    dialog.grab().save(QString::fromLocal8Bit(argv[2]));
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    return dialog.result() == QDialog::Accepted ? 0 : 1;
  }
  bool ok = true;
  {
    QTemporaryDir unavailable;
    ProjectionCropDialog dialog(
        unavailable.path(), framing, "general-panini", {100, 0, 0}, camera, "No saved preview for this control test.");
    dialog.show();
    QTest::qWait(20);
    auto* size = dialog.findChild<QToolButton*>("projectionCropWindowSize");
    ok &= expect(
        dialog.windowType() == Qt::Window && dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint) &&
            dialog.isSizeGripEnabled() && size && !size->icon().isNull(),
        "Crop preview must expose normal resizable and maximizable window controls");
    if (size) {
      size->click();
      ok &= expect(waitUntil([&]() { return dialog.isMaximized(); }), "Crop maximize action works");
      size->click();
      ok &= expect(waitUntil([&]() { return !dialog.isMaximized(); }), "Crop restore action works");
    }
    const auto wheel = [](QWidget* widget) {
      widget->setFocus();
      const QPointF center(widget->rect().center());
      QWheelEvent event(
          center,
          widget->mapToGlobal(center.toPoint()),
          {},
          {0, -120},
          Qt::NoButton,
          Qt::NoModifier,
          Qt::NoScrollPhase,
          false);
      QApplication::sendEvent(widget, &event);
    };
    ok &= expect(dialog.windowTitle() == "Frame the rink", "The framing title applies to any camera setup");
    const auto selected = dialog.framing();
    wheel(dialog.findChild<QComboBox*>("projectionCropMode"));
    wheel(dialog.findChild<QDoubleSpinBox*>("projectionCropTop"));
    wheel(dialog.findChild<QCheckBox*>("projectionCropKeepWidth"));
    ok &= expect(
        dialog.framing() == selected && !dialog.findChild<QCheckBox*>("projectionCropKeepWidth")->isChecked(),
        "Focused crop mode, trims and width lock never change through wheel input");
    dialog.close();
  }
  {
    QTemporaryDir partial;
    const auto check_unavailable = [&](const QString& expected) {
      ProjectionCropDialog dialog(partial.path(), framing, "general-panini", {100, 0, 0}, camera);
      QStringList timing;
      dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
      dialog.show();
      auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
      auto* canvas = dialog.findChild<QWidget*>("projectionCropCanvas");
      auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
      mode->setCurrentIndex(mode->findData("manual"));
      const bool explained = waitUntil([&]() { return status->text().contains(expected); });
      const bool visible = canvas->accessibleDescription().contains(expected);
      const bool numeric_available = dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->isEnabled();
      const bool accept_available = dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled();
      dialog.close();
      const bool controls = expect(
          explained && visible && numeric_available && accept_available && dialog.sourceRevision().isEmpty(),
          "An unavailable crop preview must explain why and keep crop controls available");
      const bool record = expect(
          timing.size() == 1 && timedRecord(timing.value(0), "crop-open", "no-preview") &&
              ordinaryLogLine(timing.value(0)),
          "A snapshot that could not be loaded is timed as such, in a line the log view does not colour");
      return controls && record;
    };
    ok &= expect(
        !ordinaryLogLine("HSTREAM_TIMING scope=dialog step=crop-open ms=7.3 detail=failed"),
        "The log view colours a line that says failed, which is why no timing record says it");
    ok &= check_unavailable("Stitching calibration is not available yet");
    ok &= write(partial.filePath("_hockeymon/config.yaml"), "hstream_ui: {stitching_calibration: {status: pending}}\n");
    ok &= check_unavailable("Stitching calibration is incomplete");
    ok &= write(partial.filePath("_hockeymon/config.yaml"), "hstream_ui: {stitching_calibration: {status: failed}}\n");
    ok &= check_unavailable("Stitching calibration failed");
    ok &=
        write(partial.filePath("_hockeymon/config.yaml"), "hstream_ui: {stitching_calibration: {status: complete}}\n");
    ok &= check_unavailable("has not produced all the saved camera images and projection");
    ok &= write(partial.filePath("_hockeymon/config.yaml"), "{}\n");
    ok &= check_unavailable("has not produced all the saved camera images and projection");
    ok &=
        write(partial.filePath("_hockeymon/config.yaml"), "hstream_ui: {stitching_calibration: {status: [invalid]}}\n");
    ok &= check_unavailable("Could not read the game's calibration status");
  }
  {
    ProjectionCropDialog dialog({}, framing, "general-panini", {100, 0, 0}, camera, "No saved calibration.");
    dialog.show();
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* keep = dialog.findChild<QCheckBox*>("projectionCropKeepWidth");
    auto* left = dialog.findChild<QDoubleSpinBox*>("projectionCropLeft");
    auto* right = dialog.findChild<QDoubleSpinBox*>("projectionCropRight");
    ok &= expect(
        mode->currentData() == "manual" && dialog.framing() == framing && !keep->isChecked(),
        "existing manual crop must load exactly with Keep full width unchecked");
    keep->setChecked(true);
    ok &= expect(
        dialog.framing().crop == std::array<double, 4>{0, 1, 0.20, 0.90} && !left->isEnabled() && !right->isEnabled(),
        "Keep full width must change only horizontal edges");
    keep->setChecked(false);
    ok &= expect(dialog.framing().crop == framing.crop, "unlocking width restores the previous horizontal trim");
    right->setValue(90);
    left->setValue(99);
    ok &= expect(dialog.framing().crop[0] < dialog.framing().crop[1], "opposite edges cannot cross");
    mode->setCurrentIndex(mode->findData("auto"));
    ok &= expect(
        dialog.framing().auto_crop && dialog.framing().crop == hm::stitching::StitchProjectionFraming{}.crop &&
            !left->isEnabled(),
        "Auto retains backend auto_crop without a conflicting explicit crop");
    mode->setCurrentIndex(mode->findData("full"));
    ok &= expect(
        !dialog.framing().auto_crop && dialog.framing().crop == hm::stitching::StitchProjectionFraming{}.crop,
        "Full canvas disables Auto and removes all edge trims");
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(
        dialog.framing().crop == hm::stitching::StitchProjectionFraming{}.crop && !keep->isChecked(),
        "Manual must start from the currently shown Full canvas rectangle with Keep full width unchecked");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    QImage image(800, 400, QImage::Format_RGB32);
    image.fill(Qt::gray);
    canvas->setImage(image);
    left->setValue(10);
    right->setValue(10);
    dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->setValue(20);
    QTest::qWait(20);
    const auto fitted = canvas->imageRect();
    const auto anchor = fitted.topLeft() + QPointF(fitted.width() * 0.15, fitted.height() * 0.25);
    const auto saved = dialog.framing();
    QWheelEvent zoom(
        anchor,
        canvas->mapToGlobal(anchor.toPoint()),
        {},
        {0, 480},
        Qt::NoButton,
        Qt::NoModifier,
        Qt::NoScrollPhase,
        false);
    QApplication::sendEvent(canvas, &zoom);
    const auto zoomed = canvas->imageRect();
    ok &= expect(
        zoomed.width() > fitted.width() && std::abs((anchor.x() - zoomed.left()) / zoomed.width() - 0.15) < 0.00001 &&
            std::abs((anchor.y() - zoomed.top()) / zoomed.height() - 0.25) < 0.00001,
        "Wheel zoom keeps the source location under the pointer");
    for (auto button : {Qt::MiddleButton, Qt::LeftButton}) {
      const auto before = canvas->imageRect();
      const QPoint from = canvas->rect().center(), delta(17, 11);
      const auto modifiers = button == Qt::LeftButton ? Qt::ShiftModifier : Qt::NoModifier;
      QTest::mousePress(canvas, button, modifiers, from);
      QTest::mouseRelease(canvas, button, modifiers, from + delta);
      ok &= expect(
          QLineF(before.topLeft() + delta, canvas->imageRect().topLeft()).length() < 0.01 && dialog.framing() == saved,
          "Panning over a manual selection preserves its crop");
    }
    for (auto button : {Qt::MiddleButton, Qt::LeftButton}) {
      const auto view = canvas->imageRect();
      const QPoint center = canvas->rect().center();
      QTest::mousePress(canvas, button, Qt::NoModifier, center);
      QEvent ungrab(QEvent::UngrabMouse);
      QApplication::sendEvent(canvas, &ungrab);
      QTest::mouseMove(canvas, center + QPoint(21, 12));
      QTest::mouseRelease(canvas, button, Qt::NoModifier, center + QPoint(21, 12));
      ok &= expect(
          canvas->imageRect() == view && dialog.framing() == saved,
          "Interrupted pan and crop drags cannot continue on hover");
    }
    const auto bounds = canvas->imageRect();
    const QPoint start = (bounds.topLeft() + QPointF(bounds.width() * 0.10, bounds.height() * 0.20)).toPoint();
    const QPoint end = (bounds.topLeft() + QPointF(bounds.width() * 0.03, bounds.height() * 0.12)).toPoint();
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(canvas, end);
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, end);
    ok &= expect(
        std::abs(dialog.framing().crop[0] - 0.03) < 0.01 && std::abs(dialog.framing().crop[2] - 0.12) < 0.01 &&
            std::abs(dialog.framing().crop[1] - 0.9) < 0.001,
        "dragging a corner edits its two edges in full-canvas coordinates");
    const auto edited = dialog.framing();
    canvas->fitImage();
    ok &= expect(
        canvas->imageRect() == fitted && dialog.framing() == edited, "Fit restores the full preview after editing");
    dialog.close();
    ok &= expect(
        dialog.result() == QDialog::Rejected && framing.crop[0] == 0.05,
        "Cancel must leave the caller's settings unchanged");
  }
  QTemporaryDir game, bin;
  QDir(game.path()).mkpath("_hockeymon");
  const QByteArray pto =
      "p f19 w800 h400 v180 P\"100 0 0\" S80,720,80,360 n\"PNG\"\n"
      "i w100 h100 f0 v90 y-30 p0 r0 n\"left.png\"\n"
      "i w100 h100 f0 v90 y30 p0 r0 n\"right.png\"\n";
  ok &= write(game.filePath("_hockeymon/autooptimiser_out.pto"), pto) &&
      write(game.filePath("_hockeymon/config.yaml"), "{}\n");
  const QByteArray legacy_provenance =
      "version=7\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=800\nsource-canvas-height=400\n"
      "canvas-width=800\ncanvas-height=400\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n"
      "mapping-backend=nona\nprojection=general-panini\nprojection-parameters=100,0,0\n"
      "projection-auto-fov=0\nprojection-horizontal-fov=180\nprojection-auto-canvas=1\nprojection-auto-crop=0\n"
      "camera-configuration=gopro-mission-1\ncamera-horizontal-fov=127.2\ncamera-vertical-fov=95\n"
      "control-point-matcher=akaze-hamming\nakaze-calibration-fingerprint=absent\n";
  const QByteArray provenance = QByteArray(legacy_provenance).replace("version=7", "version=8") +
      "projection-rotation-0=0\nprojection-rotation-1=0\nprojection-rotation-2=0\n"
      "projection-crop-0=0\nprojection-crop-1=1\nprojection-crop-2=0\nprojection-crop-3=1\n";
  ok &= write(game.filePath("_hockeymon/stitching_canvas_provenance"), provenance);
  QImage source(100, 100, QImage::Format_RGB32);
  source.fill(Qt::gray);
  ok &= source.save(game.filePath("_hockeymon/left.png")) && source.save(game.filePath("_hockeymon/right.png"));
  ok &= write(bin.filePath("pano_modify"), "#!/bin/sh\ncp autooptimiser_out.pto full.pto\n", true);
  QImage painted(800, 400, QImage::Format_Grayscale8);
  painted.fill(0);
  {
    QPainter brush(&painted);
    brush.fillRect(QRect(200, 120, 400, 100), Qt::white);
  }
  ok &= painted.save(game.filePath("_hockeymon/panorama_crop_mask.png"));
  for (const QString name :
       {"hm_project.pto",
        "mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif",
        "seam_file.png"})
    ok &= write(game.filePath("_hockeymon/" + name), "fixture");
  qputenv("HM_SCOREBOARD_ONNX_MODEL", bin.filePath("missing-model.onnx").toUtf8());
  qputenv("HM_RINK_ONNX_MODEL", bin.filePath("missing-model.onnx").toUtf8());
  // Generate the bounded preview fixture with real dimensions; the tool only copies it.
  QImage preview(800, 400, QImage::Format_RGB32);
  preview.fill(QColor(120, 160, 180));
  ok &= preview.save(bin.filePath("fixture.png"));
  const QByteArray nona_script =
      "#!/bin/sh\n"
      "if [ -n \"$CROP_NONA_ARGS\" ]; then printf '%s\\n' \"$@\" >\"$CROP_NONA_ARGS\"; fi\n"
      "printf 'startup warning\\n' >&2\n"
      "printf 'remapping crop preview\\n'\n"
      "cp \"" +
      bin.filePath("fixture.png").toUtf8() + "\" full.png\n";
  ok &= write(bin.filePath("nona"), nona_script, true);
  if (!ok)
    return 1;
  const QByteArray path = qgetenv("PATH");
  const QByteArray old_nona_args = qgetenv("CROP_NONA_ARGS");
  qputenv("PATH", bin.path().toUtf8() + ":/usr/bin:/bin");
  qputenv("CROP_NONA_ARGS", bin.filePath("crop-nona-arguments").toUtf8());
  {
    ok &= write(game.filePath("_hockeymon/stitching_canvas_provenance"), legacy_provenance);
    ok &= expect(
        ProjectionCropDialog::savedCalibrationPreviewError(game.path(), framing, "general-panini", {100, 0, 0}, camera)
            .isEmpty(),
        "Reusable version-7 metadata must retain the backend's default zero rotation");
    ProjectionCropDialog dialog(game.path(), framing, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    ok &= expect(
        waitUntil([&]() { return !canvas->imageRect().isEmpty(); }),
        "Reusable legacy calibration must produce a crop preview");
    dialog.close();
    ok &= write(game.filePath("_hockeymon/stitching_canvas_provenance"), provenance);
  }
  {
    // Old image artifacts do not make a pending calibration ready.
    ok &= write(game.filePath("_hockeymon/config.yaml"), "hstream_ui: {stitching_calibration: {status: pending}}\n");
    ProjectionCropDialog dialog(game.path(), framing, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    ok &= expect(
        waitUntil([&]() {
          return dialog.findChild<QLabel*>("projectionCropStatus")
              ->text()
              .contains("Stitching calibration is incomplete");
        }) &&
            dialog.sourceRevision().isEmpty(),
        "Pending calibration must be explained even when old preview artifacts exist");
    dialog.close();
    ok &= write(game.filePath("_hockeymon/config.yaml"), "{}\n");
  }
  {
    QTemporaryDir staging;
    for (const QString name : {"autooptimiser_out.pto", "left.png", "right.png"})
      ok &= QFile::copy(game.filePath("_hockeymon/" + QString(name)), staging.filePath(name));
    ok &= write(staging.filePath(".autooptimiser_out.aligned.pto"), pto);
    hm::stitching::StitchProjectionFraming full;
    ProjectionCropDialog dialog(staging.path(), full, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    ok &= expect(
        waitUntil([&]() { return !dialog.sourceRevision().isEmpty(); }) &&
            dialog.findChild<QComboBox*>("projectionCropMode")->currentData() == "full" &&
            !dialog.framing().auto_crop && !dialog.geometry().empty(),
        "In-progress crop preview must use staged images without published config and default to no cropping");
    dialog.closeAfterBackendCompletion();
    ok &= expect(
        dialog.closedAfterBackendCompletion() && dialog.result() == QDialog::Rejected,
        "Backend completion must dismiss an in-progress crop selector");
  }
  for (bool edit_before_preview : {false, true}) {
    auto automatic = framing;
    automatic.auto_crop = true;
    automatic.crop = {0, 1, 0, 1};
    ProjectionCropDialog dialog(game.path(), automatic, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    mode->setCurrentIndex(mode->findData("manual"));
    if (edit_before_preview)
      dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->setValue(30);
    // Loading is asynchronous: changing mode early must still seed Auto's bounds,
    // but a late preview must never overwrite a selection the user already edited.
    ok &= expect(waitUntil([&]() { return !dialog.sourceRevision().isEmpty(); }), "full preview must become available");
    const auto auto_ready = [&]() { return dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled(); };
    ok &= expect(waitUntil(auto_ready), "automatic bounds must become available");
    ok &= expect(
        dialog.framing().crop ==
            (edit_before_preview ? std::array<double, 4>{0, 1, 0.3, 1}
                                 : std::array<double, 4>{0.125, 0.875, 0.05, 0.8}),
        "late Auto bounds must seed only an untouched manual selection");
    dialog.close();
  }
  {
    hm::stitching::StitchProjectionFraming full;
    ProjectionCropDialog dialog(game.path(), full, "general-panini", {100, 0, 0}, camera);
    // The dialog's own work, as the run log receives it.
    QStringList timing;
    dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
    dialog.show();
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* keep = dialog.findChild<QCheckBox*>("projectionCropKeepWidth");
    auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    ok &= expect(
        mode->currentData() == "full" && !keep->isChecked() && blend && !blend->isChecked(),
        "Full canvas must open with crop constraints and blended preview disabled");
    mode->setCurrentIndex(mode->findData("auto"));
    ok &= expect(
        waitUntil([&]() { return dialog.findChild<QLabel*>("projectionCropCoverage")->text().contains("75.0%"); }),
        "Auto selected after opening must show its calculated rectangle");
    auto* mask = dialog.findChild<QCheckBox*>("projectionCropShowMask");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    ok &= expect(mask && mask->isEnabled() && !mask->isChecked(), "Saved ice enables the optional rink mask");
    if (mask) {
      const auto original = dialog.framing();
      const auto point = canvas->imageRect().center();
      canvas->zoomBy(2, point);
      const auto pixels = canvas->grab().toImage();
      mask->setChecked(true);
      const auto highlighted = canvas->grab().toImage();
      mask->setChecked(false);
      ok &= expect(
          highlighted.pixelColor(point.toPoint()).green() > pixels.pixelColor(point.toPoint()).green() &&
              pixels == canvas->grab().toImage() && dialog.framing() == original,
          "Toggling the projected mask changes only ice pixels in the zoomed preview");
    }
    const QByteArray hard_arguments = readContents(bin.filePath("crop-nona-arguments"));
    ok &= expect(
        hard_arguments.contains("-v\n") && hard_arguments.contains("--seam=hard\n") &&
            !hard_arguments.contains("--seam=blend\n"),
        "Crop preview must report NONA stages and default to hard-seam composition");
    blend->setChecked(true);
    ok &= expect(
        !accept->isEnabled() && waitUntil([&]() {
          return accept->isEnabled() && readContents(bin.filePath("crop-nona-arguments")).contains("--seam=blend\n");
        }),
        "Blend preview seams must rerender the crop preview with blended composition");
    const auto timed = [&timing](int index, const QString& step, const QString& detail = {}) {
      return timedRecord(timing.value(index), step, detail);
    };
    ok &= expect(
        timing.size() == 4 && timed(0, "crop-open") && timed(1, "crop-preview", "hard") && timed(2, "crop-estimate") &&
            timed(3, "crop-preview", "blend"),
        "The snapshot, each render and the estimate are each reported once");
    ok &= write(bin.filePath("nona"), "#!/bin/sh\nprintf 'rerender failed' >&2\nexit 1\n", true);
    blend->setChecked(false);
    ok &= expect(
        waitUntil([&]() { return dialog.findChild<QLabel*>("projectionCropStatus")->text().contains("Keeping"); }) &&
            accept->isEnabled() && blend->isChecked() && !dialog.sourceRevision().isEmpty(),
        "A failed optional rerender must retain the prior usable preview and seam selection");
    ok &= write(bin.filePath("nona"), nona_script, true);
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(
        dialog.framing().crop == std::array<double, 4>{0.125, 0.875, 0.05, 0.8} && !keep->isChecked(),
        "Manual must start from the Auto rectangle currently on screen");
    dialog.close();
  }
  {
    ok &= write(
        bin.filePath("nona"),
        "#!/bin/sh\nprintf 'startup warning\\n' >&2\nprintf 'remapping crop preview\\n'\nexec sleep 30\n",
        true);
    ProjectionCropDialog dialog(game.path(), framing, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    ok &= expect(
        status && waitUntil([&]() { return status->text().contains("remapping crop preview"); }),
        "An active crop renderer streams its current NONA stage into the dialog");
    QElapsedTimer elapsed;
    elapsed.start();
    dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
    ok &= expect(
        elapsed.elapsed() < 4000 && dialog.result() == QDialog::Rejected,
        "Cancel stops an active crop renderer promptly");
    ok &= write(bin.filePath("nona"), nona_script, true);
  }
  {
    framing.auto_crop = true;
    framing.crop = {0, 1, 0, 1};
    ProjectionCropDialog dialog(game.path(), framing, "general-panini", {100, 0, 0}, camera);
    QStringList timing;
    dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
    dialog.show();
    auto* coverage = dialog.findChild<QLabel*>("projectionCropCoverage");
    ok &= expect(
        waitUntil([&]() { return coverage->text().contains("75.0%"); }),
        "Auto preview must include the saved painted mask and native pixel margin");
    if (dialog.sourceRevision().isEmpty())
      std::cerr << dialog.findChild<QLabel*>("projectionCropStatus")->text().toStdString() << '\n';
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* keep = dialog.findChild<QCheckBox*>("projectionCropKeepWidth");
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(
        dialog.framing().crop == std::array<double, 4>{0.125, 0.875, 0.05, 0.8} && !keep->isChecked(),
        "Manual can start from the Auto rectangle with Keep full width unchecked");
    write(game.filePath("_hockeymon/config.yaml"), "changed: true\n");
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    ok &= expect(dialog.result() != QDialog::Accepted, "a stale calibration preview cannot be applied");
    ok &= expect(
        timing.value(timing.size() - 1).startsWith("HSTREAM_TIMING scope=dialog step=crop-accept ms="),
        "The check at Use crop is reported, also when it refuses");
    dialog.close();
  }
  {
    ok &= write(game.filePath("_hockeymon/config.yaml"), "hstream_ui: {stitching_calibration: {status: complete}}\n");
    ok &= write(bin.filePath("nona"), "#!/bin/sh\nprintf 'invalid preview' > full.png\n", true);
    ProjectionCropDialog dialog(game.path(), framing, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    ok &= expect(
        waitUntil([&]() { return status->text().contains("The rendered crop preview could not be loaded:"); }) &&
            !status->text().contains("calibration is incomplete") && dialog.sourceRevision().isEmpty(),
        "An image decode failure after valid calibration must be distinguished from incomplete calibration");
    dialog.close();
  }
  if (old_nona_args.isNull())
    qunsetenv("CROP_NONA_ARGS");
  else
    qputenv("CROP_NONA_ARGS", old_nona_args);
  qputenv("PATH", path);
  return ok ? 0 : 1;
}
