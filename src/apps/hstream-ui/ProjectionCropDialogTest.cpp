#include "src/apps/hstream-ui/ProjectionCropDialog.h"
#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "src/apps/hstream-ui/AnsiLogFormat.h"

#include <QtTest/qtest_widgets.h>
#include <QtTest/qtestmouse.h>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QTemporaryDir>
#include <QtGui/QAccessible>
#include <QtGui/QPainter>
#include <QtGui/QWheelEvent>
#include <QtTest/QTest>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDialogButtonBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QToolButton>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>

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

// An Auto estimate the test holds open the way a model load holds the real
// one: once it has started it does not look at its cancellation again until
// it is released. It gives up by itself after a while, so that a dialog which
// waits for it fails its test instead of hanging it.
struct HeldEstimate {
  std::mutex mutex;
  std::condition_variable changed;
  std::filesystem::path game_directory;
  bool started{false};
  bool released{false};
  bool finished{false};
  bool cancelled{false};
  // Read first, as the real estimate does before it first asks whether it was
  // cancelled: the dialog's preview files and, outside a solve, the game's
  // saved state under its artifact lock. For this long, or with `hold_read`
  // until releaseRead().
  std::chrono::milliseconds locked_read{0};
  bool hold_read{false};
  bool read_released{false};
  bool locked{false};
  // The read has ended, and the preview files were still there when it did.
  bool read_done{false};
  bool files_present{false};
  // Return an error instead of a rectangle.
  bool fail{false};

  bool is(bool HeldEstimate::* flag) {
    const std::lock_guard<std::mutex> lock(mutex);
    return this->*flag;
  }
  void release() {
    const std::lock_guard<std::mutex> lock(mutex);
    released = true;
    changed.notify_all();
  }
  void releaseRead() {
    const std::lock_guard<std::mutex> lock(mutex);
    read_released = true;
    changed.notify_all();
  }
  static std::shared_ptr<HeldEstimate> install(
      std::chrono::milliseconds locked_read = {},
      bool hold_read = false,
      bool fail = false) {
    auto held = std::make_shared<HeldEstimate>();
    held->locked_read = locked_read;
    held->hold_read = hold_read;
    held->fail = fail;
    ProjectionCropDialog::setEstimateForTesting(
        [held](
            const std::filesystem::path& game,
            const std::filesystem::path& project,
            const std::filesystem::path& preview,
            const std::function<bool()>& cancelled) -> absl::StatusOr<ProjectionCropPreview> {
          if (held->locked_read.count() > 0 || held->hold_read) {
            absl::StatusOr<std::unique_ptr<hm::stitching::CanvasConstraintArtifactLock>> lock(nullptr);
            if (!game.empty())
              lock = hm::stitching::try_lock_canvas_constraint_snapshot(game);
            std::unique_lock<std::mutex> guard(held->mutex);
            held->locked = lock.ok() && *lock;
            held->started = true;
            if (held->hold_read) {
              held->changed.wait_for(guard, std::chrono::seconds(8), [&held] { return held->read_released; });
            } else {
              guard.unlock();
              std::this_thread::sleep_for(held->locked_read);
              guard.lock();
            }
            std::error_code error;
            held->files_present = std::filesystem::exists(project, error) && std::filesystem::exists(preview, error);
            held->read_done = true;
          }
          cancelled();
          std::unique_lock<std::mutex> lock(held->mutex);
          held->game_directory = game;
          held->started = true;
          held->changed.wait_for(lock, std::chrono::seconds(8), [&held] { return held->released; });
          lock.unlock();
          const bool was_cancelled = cancelled();
          lock.lock();
          held->cancelled = was_cancelled;
          held->finished = true;
          if (held->fail)
            return absl::NotFoundError("no ice in this preview");
          return ProjectionCropPreview{{0.125, 0.875, 0.05, 0.8}, {}};
        });
    return held;
  }
  // Lets the thread end, waits for it and restores the real estimate.
  bool finish() {
    release();
    const bool ended = waitUntil([this] { return is(&HeldEstimate::finished); }, 10000);
    ProjectionCropDialog::setEstimateForTesting({});
    return ended;
  }
};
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
    // The seam choice is offered once the preview is drawn and the estimate has ended.
    if (!waitUntil([&]() { return dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled(); }, 65000)) {
      std::cerr << dialog.findChild<QLabel*>("projectionCropStatus")->text().toStdString() << '\n';
      return 1;
    }
    dialog.findChild<QCheckBox*>("projectionCropKeepWidth")->setChecked(true);
    QTest::qWait(500);
    dialog.grab().save(QString::fromLocal8Bit(argv[2]));
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    return dialog.result() == QDialog::Accepted ? 0 : 1;
  }
  QTemporaryDir home;
  if (!home.isValid())
    return 1;
  qputenv("HOME", home.path().toUtf8());
  qunsetenv("HSTREAM_USER_CONFIG_SNAPSHOT");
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
    ok &= expect(
        dialog.findChild<QComboBox*>("projectionCropMode")->accessibleName() == "Crop mode",
        "The crop mode selector stands without a label and needs a name of its own");
    // On Linux Qt reports a combo box by its current text and takes its name
    // from the label it is the buddy of: the selector has one, of no size.
    QAccessibleInterface* mode_accessible =
        QAccessible::queryAccessibleInterface(dialog.findChild<QComboBox*>("projectionCropMode"));
    const auto mode_labels = mode_accessible
        ? mode_accessible->relations(QAccessible::Label)
        : QList<std::pair<QAccessibleInterface*, QAccessible::Relation>>();
    auto* mode_name = dialog.findChild<QLabel*>("projectionCropModeName");
    ok &= expect(
        mode_labels.size() == 1 && mode_labels.front().first &&
            mode_labels.front().first->text(QAccessible::Name) == "Crop mode" && mode_name &&
            mode_labels.front().first->object() == mode_name && !mode_name->isHidden() &&
            mode_name->size().isEmpty(),
        "Assistive technology must find the crop mode selector's name in a label that takes no room");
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
  const QByteArray pano_modify_script = "#!/bin/sh\ncp autooptimiser_out.pto full.pto\n";
  ok &= write(bin.filePath("pano_modify"), pano_modify_script, true);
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
  const auto stage = [&](const QTemporaryDir& staging) {
    bool staged = write(staging.filePath(".autooptimiser_out.aligned.pto"), pto);
    for (const QString name : {"autooptimiser_out.pto", "left.png", "right.png"})
      staged &= QFile::copy(game.filePath("_hockeymon/" + QString(name)), staging.filePath(name));
    return staged;
  };
  // A tool that does not finish while the test looks at its dialog.
  const QByteArray sleeping_tool = "#!/bin/sh\nexec sleep 30\n";
  const hm::stitching::StitchProjectionFraming uncropped;
  for (bool edit_before_preview : {false, true}) {
    // The solve's prompt. Auto there is only a flag, and calibration works the
    // rectangle out.
    auto automatic = framing;
    automatic.auto_crop = true;
    automatic.crop = {0, 1, 0, 1};
    QTemporaryDir staging(game.filePath("_hockeymon/hstream-stitch-XXXXXX"));
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(staging.path(), automatic, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* coverage = dialog.findChild<QLabel*>("projectionCropCoverage");
    const auto waiting = [&]() { return !accept->isEnabled() && coverage->text().contains("Use crop waits for it"); };
    const auto answerable = [&]() {
      return accept->isEnabled() && !coverage->text().contains("Use crop waits for it");
    };
    ok &= expect(answerable(), "In a solve Auto can be used before its estimate");
    mode->setCurrentIndex(mode->findData("manual"));
    // The one answer a solve's Use crop waits for: a Manual rectangle taken
    // from Auto before Auto has one, which the estimate replaces while it is
    // untouched.
    ok &= expect(
        waiting(), "An untouched Manual rectangle taken from Auto waits for the estimate, and the dialog says so");
    if (edit_before_preview) {
      dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->setValue(30);
      ok &= expect(
          answerable(), "The first edit makes the rectangle the operator's own, and Use crop is available at once");
    }
    ok &= expect(
        waitUntil([&]() { return held->is(&HeldEstimate::started); }) &&
            (edit_before_preview ? answerable() : waiting()),
        "Neither the render nor the running estimate changes which of the two it is");
    held->release();
    // The seam choice is offered once the preview is drawn and the estimate has ended.
    const auto auto_ready = [&]() { return dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled(); };
    ok &= expect(waitUntil(auto_ready), "automatic bounds must become available in a solve");
    ok &= expect(
        answerable() &&
            dialog.framing().crop ==
                (edit_before_preview ? std::array<double, 4>{0, 1, 0.3, 1}
                                     : std::array<double, 4>{0.125, 0.875, 0.05, 0.8}),
        "late Auto bounds must seed only an untouched manual selection, and end the wait");
    dialog.close();
    ok &= expect(
        held->finish() && !held->is(&HeldEstimate::cancelled) && held->game_directory == game.path().toStdString(),
        "A solve's estimate runs to completion with the game directory for its YAML margins");
  }
  ok &= write(
      game.filePath("_hockeymon/config.yaml"),
      "stitching:\n  auto_crop_horizontal_margin_fraction: 0.05\n  auto_crop_vertical_margin_fraction: 0.15\n");
  for (bool edit_before_preview : {false, true}) {
    // The saved editor, on the game's saved masks.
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
    ok &= expect(
        waitUntil([&]() { return !dialog.sourceRevision().isEmpty(); }), "the calibration snapshot must be validated");
    // The seam choice is offered once the preview is drawn and the estimate has ended.
    const auto auto_ready = [&]() { return dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled(); };
    ok &= expect(waitUntil(auto_ready), "automatic bounds must become available");
    ok &= expect(
        dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled() &&
            dialog.framing().crop ==
                (edit_before_preview ? std::array<double, 4>{0, 1, 0.3, 1}
                                     : std::array<double, 4>{0.2, 0.8, 0.15, 0.55}),
        "Auto uses the game's margins and seeds only an untouched manual selection");
    dialog.close();
  }
  ok &= write(game.filePath("_hockeymon/config.yaml"), "{}\n");
  {
    // A solve's wait also ends when no estimate can come any more. The preview
    // is unavailable from the start:
    auto automatic = framing;
    automatic.auto_crop = true;
    automatic.crop = {0, 1, 0, 1};
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto waiting = [](ProjectionCropDialog& dialog) {
      return !dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled() &&
          dialog.findChild<QLabel*>("projectionCropCoverage")->text().contains("Use crop waits for it");
    };
    const auto answerable = [](ProjectionCropDialog& dialog) {
      return dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled() &&
          !dialog.findChild<QLabel*>("projectionCropCoverage")->text().contains("Use crop waits for it");
    };
    const auto choose_manual = [](ProjectionCropDialog& dialog) {
      auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
      mode->setCurrentIndex(mode->findData("manual"));
    };
    {
      ProjectionCropDialog dialog(
          staging.path(), automatic, "general-panini", {100, 0, 0}, camera, "No preview for this test.", nullptr, true);
      choose_manual(dialog);
      ok &= expect(
          answerable(dialog), "Manual taken from Auto does not wait for an estimate when there is no preview at all");
    }
    {
      // its first render fails:
      ok &= write(bin.filePath("nona"), "#!/bin/sh\nprintf 'first render failed' >&2\nexit 1\n", true);
      ProjectionCropDialog dialog(staging.path(), automatic, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
      dialog.show();
      choose_manual(dialog);
      ok &= expect(waiting(dialog), "Manual taken from Auto waits while the first render may still bring an estimate");
      ok &= expect(
          waitUntil([&]() { return answerable(dialog); }) &&
              dialog.findChild<QLabel*>("projectionCropStatus")->text().contains("nona failed"),
          "The wait ends when the first render fails: no estimate will replace the rectangle");
      dialog.close();
      ok &= write(bin.filePath("nona"), nona_script, true);
    }
    {
      // or the estimate returns without a rectangle.
      const auto held = HeldEstimate::install({}, false, /*fail=*/true);
      ProjectionCropDialog dialog(staging.path(), automatic, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
      QStringList timing;
      dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
      dialog.show();
      choose_manual(dialog);
      ok &= expect(
          waitUntil([&]() { return held->is(&HeldEstimate::started); }) && waiting(dialog),
          "Manual taken from Auto waits while the estimate runs");
      held->release();
      ok &= expect(
          waitUntil([&]() { return answerable(dialog); }) && dialog.framing().crop == std::array<double, 4>{0, 1, 0, 1},
          "The wait ends when the estimate returns nothing, and the rectangle stays the one shown");
      ok &= expect(
          timedRecord(timing.value(timing.size() - 1), "crop-estimate", "no-estimate") &&
              ordinaryLogLine(timing.value(timing.size() - 1)),
          "An estimate without a rectangle is timed as such, in a line the log view does not colour");
      dialog.close();
      ok &= expect(held->finish(), "The estimate that returned nothing has ended");
    }
  }
  {
    // A dialog that is closed before it has handled an event does not load its snapshot afterwards.
    const hm::stitching::StitchProjectionFraming full;
    ProjectionCropDialog dialog(game.path(), full, "general-panini", {100, 0, 0}, camera);
    QStringList timing;
    dialog.setTimingSink([&timing](const QString& record) { timing.push_back(record); });
    dialog.reject();
    QTest::qWait(100);
    ok &= expect(
        timing.isEmpty() && dialog.sourceRevision().isEmpty() &&
            dialog.findChild<QLabel*>("projectionCropStatus")->text().startsWith("Rendering the full projection"),
        "A dialog closed before its first event does not load, hash or render anything");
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
        waitUntil([&]() { return dialog.findChild<QLabel*>("projectionCropCoverage")->text().contains("70.0%"); }),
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
        !accept->isEnabled() && !blend->isEnabled() && waitUntil([&]() {
          return accept->isEnabled() && blend->isEnabled() &&
              readContents(bin.filePath("crop-nona-arguments")).contains("--seam=blend\n");
        }),
        "Blend preview seams must rerender the crop preview with blended composition, and a saved editor's Use crop "
        "waits for the rerender");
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
        dialog.framing().crop == std::array<double, 4>{0.15, 0.85, 0.20, 0.55} && !keep->isChecked(),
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
    // A solve's Use crop does not wait for the preview: Manual returns the rectangle on screen.
    QTemporaryDir staging;
    ok &= stage(staging) && write(bin.filePath("nona"), sleeping_tool, true);
    ProjectionCropDialog dialog(staging.path(), uncropped, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    ok &= expect(accept->isEnabled(), "Use crop is available from the moment the dialog exists");
    dialog.show();
    ok &= expect(
        waitUntil([&]() { return status->text().startsWith("Rendering fast hard-seam"); }) && accept->isEnabled() &&
            canvas->imageRect().isEmpty() && !dialog.sourceRevision().isEmpty() && !dialog.geometry().empty(),
        "Use crop stays available, and the choice is bound to the snapshot, while the preview is being rendered");
    mode->setCurrentIndex(mode->findData("manual"));
    dialog.findChild<QDoubleSpinBox*>("projectionCropLeft")->setValue(5);
    dialog.findChild<QDoubleSpinBox*>("projectionCropRight")->setValue(5);
    dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->setValue(20);
    dialog.findChild<QDoubleSpinBox*>("projectionCropBottom")->setValue(10);
    QElapsedTimer elapsed;
    elapsed.start();
    accept->click();
    ok &= expect(
        dialog.result() == QDialog::Accepted && elapsed.elapsed() < 2000 && !dialog.framing().auto_crop &&
            dialog.framing().crop == std::array<double, 4>{0.05, 0.95, 0.20, 0.90},
        "Use crop returns the typed rectangle without waiting for the render");
    ok &= write(bin.filePath("nona"), nona_script, true);
  }
  for (const QString choice : {"auto", "full"}) {
    // Neither Auto nor Full canvas waits for the estimate: Auto returns only its flag.
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(staging.path(), uncropped, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    ok &= expect(
        waitUntil([&]() { return held->is(&HeldEstimate::started); }), "The estimate starts once the preview is drawn");
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    mode->setCurrentIndex(mode->findData(choice));
    QElapsedTimer elapsed;
    elapsed.start();
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    ok &= expect(
        dialog.result() == QDialog::Accepted && elapsed.elapsed() < 2000 && !held->is(&HeldEstimate::finished) &&
            dialog.framing().auto_crop == (choice == "auto") && dialog.framing().crop == uncropped.crop,
        "Use crop answers Auto and Full canvas while the estimate is still running");
    ok &= expect(held->finish() && held->is(&HeldEstimate::cancelled), "An answered dialog cancels its estimate");
  }
  {
    // A solve's Use crop does not wait for a rerender either.
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    held->release();
    ProjectionCropDialog dialog(staging.path(), uncropped, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
    ok &= expect(waitUntil([&]() { return blend->isEnabled(); }), "A solve's preview is drawn and its estimate ends");
    ok &= write(bin.filePath("nona"), sleeping_tool, true);
    blend->setChecked(true);
    ok &= expect(!blend->isEnabled() && accept->isEnabled(), "A solve's Use crop stays available during a rerender");
    accept->click();
    ok &= expect(dialog.result() == QDialog::Accepted, "A solve's Use crop answers while the rerender runs");
    ok &= expect(held->finish(), "The solve's estimate has ended") && write(bin.filePath("nona"), nona_script, true);
  }
  {
    // Outside a solve, in Adjust crop and in the review before Play, Use crop
    // waits for the preview, also for a typed rectangle: as it did before the
    // solve's prompt answered early, and as the browser's saved editor does.
    ok &= write(bin.filePath("nona"), sleeping_tool, true);
    ProjectionCropDialog dialog(game.path(), uncropped, "general-panini", {100, 0, 0}, camera);
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    dialog.show();
    ok &= expect(
        waitUntil([&]() { return status->text().startsWith("Rendering fast hard-seam"); }) && !accept->isEnabled(),
        "A saved editor's Use crop waits while the preview is being rendered");
    for (const QString choice : {"manual", "auto", "full"}) {
      mode->setCurrentIndex(mode->findData(choice));
      if (choice == "manual")
        dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->setValue(20);
      accept->click();
      ok &= expect(
          !accept->isEnabled() && dialog.result() != QDialog::Accepted && dialog.isVisible(),
          "A saved editor waits for the preview in every mode, and for a rectangle the operator typed");
    }
    dialog.close();
    ok &= write(bin.filePath("nona"), nona_script, true);
  }
  {
    // It waits for the estimate as well, and is available once that has ended.
    // The line under the trims says so while an untouched rectangle taken from
    // Auto is about to be replaced. An edit ends that sentence, not the wait.
    auto automatic = framing;
    automatic.auto_crop = true;
    automatic.crop = {0, 1, 0, 1};
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(game.path(), automatic, "general-panini", {100, 0, 0}, camera);
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* coverage = dialog.findChild<QLabel*>("projectionCropCoverage");
    const auto says_it_waits = [&]() { return coverage->text().contains("Use crop waits for it"); };
    dialog.show();
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(
        accept->isEnabled() && !says_it_waits(),
        "Until its render starts a saved editor is as it was: Use crop is available, and nothing says it waits");
    ok &= expect(
        waitUntil([&]() { return held->is(&HeldEstimate::started); }) && !accept->isEnabled() && says_it_waits(),
        "A saved editor's Use crop waits while the estimate runs, and says so for a rectangle Auto will replace");
    // Return in a trim field makes the field report the value it has. That is not an edit.
    QTest::keyClick(dialog.findChild<QDoubleSpinBox*>("projectionCropTop"), Qt::Key_Return);
    ok &= expect(
        !accept->isEnabled() && says_it_waits() && dialog.result() != QDialog::Accepted && dialog.isVisible(),
        "Return in a trim field whose number was not changed leaves the sentence, and the wait, as they were");
    dialog.findChild<QDoubleSpinBox*>("projectionCropTop")->setValue(20);
    accept->click();
    ok &= expect(
        !accept->isEnabled() && !says_it_waits() && dialog.result() != QDialog::Accepted && dialog.isVisible(),
        "A saved editor waits for the estimate with a typed rectangle too, without the sentence");
    held->release();
    ok &= expect(waitUntil([&]() { return accept->isEnabled(); }), "Use crop is available once the estimate has ended");
    accept->click();
    ok &= expect(
        dialog.result() == QDialog::Accepted && dialog.framing().crop == std::array<double, 4>{0, 1, 0.2, 1},
        "The saved editor then returns the typed rectangle, which the estimate did not replace");
    ok &=
        expect(held->finish() && !held->is(&HeldEstimate::cancelled), "Nothing cancelled the saved editor's estimate");
  }
  {
    // Cancel, and the dialog going away, do not wait for a running estimate either.
    const auto held = HeldEstimate::install();
    auto dialog = std::make_unique<ProjectionCropDialog>(
        game.path(), uncropped, "general-panini", std::vector<double>{100, 0, 0}, camera);
    dialog->show();
    ok &= expect(waitUntil([&]() { return held->is(&HeldEstimate::started); }), "The estimate runs before Cancel");
    QElapsedTimer elapsed;
    elapsed.start();
    dialog->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
    const bool rejected = dialog->result() == QDialog::Rejected;
    dialog.reset();
    ok &= expect(
        rejected && elapsed.elapsed() < 2000 && !held->is(&HeldEstimate::finished),
        "Cancel and closing the dialog return while the estimate is still running");
    ok &= expect(held->finish() && held->is(&HeldEstimate::cancelled), "A cancelled dialog cancels its estimate");
  }
  {
    const auto held = HeldEstimate::install();
    auto dialog = std::make_unique<ProjectionCropDialog>(
        game.path(), uncropped, "general-panini", std::vector<double>{100, 0, 0}, camera);
    ok &= expect(waitUntil([&]() { return held->is(&HeldEstimate::started); }), "The estimate runs before destruction");
    QElapsedTimer elapsed;
    elapsed.start();
    dialog.reset();
    ok &= expect(
        elapsed.elapsed() < 2000 && !held->is(&HeldEstimate::finished),
        "Destroying a dialog that was never closed does not wait for its estimate");
    ok &= expect(held->finish() && held->is(&HeldEstimate::cancelled), "A destroyed dialog cancels its estimate");
  }
  {
    // What a dialog does wait for, in a solve too: the estimate reading the two
    // preview files in the dialog's temporary directory, which it does before
    // it first asks whether it was cancelled. The directory goes with the dialog.
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install(std::chrono::milliseconds(300));
    auto dialog = std::make_unique<ProjectionCropDialog>(
        staging.path(), uncropped, "general-panini", std::vector<double>{100, 0, 0}, camera, QString(), nullptr, true);
    dialog->show();
    ok &= expect(waitUntil([&]() { return held->is(&HeldEstimate::started); }), "The estimate starts reading");
    dialog.reset();
    ok &= expect(
        held->is(&HeldEstimate::read_done) && held->is(&HeldEstimate::files_present),
        "A dialog that goes away waits until its estimate has read the preview files it is about to remove");
    ok &= expect(held->finish() && held->is(&HeldEstimate::cancelled), "That estimate is cancelled as well");
  }
  {
    // An accepted answer has one deadline for that read. Here the read does not
    // end: Use crop waits its two seconds once, not once before its check and
    // once more when the dialog closes.
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install({}, /*hold_read=*/true);
    ProjectionCropDialog dialog(staging.path(), uncropped, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    ok &= expect(waitUntil([&]() { return held->is(&HeldEstimate::started); }), "A solve's estimate starts reading");
    QElapsedTimer elapsed;
    elapsed.start();
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    const qint64 waited = elapsed.elapsed();
    if (waited < 1900 || waited >= 3500)
      std::cerr << "Use crop returned after " << waited << " ms\n";
    ok &= expect(
        dialog.result() == QDialog::Accepted && waited >= 1900 && waited < 3500,
        "An accepted Use crop waits two seconds for a read that does not end, and waits them once");
    held->releaseRead();
    ok &= expect(
        held->finish() && held->is(&HeldEstimate::cancelled), "The accepted answer cancelled the estimate it left");
  }
  {
    // Outside a solve the estimate first reads the game's saved masks under the
    // artifact lock. A dialog that goes away waits that read out as well: the
    // lock is free for whoever saves or reopens the editor next.
    const auto held = HeldEstimate::install(std::chrono::milliseconds(400));
    ProjectionCropDialog dialog(game.path(), uncropped, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    ok &= expect(
        waitUntil([&]() { return held->is(&HeldEstimate::started); }) && held->is(&HeldEstimate::locked),
        "The estimate holds the artifact lock while it reads the saved masks");
    dialog.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Cancel)->click();
    const auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(game.path().toStdString());
    ok &= expect(
        !dialog.isVisible() && held->is(&HeldEstimate::read_done) && lock.ok() && *lock,
        "Cancel returns once the estimate is off the artifact lock");
    ok &= expect(held->finish() && held->is(&HeldEstimate::cancelled), "The estimate is cancelled after its read");
  }
  {
    // The dialog lets go of an estimate once it has first asked whether it was
    // cancelled, because the library has finished with the game, the project
    // and the preview by then. Take all three away at that first question: the
    // estimate still comes out as it does when it is left alone.
    QTemporaryDir scratch;
    const QString project = scratch.filePath("autooptimiser_out.pto"), picture = scratch.filePath("full.png");
    bool locked = false;
    const auto estimate = [&](bool disturb) {
      QFile::remove(picture);
      ok &= write(project, pto) && QFile::copy(bin.filePath("fixture.png"), picture);
      std::unique_ptr<hm::stitching::CanvasConstraintArtifactLock> kept;
      bool asked = false;
      return readProjectionCropPreview(game.path().toStdString(), project.toStdString(), picture.toStdString(), [&]() {
        if (disturb && !asked) {
          auto lock = hm::stitching::try_lock_canvas_constraint_artifacts(game.path().toStdString());
          if (lock.ok() && *lock)
            kept = std::move(*lock);
          locked = kept != nullptr;
          QFile::remove(project);
          QFile::remove(picture);
        }
        asked = true;
        return false;
      });
    };
    const auto alone = estimate(false);
    const auto disturbed = estimate(true);
    ok &= expect(
        alone.ok() && disturbed.ok() && locked && alone->crop == std::array<double, 4>{0.15, 0.85, 0.20, 0.55} &&
            disturbed->crop == alone->crop && !alone->rink_mask.isNull() && disturbed->rink_mask == alone->rink_mask,
        "An estimate has read the game, the project and the preview before it first asks whether it was cancelled");
  }
  for (bool stale : {false, true}) {
    // A saved editor's Use crop is available until the render starts, as it
    // was. From the moment the snapshot is validated the answer is checked
    // against it, where it used to be checked only once the preview was drawn.
    ok &= write(bin.filePath("pano_modify"), sleeping_tool, true);
    ProjectionCropDialog dialog(game.path(), uncropped, "general-panini", {100, 0, 0}, camera);
    dialog.show();
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    ok &= expect(
        waitUntil([&]() { return !dialog.sourceRevision().isEmpty(); }) && !dialog.geometry().empty() &&
            accept->isEnabled() && status->text().startsWith("Rendering the full projection"),
        "A saved choice is bound to its calibration before the render starts, when Use crop is still available");
    if (stale)
      ok &= write(game.filePath("_hockeymon/config.yaml"), "changed: true\n");
    accept->click();
    ok &= expect(
        stale ? dialog.result() != QDialog::Accepted && dialog.isVisible() &&
                status->text() == "Calibration or game settings changed. Cancel and reopen the crop editor."
              : dialog.result() == QDialog::Accepted,
        stale ? "A calibration that changed is refused before the render starts too"
              : "Use crop before the render starts is accepted against the validated snapshot");
    dialog.close();
    ok &= write(game.filePath("_hockeymon/config.yaml"), "{}\n") &&
        write(bin.filePath("pano_modify"), pano_modify_script, true);
  }
  // What a solve's calibration directory holds changes under its dialog.
  const auto change_solve = [&](const QTemporaryDir& staging) {
    return write(staging.filePath(".autooptimiser_out.aligned.pto"), pto + "# changed under the dialog\n");
  };
  const QString solve_refusal = "Calibration changed. Cancel calibration and retry.";
  {
    // A refused answer leaves the dialog as it was. A solve's estimate is not
    // cancelled, so its rectangle and the seam choice still arrive, and the
    // refusal stays in the status line when they do.
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(staging.path(), uncropped, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    ok &= expect(waitUntil([&]() { return held->is(&HeldEstimate::started); }), "The estimate runs before the answer");
    ok &= change_solve(staging);
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    ok &= expect(
        dialog.result() != QDialog::Accepted && dialog.isVisible() && status->text() == solve_refusal &&
            !blend->isEnabled(),
        "A calibration that changed is refused while the estimate runs");
    held->release();
    mode->setCurrentIndex(mode->findData("auto"));
    ok &= expect(
        waitUntil([&]() { return blend->isEnabled(); }) && !held->is(&HeldEstimate::cancelled) &&
            dialog.findChild<QLabel*>("projectionCropCoverage")->text().contains("75.0%") &&
            status->text() == solve_refusal,
        "A refused answer does not cancel the estimate, and what the estimate writes does not replace the refusal");
    dialog.close();
    ok &= expect(held->finish(), "The estimate of the refused dialog has ended");
  }
  {
    // The refusal also stays while the renderer goes on printing its stages.
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    held->release();
    ok &= write(
        bin.filePath("nona"),
        "#!/bin/sh\nprintf 'remapping stage one\\n'\nsleep 0.4\nprintf 'remapping stage two\\n'\nsleep 0.4\ncp \"" +
            bin.filePath("fixture.png").toUtf8() + "\" full.png\n",
        true);
    ProjectionCropDialog dialog(staging.path(), uncropped, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    ok &= expect(
        waitUntil([&]() { return status->text().contains("remapping stage one"); }),
        "The renderer's first stage reaches the status line");
    ok &= change_solve(staging);
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    ok &= expect(
        dialog.result() != QDialog::Accepted && dialog.isVisible() && status->text() == solve_refusal &&
            canvas->imageRect().isEmpty(),
        "A calibration that changed is refused while the renderer runs");
    ok &= expect(
        waitUntil([&]() {
          return !canvas->imageRect().isEmpty() &&
              dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled();
        }) &&
            status->text() == solve_refusal,
        "The render and the estimate finish, and neither their stages nor their end replace the refusal");
    dialog.close();
    ok &= expect(held->finish(), "The estimate that followed the render has ended");
    ok &= write(bin.filePath("nona"), nona_script, true);
  }
  // A render the test ends when it chooses: it prints its stage and waits for a file.
  const QString render_gate = bin.filePath("render-gate");
  const QByteArray gated_nona_script = "#!/bin/sh\nprintf 'remapping crop preview\\n'\nwhile [ ! -e \"" +
      render_gate.toUtf8() + "\" ]; do sleep 0.02; done\ncp \"" + bin.filePath("fixture.png").toUtf8() +
      "\" full.png\n";
  // Give a trim field the keyboard focus, select its number and delete it, as
  // an operator does who is about to type another. A field has the focus only
  // in the active window. The offscreen platform this test runs on makes a
  // dialog active when it is shown; an X display needs a window manager for it.
  const char* const active_window =
      "The dialog is the active window, which a trim field needs to have the keyboard focus";
  const auto empty_field = [](QDoubleSpinBox* field) {
    field->setFocus();
    field->selectAll();
    QTest::keyClick(field, Qt::Key_Delete);
    return field->hasFocus() && field->text() == " %";
  };
  // Drag the top or the bottom edge of the crop rectangle on the preview, at
  // mid width, from one height of the picture to another. Heights are
  // fractions of the full canvas.
  const auto drag_edge = [](ProjectionCropCanvas* canvas, double from, double to) {
    const QRectF shown = canvas->imageRect();
    const auto at = [&shown](double height) {
      return QPointF(shown.center().x(), shown.top() + shown.height() * height).toPoint();
    };
    QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, at(from));
    QTest::mouseMove(canvas, at(to));
    QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, at(to));
  };
  {
    // The trim field the operator is typing in is theirs, as the focused input
    // is in the browser's editor. The dialog's own work ends by rewriting the
    // controls, and that used to write every trim back: a field emptied to
    // retype it had its old number again with the cursor in front of it, and
    // the digits typed next were dropped, because they made a number past the
    // field's maximum.
    auto typed = uncropped;
    typed.crop = {0.05, 0.95, 0.20, 0.90};
    QTemporaryDir staging;
    QFile::remove(render_gate);
    ok &= stage(staging) && write(bin.filePath("nona"), gated_nona_script, true);
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(staging.path(), typed, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
    const auto rendering = [&]() { return status->text().contains("remapping crop preview"); };
    ok &= expect(QTest::qWaitForWindowActive(&dialog), active_window);
    ok &= expect(
        waitUntil(rendering) && empty_field(top) && dialog.framing().crop[2] == 0.20,
        "The Top trim is emptied to type another while the first render runs, and the crop keeps its 20 %");
    ok &= write(render_gate, "go");
    ok &=
        expect(waitUntil([&]() { return held->is(&HeldEstimate::started); }), "The render ends and the estimate runs");
    held->release();
    ok &= expect(
        waitUntil([&]() { return blend->isEnabled(); }) && top->hasFocus() && top->text() == " %",
        "The end of the render and of the estimate leaves an emptied trim field empty");
    QTest::keyClicks(top, "35");
    ok &= expect(
        top->value() == 35 && top->text() == "35 %" && dialog.framing().crop[2] == 0.35,
        "The number typed into the emptied field next is taken");
    // Nor is the field given its four decimals after the first digit typed,
    // which made a fraction typed over a selected trim lose what followed its
    // point.
    const QString fraction = "12" + top->locale().decimalPoint() + "5";
    top->selectAll();
    QTest::keyClicks(top, fraction);
    ok &= expect(
        top->value() == 12.5 && top->text() == fraction + " %" && dialog.framing().crop[2] == 0.125,
        "A fraction typed over a selected trim is taken as it is typed");
    QFile::remove(render_gate);
    blend->setChecked(true);
    ok &= expect(waitUntil(rendering) && empty_field(top), "The field is emptied again while a blended rerender runs");
    ok &= write(render_gate, "go");
    ok &= expect(
        waitUntil([&]() { return blend->isEnabled(); }) && top->hasFocus() && top->text() == " %",
        "The end of a rerender leaves the emptied field empty as well");
    QTest::keyClicks(top, "8");
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    ok &= expect(
        dialog.result() == QDialog::Accepted && dialog.framing().crop == std::array<double, 4>{0.05, 0.95, 0.08, 0.90},
        "Use crop returns the trim typed last");
    ok &= expect(held->finish(), "The estimate of the typed dialog has ended");
    ok &= write(bin.filePath("nona"), nona_script, true);
    QFile::remove(render_gate);
  }
  {
    // A focused field still takes a value that changes under it. Two values
    // do. The estimate's rectangle replaces a Manual rectangle taken from Auto
    // that has not been edited: the line under the trims says it will, and a
    // field emptied and not yet retyped is not an edit. And a drag on the
    // preview moves an edge: the preview does not take the keyboard focus, so
    // the field typed in last still has it, and its number has to follow the
    // rectangle being dragged.
    auto automatic = uncropped;
    automatic.auto_crop = true;
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(staging.path(), automatic, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* left = dialog.findChild<QDoubleSpinBox*>("projectionCropLeft");
    auto* right = dialog.findChild<QDoubleSpinBox*>("projectionCropRight");
    auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
    auto* bottom = dialog.findChild<QDoubleSpinBox*>("projectionCropBottom");
    auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
    auto* coverage = dialog.findChild<QLabel*>("projectionCropCoverage");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    const auto shows = [](QDoubleSpinBox* field, double trim) {
      return field->text() == field->textFromValue(trim) + " %";
    };
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(QTest::qWaitForWindowActive(&dialog), active_window);
    ok &= expect(
        waitUntil([&]() { return held->is(&HeldEstimate::started); }) &&
            coverage->text().contains("Auto crop will replace this rectangle") && empty_field(top),
        "The Top trim of a rectangle the estimate is about to replace is emptied while the estimate runs");
    held->release();
    ok &= expect(
        waitUntil([&]() { return blend->isEnabled(); }) && top->hasFocus() && shows(top, 5) && shows(left, 12.5) &&
            shows(right, 12.5) && shows(bottom, 20) &&
            dialog.framing().crop == std::array<double, 4>{0.125, 0.875, 0.05, 0.8},
        "The estimate's rectangle is written into all four trims, the focused and emptied one included");
    // A mode change that disables the field does not leave it emptied either,
    // also when its value stays the same: the field gives up the focus, and a
    // field without it shows its value.
    ok &= expect(empty_field(top), "The Top trim is emptied again, with Auto's rectangle in Manual");
    mode->setCurrentIndex(mode->findData("auto"));
    ok &= expect(
        !top->isEnabled() && !top->hasFocus() && shows(top, 5),
        "A field that a mode change disables shows its value again");
    mode->setCurrentIndex(mode->findData("manual"));
    // The bottom edge is dragged on the preview, from 80 % of the height to
    // 70 %, with the Top field focused and emptied once more. Top's own value
    // does not change, so the field stays as it was left. Its maximum does
    // change, and follows the edge.
    const auto drag = [&](double from, double to) { drag_edge(canvas, from, to); };
    ok &= expect(empty_field(top), "The Top trim is emptied before a drag on the preview");
    drag(0.8, 0.7);
    const double dragged_bottom = dialog.framing().crop[3];
    ok &= expect(
        top->hasFocus() && top->text() == " %" && dialog.framing().crop[2] == 0.05 &&
            std::abs(dragged_bottom - 0.7) < 0.01 && std::abs(bottom->value() - (1 - dragged_bottom) * 100) < 0.0001 &&
            std::abs(top->maximum() - (dragged_bottom * 100 - 0.01)) < 0.0001,
        "A drag of the bottom edge moves the Bottom trim and Top's maximum, and leaves the emptied Top field alone");
    // Then the top edge, from 5 % to 30 %: that is Top's own value.
    drag(0.05, 0.3);
    ok &= expect(
        top->hasFocus() && std::abs(dialog.framing().crop[2] - 0.3) < 0.01 &&
            std::abs(top->value() - dialog.framing().crop[2] * 100) < 0.0001 && shows(top, top->value()),
        "A drag of the top edge is written into the Top field, which still has the keyboard focus");
    // The bottom edge again, up past the top edge, where it stops one minimum
    // span short. Top's maximum comes down to Top's own value there, and a
    // maximum the value still fits under leaves the emptied field alone.
    ok &= expect(empty_field(top), "The Top trim is emptied before the bottom edge is dragged up to it");
    drag(0.7, 0);
    ok &= expect(
        top->hasFocus() && top->text() == " %" && dialog.framing().crop[3] - dialog.framing().crop[2] < 0.001 &&
            std::abs(top->maximum() - top->value()) < 0.0001,
        "A maximum that comes down to the value of the emptied field leaves it alone as well");
    dialog.close();
    ok &= expect(held->finish(), "The estimate of the dragged dialog has ended");
  }
  for (bool edit : {false, true}) {
    // Return in a trim field makes the field report its value again, also
    // when the value is what it was, and the key then goes on to the dialog,
    // which presses Use crop where it is available. Only a trim that changes
    // is an edit. While Use crop waits for the estimate to replace a Manual
    // rectangle taken from Auto, Return in a field whose number was not
    // changed, emptied or not, does not end that wait, and so does not answer
    // with the rectangle the estimate was about to replace.
    auto automatic = uncropped;
    automatic.auto_crop = true;
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    ProjectionCropDialog dialog(staging.path(), automatic, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
    auto* accept = dialog.findChild<QPushButton*>("acceptProjectionCropButton");
    auto* coverage = dialog.findChild<QLabel*>("projectionCropCoverage");
    const auto waiting = [&]() {
      return !accept->isEnabled() && coverage->text().contains("Use crop waits for it") && dialog.isVisible() &&
          dialog.result() != QDialog::Accepted && dialog.framing().crop == uncropped.crop;
    };
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(QTest::qWaitForWindowActive(&dialog), active_window);
    ok &= expect(
        waitUntil([&]() { return held->is(&HeldEstimate::started); }) && waiting(),
        "Use crop waits for the estimate to replace the untouched rectangle taken from Auto");
    top->setFocus();
    QTest::keyClick(top, Qt::Key_Return);
    ok &= expect(
        top->hasFocus() && waiting(),
        "Return in a trim field whose number was not changed is not an edit: Use crop still waits, and the prompt "
        "is not answered");
    // Return selected the number, so the digit replaces it: the 0 the trim already is.
    QTest::keyClicks(top, "0");
    QTest::keyClick(top, Qt::Key_Return);
    ok &= expect(
        top->hasFocus() && waiting(), "Nor is Return after the number was typed again as the trim it already is");
    ok &= expect(empty_field(top), "The Top trim of the untouched rectangle is emptied");
    QTest::keyClick(top, Qt::Key_Return);
    ok &= expect(
        top->hasFocus() && waiting() && top->text() == top->textFromValue(0) + " %",
        "Return in an emptied field is not an edit either, and the field shows its trim again");
    const std::array<double, 4> answer =
        edit ? std::array<double, 4>{0, 1, 0.03, 1} : std::array<double, 4>{0.125, 0.875, 0.05, 0.8};
    if (edit) {
      // Return selected the number, so the digit replaces it.
      QTest::keyClicks(top, "3");
      ok &= expect(
          accept->isEnabled() && !coverage->text().contains("Use crop waits for it") && dialog.isVisible() &&
              dialog.framing().crop == answer,
          "A digit that changes the trim is an edit, and ends the wait");
    } else {
      held->release();
      ok &= expect(
          waitUntil([&]() { return accept->isEnabled(); }) && dialog.isVisible() && dialog.framing().crop == answer,
          "The estimate still replaces the rectangle: Return did not make it the operator's own");
    }
    QTest::keyClick(top, Qt::Key_Return);
    ok &= expect(
        dialog.result() == QDialog::Accepted && !dialog.framing().auto_crop && dialog.framing().crop == answer,
        "Return in a trim field answers where Use crop is available");
    ok &= expect(
        held->finish() && held->is(&HeldEstimate::cancelled) == edit,
        "The answer cancels the estimate only where it is still running");
  }
  {
    // Undo in a trim field is the line edit's own, and what it brings back is
    // not held to the field's range. Top is 60 %, 5 is typed over it, and the
    // bottom edge is dragged up to 30 % of the height, which brings Top's
    // maximum down to 29.99. Undo then puts the 60 back into the field. The
    // field refuses it: its value, and the trim, stay 5 %. A field that shows
    // a number it refuses does not show its trim, so the next redraw writes
    // the trim into it, although it has the keyboard focus and its value did
    // not change.
    auto typed = uncropped;
    typed.crop = {0, 1, 0.60, 0.90};
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    held->release();
    ProjectionCropDialog dialog(staging.path(), typed, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
    auto* bottom = dialog.findChild<QDoubleSpinBox*>("projectionCropBottom");
    auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    const auto shows = [](QDoubleSpinBox* field, double trim) {
      return field->text() == field->textFromValue(trim) + " %";
    };
    const auto refuses_its_text = [](QDoubleSpinBox* field) {
      QString text = field->text();
      int cursor = 0;
      return field->validate(text, cursor) == QValidator::Invalid;
    };
    ok &= expect(QTest::qWaitForWindowActive(&dialog), active_window);
    ok &= expect(
        waitUntil([&]() { return dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled(); }),
        "The preview of the dialog to undo in is drawn, and its estimate has ended");
    top->setFocus();
    top->selectAll();
    QTest::keyClicks(top, "5");
    drag_edge(canvas, 0.9, 0.3);
    ok &= expect(
        top->hasFocus() && top->text() == "5 %" && dialog.framing().crop[2] == 0.05 &&
            std::abs(dialog.framing().crop[3] - 0.3) < 0.01 && std::abs(top->maximum() - 29.99) < 1,
        "5 is typed over a Top trim of 60 %, and the bottom edge is dragged up past where the top edge was");
    QTest::keyClick(top, Qt::Key_Z, Qt::ControlModifier);
    ok &= expect(
        top->hasFocus() && shows(top, 60) && refuses_its_text(top) && top->value() == 5 &&
            dialog.framing().crop[2] == 0.05,
        "Undo brings back the 60 that is above the field's maximum by now: the field shows it and refuses it, and "
        "the trim stays 5 %");
    drag_edge(canvas, 0.3, 0.4);
    ok &= expect(
        top->hasFocus() && shows(top, 5) && !refuses_its_text(top) && dialog.framing().crop[2] == 0.05 &&
            std::abs(dialog.framing().crop[3] - 0.4) < 0.01,
        "The next redraw writes the trim into a focused field that shows a number it refuses");
    // The 60 that undo brought back was selected, and the trim written over
    // it is: the digit typed next replaces it. Left as the field writes a
    // value, the selection keeps its seven characters, reaches into the
    // suffix of the shorter number, and the field refuses the digit.
    QTest::keyClicks(top, "7");
    ok &= expect(
        top->text() == "7 %" && top->value() == 7 && dialog.framing().crop[2] == 0.07,
        "The trim written over the refused number is selected, and the digit typed next replaces it");
    // Any redraw writes that trim, not only one that changes the rectangle.
    // To leave a refused 60 in the field again, the bottom edge goes back to
    // 90 % of the height first; then 60 is typed and 5 over it, the edge comes
    // up to 30 %, and undo brings the 60 back. A blended rerender then starts,
    // with the rectangle as it is.
    const auto refuse_60 = [&]() {
      top->selectAll();
      QTest::keyClicks(top, "60");
      top->selectAll();
      QTest::keyClicks(top, "5");
      drag_edge(canvas, 0.9, 0.3);
      QTest::keyClick(top, Qt::Key_Z, Qt::ControlModifier);
      return top->hasFocus() && top->text() == "60 %" && refuses_its_text(top) && top->value() == 5 &&
          dialog.framing().crop[2] == 0.05 && std::abs(dialog.framing().crop[3] - 0.3) < 0.01;
    };
    drag_edge(canvas, 0.4, 0.9);
    ok &= expect(refuse_60(), "Undo leaves a 60 the field refuses in it again, over a trim of 5 %");
    blend->setChecked(true);
    ok &= expect(
        !blend->isEnabled() && top->hasFocus() && shows(top, 5) && dialog.framing().crop[2] == 0.05,
        "A render that starts writes the trim over the refused number too, with the rectangle unchanged");
    ok &= expect(waitUntil([&]() { return blend->isEnabled(); }), "The blended rerender ends");
    // The number can fit again by the time of the redraw, when the redraw is
    // the opposite edge moving back far enough in one move. The field's
    // validator accepts the number then, but the field never took it: its
    // value is still the trim, and it would take the number at Return or when
    // the focus leaves it, as a trim the preview never showed. The trim is
    // written over that number as well.
    drag_edge(canvas, 0.3, 0.9);
    ok &= expect(refuse_60(), "Undo leaves a refused 60 in the field once more");
    drag_edge(canvas, 0.3, 0.9);
    ok &= expect(
        top->hasFocus() && shows(top, 5) && top->value() == 5 && dialog.framing().crop[2] == 0.05 &&
            std::abs(dialog.framing().crop[3] - 0.9) < 0.01 && std::abs(top->maximum() - 89.99) < 1,
        "The trim is written over a refused number that fits again because the opposite edge moved back");
    bottom->setFocus();
    ok &= expect(
        bottom->hasFocus() && shows(top, 5) && top->value() == 5 && dialog.framing().crop[2] == 0.05,
        "The focus leaving the field afterwards leaves the trim what it was");
    top->setFocus();
    // An emptied field shows no number, and stays as it was left. That holds
    // where the field's validator refuses an empty field as well: with Top at
    // 0 % and the bottom edge dragged up to the top of the picture, where it
    // stops one minimum span short, the only value left to the Top field is 0.
    top->selectAll();
    QTest::keyClicks(top, "0");
    ok &= expect(empty_field(top), "The Top trim, 0 % now, is emptied before the bottom edge is dragged up to it");
    drag_edge(canvas, 0.9, -0.2);
    ok &= expect(
        top->hasFocus() && top->text() == " %" && refuses_its_text(top) && top->maximum() == 0 &&
            dialog.framing().crop[2] == 0 && dialog.framing().crop[3] < 0.001,
        "A field emptied to retype it stays empty when the opposite edge leaves it a single value");
    dialog.close();
    ok &= expect(held->finish(), "The estimate of the dialog undone in has ended");
  }
  {
    // Redo brings a number back as undo does. Top is 5 %, 60 is typed over it
    // and undone, the bottom edge is dragged up to 30 % of the height, and
    // redo puts the 60 into the field, which refuses it. The bottom edge then
    // goes back to 90 % in one move, where the 60 would fit again, and Return
    // follows: the field shows its trim by then, and the prompt is answered
    // with the rectangle the preview showed, not with a Top trim of 60 %.
    auto typed = uncropped;
    typed.crop = {0, 1, 0.05, 0.90};
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    held->release();
    ProjectionCropDialog dialog(staging.path(), typed, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    const auto shows = [](QDoubleSpinBox* field, double trim) {
      return field->text() == field->textFromValue(trim) + " %";
    };
    ok &= expect(QTest::qWaitForWindowActive(&dialog), active_window);
    ok &= expect(
        waitUntil([&]() { return dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled(); }),
        "The preview of the dialog to redo in is drawn, and its estimate has ended");
    top->setFocus();
    top->selectAll();
    QTest::keyClicks(top, "60");
    QTest::keyClick(top, Qt::Key_Z, Qt::ControlModifier);
    drag_edge(canvas, 0.9, 0.3);
    ok &= expect(
        top->hasFocus() && shows(top, 5) && dialog.framing().crop[2] == 0.05 &&
            std::abs(dialog.framing().crop[3] - 0.3) < 0.01,
        "60 is typed over a Top trim of 5 % and undone, and the bottom edge is dragged up past where 60 % is");
    QTest::keyClick(top, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QString redone = top->text();
    int cursor = 0;
    ok &= expect(
        top->hasFocus() && redone == "60 %" && top->validate(redone, cursor) == QValidator::Invalid &&
            top->value() == 5 && dialog.framing().crop[2] == 0.05,
        "Redo brings back the 60 that is above the field's maximum by now: the field shows it and refuses it, and "
        "the trim stays 5 %");
    drag_edge(canvas, 0.3, 0.9);
    ok &= expect(
        top->hasFocus() && shows(top, 5) && top->value() == 5 && dialog.framing().crop[2] == 0.05 &&
            std::abs(dialog.framing().crop[3] - 0.9) < 0.01,
        "The trim is written over the number redo brought back as well, when the opposite edge lets it fit again");
    QTest::keyClick(top, Qt::Key_Return);
    ok &= expect(
        dialog.result() == QDialog::Accepted && dialog.framing().crop[2] == 0.05 &&
            std::abs(dialog.framing().crop[3] - 0.9) < 0.01,
        "Return then answers with the trim the preview showed, not with the number the field had refused");
    ok &= expect(held->finish(), "The estimate of the dialog redone in has ended");
  }
  for (bool leftwards : {false, true}) {
    // Redo has a fault of its own in Qt's line edit. A character typed over a
    // one-character selection that starts at the cursor comes back from redo
    // with a selection that starts before the text. The next key then removes
    // the wrong characters, and where the field refuses what is left, the line
    // edit puts a text back that the field is never told about. Select all
    // makes such a selection of a one-digit trim. Top is 5 %: select all, 2,
    // select all, 01, undo, redo and 8 left 0012 without its suffix in the
    // field over a trim of 1 % with Qt 6.10.2, and Return answered with 12 %.
    // One digit selected leftwards is such a selection too: Home, Right,
    // Shift+Left, 3, undo, redo, and the 8 typed next was dropped. The dialog
    // drops the selection redo leaves, so the 8 is typed at the cursor as
    // after any other redo, and the field, the rectangle on the preview and
    // the answer agree.
    auto typed = uncropped;
    typed.crop = {0, 1, 0.05, 0.90};
    QTemporaryDir staging;
    ok &= stage(staging);
    const auto held = HeldEstimate::install();
    held->release();
    ProjectionCropDialog dialog(staging.path(), typed, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
    dialog.show();
    auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
    auto* edit = top->findChild<QLineEdit*>();
    auto* canvas = static_cast<ProjectionCropCanvas*>(dialog.findChild<QWidget*>("projectionCropCanvas"));
    // The field shows this text, and its number is the field's value and the
    // top of the rectangle, in the dialog and on the preview.
    const auto agree = [&](const QString& text, double trim) {
      return top->hasFocus() && top->text() == text + " %" && top->value() == trim &&
          dialog.framing().crop[2] == trim / 100 && canvas->crop()[2] == trim / 100;
    };
    bool redone = expect(QTest::qWaitForWindowActive(&dialog), active_window);
    redone &= expect(
        waitUntil([&]() { return dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->isEnabled(); }) &&
            dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled(),
        "The preview of the dialog to redo a typed digit in is drawn, its estimate has ended and Use crop is enabled");
    top->setFocus();
    if (leftwards) {
      QTest::keyClick(top, Qt::Key_Home);
      QTest::keyClick(top, Qt::Key_Right);
      QTest::keyClick(top, Qt::Key_Left, Qt::ShiftModifier);
      QTest::keyClicks(top, "3");
    } else {
      QTest::keyClick(top, Qt::Key_A, Qt::ControlModifier);
      QTest::keyClicks(top, "2");
      QTest::keyClick(top, Qt::Key_A, Qt::ControlModifier);
      QTest::keyClicks(top, "01");
    }
    const QString before = leftwards ? top->textFromValue(5) : "2";
    const QString typed_over = leftwards ? top->textFromValue(3) : "01";
    const double trim = leftwards ? 3 : 1;
    redone &= expect(
        agree(typed_over, trim) && !edit->hasSelectedText(),
        leftwards ? "3 is typed over the first digit of a Top trim of 5 %, selected leftwards"
                  : "2 is typed over a Top trim of 5 %, and 01 over the 2, each after select all");
    QTest::keyClick(top, Qt::Key_Z, Qt::ControlModifier);
    redone &= expect(
        agree(before, leftwards ? 5 : 2) && edit->selectedText() == before.left(1) && edit->cursorPosition() == 0,
        "Undo brings back the one digit that was typed over, selected, with the cursor in front of it");
    QTest::keyClick(top, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    redone &= expect(
        agree(typed_over, trim) && !edit->hasSelectedText() && edit->cursorPosition() == (leftwards ? 1 : 2),
        "Redo brings back what was typed, with the cursor behind it and nothing selected");
    QTest::keyClicks(top, "8");
    const QString with_8 = leftwards ? top->textFromValue(38) : "018";
    const double answer = leftwards ? 38 : 18;
    redone &= expect(
        agree(with_8, answer) && !edit->hasSelectedText(),
        "The digit typed after the redo goes in at the cursor, and the field, its value and the rectangle agree");
    const QString shown_before_return = top->text();
    QTest::keyClick(top, Qt::Key_Return);
    redone &= expect(
        dialog.result() == QDialog::Accepted && top->value() == answer && dialog.framing().crop[2] == answer / 100 &&
            canvas->crop()[2] == answer / 100,
        "Return answers with the trim the field and the preview showed");
    if (!redone)
      std::cerr << "  with one digit selected " << (leftwards ? "leftwards" : "by select all") << ": the field showed '"
                << shown_before_return.toStdString() << "' before Return, and the answer's top is "
                << dialog.framing().crop[2] << '\n';
    ok &= redone;
    ok &= expect(held->finish(), "The estimate of the dialog a typed digit was redone in has ended");
  }
  {
    // None of this touches a number that is being typed. While one is typed,
    // every text the field accepts is its value already, so the field does
    // not show a number it does not hold; a sign or a decimal point alone is
    // no number yet. Each of these texts is typed into the emptied Top field
    // of a 20 % trim while the first render runs, and is as it was typed, the
    // cursor included, when the render has ended, when the estimate has, and
    // when a blended rerender has started and has ended.
    struct Typed {
      QString text;
      double trim;
    };
    const QString point = QLocale().decimalPoint();
    for (const Typed& entry :
         {Typed{"", 20},
          Typed{point, 20},
          Typed{"-", 20},
          Typed{"+", 20},
          Typed{"1", 1},
          Typed{"12" + point, 12},
          Typed{"0", 0},
          Typed{"7" + point + "5", 7.5}}) {
      auto typed = uncropped;
      typed.crop = {0.05, 0.95, 0.20, 0.90};
      QTemporaryDir staging;
      QFile::remove(render_gate);
      ok &= stage(staging) && write(bin.filePath("nona"), gated_nona_script, true);
      const auto held = HeldEstimate::install();
      ProjectionCropDialog dialog(staging.path(), typed, "general-panini", {100, 0, 0}, camera, {}, nullptr, true);
      dialog.show();
      auto* top = dialog.findChild<QDoubleSpinBox*>("projectionCropTop");
      auto* edit = top->findChild<QLineEdit*>();
      auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
      auto* blend = dialog.findChild<QCheckBox*>("projectionCropBlendPreview");
      const auto as_typed = [&]() {
        return top->hasFocus() && top->text() == entry.text + " %" && edit->cursorPosition() == entry.text.size() &&
            !edit->hasSelectedText() && top->value() == entry.trim && dialog.framing().crop[2] == entry.trim / 100;
      };
      bool kept = expect(QTest::qWaitForWindowActive(&dialog), active_window);
      kept &= expect(
          waitUntil([&]() { return status->text().contains("remapping crop preview"); }) && empty_field(top),
          "The Top trim is emptied while the first render runs, to type into it");
      QTest::keyClicks(top, entry.text);
      kept &= expect(as_typed(), "What is typed stands in the field, and where it is a number it is the trim");
      kept &= write(render_gate, "go");
      kept &= expect(
          waitUntil([&]() { return held->is(&HeldEstimate::started); }) && as_typed(),
          "The end of the render leaves what was typed as it was typed, the cursor included");
      held->release();
      kept &= expect(
          waitUntil([&]() { return blend->isEnabled(); }) && as_typed(),
          "The end of the estimate leaves what was typed as it was typed, the cursor included");
      blend->setChecked(true);
      kept &= expect(!blend->isEnabled() && as_typed(), "So does a blended rerender that starts");
      kept &= expect(waitUntil([&]() { return blend->isEnabled(); }) && as_typed(), "And the end of that rerender");
      if (!kept)
        std::cerr << "  typed into the Top field: '" << entry.text.toStdString() << "'\n";
      ok &= kept;
      dialog.close();
      ok &= expect(held->finish(), "The estimate of the dialog typed in has ended");
      ok &= write(bin.filePath("nona"), nona_script, true);
      QFile::remove(render_gate);
    }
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
        waitUntil([&]() { return coverage->text().contains("70.0%"); }),
        "Auto preview must include the saved painted mask and proportional margins");
    if (dialog.sourceRevision().isEmpty())
      std::cerr << dialog.findChild<QLabel*>("projectionCropStatus")->text().toStdString() << '\n';
    auto* mode = dialog.findChild<QComboBox*>("projectionCropMode");
    auto* keep = dialog.findChild<QCheckBox*>("projectionCropKeepWidth");
    mode->setCurrentIndex(mode->findData("manual"));
    ok &= expect(
        dialog.framing().crop == std::array<double, 4>{0.15, 0.85, 0.20, 0.55} && !keep->isChecked(),
        "Manual can start from the Auto rectangle with Keep full width unchecked");
    write(game.filePath("_hockeymon/config.yaml"), "changed: true\n");
    dialog.findChild<QPushButton*>("acceptProjectionCropButton")->click();
    ok &= expect(dialog.result() != QDialog::Accepted, "a stale calibration preview cannot be applied");
    ok &= expect(
        timing.value(timing.size() - 1).startsWith("HSTREAM_TIMING scope=dialog step=crop-accept ms="),
        "The check at Use crop is reported, also when it refuses");
    // The refusal holds against what was running when it was given, not
    // against a rerender the operator asks for afterwards.
    auto* status = dialog.findChild<QLabel*>("projectionCropStatus");
    ok &=
        expect(status->text().startsWith("Calibration or game settings changed"), "The refusal is in the status line");
    ok &= write(bin.filePath("nona"), "#!/bin/sh\nprintf 'rerender failed' >&2\nexit 1\n", true);
    dialog.findChild<QCheckBox*>("projectionCropBlendPreview")->setChecked(true);
    ok &= expect(
        waitUntil([&]() { return status->text().contains("Keeping the previous preview"); }),
        "A rerender asked for after a refused answer reports its failure in the status line");
    ok &= write(bin.filePath("nona"), nona_script, true);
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
    ok &= expect(
        dialog.findChild<QPushButton*>("acceptProjectionCropButton")->isEnabled(),
        "A saved editor's Use crop is available again when its first render has failed");
    dialog.close();
  }
  if (old_nona_args.isNull())
    qunsetenv("CROP_NONA_ARGS");
  else
    qputenv("CROP_NONA_ARGS", old_nona_args);
  qputenv("PATH", path);
  return ok ? 0 : 1;
}
