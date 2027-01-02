#include "src/apps/hstream-ui/StitchingExperimentDialog.h"
#include "src/apps/hstream-cli/AmdPipelineOptions.h"
#include "src/apps/hstream-ui/ActionIcons.h"
#include "src/apps/hstream-ui/CalibrationFrameView.h"
#include "src/apps/hstream-ui/MatchEditorDialog.h"
#include "src/apps/hstream-ui/StitchingExperimentStore.h"
#include "src/apps/hstream-ui/StitchingWorkflow.h"

#include "hstream/src/libs/common/BaselineConfig.h"
#include "hstream/src/libs/common/GameOperationOwner.h"
#include "hstream/src/libs/stitching/CalibrationMatchImages.h"
#include "hstream/src/libs/stitching/CalibrationMatches.h"
#include "hstream/src/libs/stitching/CanvasConstraintCheck.h"
#include "hstream/src/libs/stitching/ConfigureStitchingCore.h"
#include "hstream/src/libs/stitching/GameConfig.h"
#include "hstream/src/libs/stitching/PlayerFrameInputStore.h"
#include "hstream/src/libs/stitching/PlayerFrameSelection.h"
#include "hstream/src/libs/stitching/StitchingCalibrationControls.h"

#include <opencv2/imgcodecs.hpp>

#include <QtCore/QCryptographicHash>
#include <QtCore/QDebug>
#include <QtCore/QDir>
#include <QtCore/QDirIterator>
#include <QtCore/QElapsedTimer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QPointer>
#include <QtCore/QProcess>
#include <QtCore/QRegularExpression>
#include <QtCore/QSaveFile>
#include <QtCore/QTemporaryDir>
#include <QtCore/QThread>
#include <QtCore/QTimer>
#include <QtCore/QUuid>
#include <QtGui/QKeyEvent>
#include <QtGui/QMouseEvent>
#include <QtGui/QPixmap>
#include <QtGui/QScreen>
#include <QtGui/QTextCursor>
#include <QtGui/QWheelEvent>
#include <QtGui/QWindow>
#include <QtWidgets/QApplication>
#include <QtWidgets/QCheckBox>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QLabel>
#include <QtWidgets/QLineEdit>
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QPlainTextEdit>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QScrollBar>
#include <QtWidgets/QSizeGrip>
#include <QtWidgets/QSpinBox>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QTimeEdit>
#include <QtWidgets/QToolButton>

#if QT_CONFIG(xcb)
#include <QtGui/qguiapplication_platform.h>
#include <xcb/xcb.h>
#endif

#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

#include <tiffio.h>

#ifdef Q_OS_LINUX
#include <poll.h>
#include <sys/prctl.h>
#include <unistd.h>
#endif

namespace {

template <typename T>
T* widget(StitchingExperimentDialog& dialog, const char* name) {
  auto* result = dialog.findChild<T*>(name);
  if (!result)
    throw std::runtime_error(std::string("Missing widget: ") + name);
  return result;
}

void require(bool condition, const char* message) {
  if (!condition)
    throw std::runtime_error(message);
}

class AdmissionOwnershipObserver : public QObject {
 public:
  explicit AdmissionOwnershipObserver(std::function<bool()> owned) : owned_(std::move(owned)) {}

  bool admitted_before_release{false};

 protected:
  bool eventFilter(QObject* object, QEvent* event) override {
    if (event->type() == QEvent::EnabledChange) {
      const auto* control = qobject_cast<QWidget*>(object);
      if (control && control->isEnabled() && owned_())
        admitted_before_release = true;
    }
    return false;
  }

 private:
  std::function<bool()> owned_;
};

bool wait_until(const std::function<bool()>& ready, int timeout_ms) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeout_ms) {
    QCoreApplication::processEvents();
    if (ready())
      return true;
    QThread::msleep(10);
  }
  return false;
}

void add_options(StitchingExperimentDialog& dialog, int timeout_ms = 30000) {
  if (!widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")->isEnabled()) {
    std::cerr << widget<QLabel>(dialog, "stitchExperimentStatus")->text().toStdString() << '\n'
              << widget<QComboBox>(dialog, "stitchExperimentControlPointResolution")->toolTip().toStdString() << '\n';
    throw std::runtime_error("Cannot queue options while the editor is disabled");
  }
  widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")->click();
  if (!wait_until([&] { return widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->isEnabled(); }, timeout_ms)) {
    std::cerr << widget<QLabel>(dialog, "stitchExperimentStatus")->text().toStdString() << '\n'
              << widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->toPlainText().toStdString() << '\n';
    throw std::runtime_error("Queued workspace persistence did not finish");
  }
}

void discard_experiments(StitchingExperimentDialog& dialog) {
  QTimer::singleShot(0, &dialog, [&dialog]() {
    if (auto* prompt = dialog.findChild<QMessageBox*>("stitchExperimentDiscardGuard")) {
      if (auto* confirm = prompt->findChild<QPushButton*>("stitchExperimentDiscardConfirm"))
        confirm->click();
      else
        prompt->reject();
    }
  });
  widget<QPushButton>(dialog, "clearStitchExperimentBatchButton")->click();
  require(
      wait_until([&] { return widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->isEnabled(); }, 30000),
      "Explicit experiment discard did not finish");
}

void remove_completed_experiments(StitchingExperimentDialog& dialog, bool confirm, int dependents = 0) {
  bool prompted = false;
  bool safe_default = false;
  bool correct_count = false;
  QTimer::singleShot(0, &dialog, [&]() {
    if (auto* prompt = dialog.findChild<QMessageBox*>("stitchExperimentRemoveGuard")) {
      prompted = true;
      auto* remove = prompt->findChild<QPushButton*>("stitchExperimentRemoveConfirm");
      safe_default = prompt->defaultButton() && prompt->defaultButton() != remove &&
          prompt->escapeButton() == prompt->defaultButton();
      correct_count = dependents == 0 ? prompt->text() == "Remove the selected experiment and its saved results?"
                                      : prompt->text().contains(QString("and %1 dependent experiment").arg(dependents));
      if (confirm && remove)
        remove->click();
      else
        prompt->reject();
    }
  });
  widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton")->click();
  QCoreApplication::processEvents();
  require(prompted && safe_default && correct_count, "Completed deletion must confirm its scope with Cancel default");
}

// A shell fixture truncates before it writes, so a poll can see an empty file.
QByteArray read_if_present(const QString& path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

QByteArray read(const QString& path) {
  QFile file(path);
  require(file.open(QIODevice::ReadOnly), "Cannot read fixture");
  return file.readAll();
}

void write(const QString& path, const QByteArray& contents) {
  QDir().mkpath(QFileInfo(path).absolutePath());
  QFile file(path);
  require(file.open(QIODevice::WriteOnly), "Cannot write fixture");
  require(file.write(contents) == contents.size(), "Incomplete fixture write");
}

void check_preview_layout(StitchingExperimentDialog& dialog) {
  auto* panel = widget<QWidget>(dialog, "stitchExperimentPreviewPanel");
  const std::vector<const char*> names = {
      "stitchExperimentVideo",
      "stitchExperimentPreviewStartLabel",
      "stitchExperimentPreviewStart",
      "stitchExperimentPreviewDurationLabel",
      "stitchExperimentPreviewDuration",
      "stitchExperimentLoop",
      "stitchExperimentBlendModeLabel",
      "stitchExperimentBlendMode",
      "previewStitchExperimentButton",
      "stopStitchExperimentPreviewButton",
      "maximizeStitchExperimentButton"};
  std::vector<QRect> rectangles;
  for (const char* name : names) {
    auto* control = widget<QWidget>(dialog, name);
    const QRect rectangle(control->mapTo(panel, QPoint()), control->size());
    if (!control->isVisible() || !panel->rect().contains(rectangle) ||
        control->width() < control->minimumSizeHint().width() ||
        control->height() < control->minimumSizeHint().height())
      throw std::runtime_error(std::string("Clipped preview control: ") + name);
    for (const QRect& other : rectangles)
      if (rectangle.intersects(other))
        throw std::runtime_error(std::string("Overlapping preview control: ") + name);
    rectangles.push_back(rectangle);
  }
}

void check_idle_preview(StitchingExperimentDialog& dialog) {
  auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
  require(
      wait_until(
          [&] {
            // Read the actual native window on X11: QWidget::grab() would
            // trigger a fresh Qt paint and could hide stale displayed pixels.
            const QImage image =
                (QGuiApplication::platformName() == "xcb" ? video->screen()->grabWindow(video->winId()) : video->grab())
                    .toImage();
            if (image.isNull())
              return false;
            for (int y = 0; y < image.height(); ++y)
              for (int x = 0; x < image.width(); ++x)
                if (image.pixelColor(x, y) != QColor(Qt::black))
                  return false;
            return true;
          },
          1000),
      "Idle preview must repaint every exposed pixel black");
}

void check_external_preview(StitchingExperimentDialog& dialog) {
#if QT_CONFIG(xcb)
  if (QGuiApplication::platformName() != "xcb")
    return;
  auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
  auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
  require(x11 && x11->connection(), "Native preview requires an X11 connection");
  auto* connection = x11->connection();
  const auto target = static_cast<xcb_window_t>(video->winId());
  const auto gc = xcb_generate_id(connection);
  const uint32_t magenta = 0xff00ff;
  xcb_create_gc(connection, gc, target, XCB_GC_FOREGROUND, &magenta);
  const QSize native_size = video->size() * video->devicePixelRatioF();
  const xcb_rectangle_t area{
      0, 0, static_cast<uint16_t>(native_size.width()), static_cast<uint16_t>(native_size.height())};
  xcb_poly_fill_rectangle(connection, target, gc, 1, &area);
  xcb_free_gc(connection, gc);
  xcb_flush(connection);
  // Simulate the external renderer, then deliver Qt invalidation. Qt must not
  // erase the presented frame while the runner owns the target.
  video->repaint();
  QCoreApplication::processEvents();
  require(
      wait_until(
          [&] {
            // A compositor can present the XCB drawing on its next frame.
            const QImage image = video->screen()->grabWindow(video->winId()).toImage();
            return !image.isNull() && image.pixelColor(image.width() / 2, image.height() / 2) == QColor(Qt::magenta);
          },
          1000),
      "Qt must preserve externally presented pixels during playback");
#else
  Q_UNUSED(dialog);
#endif
}

void exercise_layout(StitchingExperimentDialog& dialog) {
  auto* tabs = widget<QTabWidget>(dialog, "stitchExperimentViewTabs");
  auto* preview_panel = widget<QWidget>(dialog, "stitchExperimentPreviewPanel");
  auto* workflow_panel = widget<QWidget>(dialog, "stitchExperimentWorkflowPanel");
  require(
      tabs->count() == 2 && tabs->widget(0) == preview_panel && tabs->widget(1) == workflow_panel &&
          tabs->tabText(0) == "Stitched preview" && tabs->tabText(1) == "Workflow" && tabs->currentIndex() == 0,
      "Experiments must open with distinct Stitched preview and Workflow tabs");
  for (const auto& [index, icon] : {std::pair{0, ActionIcon::Stitching}, std::pair{1, ActionIcon::Network}})
    require(
        !tabs->tabIcon(index).isNull() &&
            tabs->tabIcon(index).pixmap(18, 18).toImage() == action_icon(icon).pixmap(18, 18).toImage(),
        "Experiment tab must retain its shared semantic icon");
  require(
      workflow_panel->isAncestorOf(widget<QComboBox>(dialog, "stitchWorkflowProfile")) &&
          workflow_panel->isAncestorOf(widget<QPushButton>(dialog, "viewStitchExperimentRunnerLogButton")) &&
          workflow_panel->isAncestorOf(widget<QPlainTextEdit>(dialog, "stitchExperimentLog")) &&
          !widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->isVisible(),
      "Workflow controls and raw runner output must belong to the Workflow tab");
  for (const char* name : {"stitchExperimentStatus", "stitchExperimentCacheLocation"})
    require(!tabs->isAncestorOf(widget<QWidget>(dialog, name)), "Shared status must remain outside both tabs");
  require(dialog.windowType() == Qt::Window, "Owned experiments must use a maximizable native window type");
  require(
      dialog.parentWidget() && dialog.windowModality() == Qt::WindowModal,
      "Exercise the main window's owned, window-modal experiment presentation");
  require(
      dialog.windowHandle()->transientParent() == dialog.parentWidget()->windowHandle() &&
          QApplication::activeModalWidget() == &dialog,
      "Maximizable window type must retain Qt's parent and modal relationship");
  require(dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint), "Dialog must offer title-bar maximize");
  auto* grip = dialog.findChild<QSizeGrip*>();
  require(dialog.isSizeGripEnabled() && grip && grip->isVisible(), "Experiments must expose a corner resize grip");
  const QSize original_size = dialog.size();
  for (const QSize size : {QSize(1280, 820), QSize(1024, 720)}) {
    dialog.resize(size);
    QCoreApplication::processEvents();
    require(dialog.size() == size, "Dialog minimum size must fit a 1024x720 desktop");
    check_preview_layout(dialog);
    check_idle_preview(dialog);
  }
  auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
  if (QGuiApplication::platformName() == "xcb") {
    require(
        video->testAttribute(Qt::WA_PaintOnScreen) && video->testAttribute(Qt::WA_NoSystemBackground) &&
            !video->autoFillBackground(),
        "The first native show must already own renderer pixels; first Play must not switch Qt painting modes");
  }
  auto* candidate_panel = widget<QWidget>(dialog, "stitchExperimentCandidatePanel");
  auto* splitter = widget<QSplitter>(dialog, "stitchExperimentSplitter");
  auto* expand = widget<QToolButton>(dialog, "maximizeStitchExperimentButton");
  require(
      expand->text().isEmpty() && expand->accessibleName() == "Maximize preview", "Preview action must use an icon");
  const WId original_target = video->winId();
  const QSize normal_video_size = video->size();
  const QList<int> normal_splitter_sizes = splitter->sizes();
  const QString screenshot_dir = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  if (!screenshot_dir.isEmpty())
    dialog.grab().save(screenshot_dir + "/stitch-layout-normal.png");
  expand->click();
  QCoreApplication::processEvents();
  require(
      !candidate_panel->isVisible() && expand->accessibleName() == "Restore preview", "Expand must focus the preview");
  require(video->width() > normal_video_size.width(), "Focused preview must gain horizontal space");
  require(video->winId() == original_target, "Expanding must not replace the GPU target");
  check_preview_layout(dialog);
  check_idle_preview(dialog);
  if (!screenshot_dir.isEmpty())
    dialog.grab().save(screenshot_dir + "/stitch-layout-expanded.png");
  QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
  QApplication::sendEvent(&dialog, &escape);
  QCoreApplication::processEvents();
  require(dialog.isVisible() && candidate_panel->isVisible(), "Escape must restore layout without closing");
  require(splitter->sizes() == normal_splitter_sizes, "Restore must preserve the candidate/preview split");
  QMouseEvent double_click(
      QEvent::MouseButtonDblClick,
      QPointF(10, 10),
      QPointF(video->mapToGlobal(QPoint(10, 10))),
      Qt::LeftButton,
      Qt::LeftButton,
      Qt::NoModifier);
  QApplication::sendEvent(video, &double_click);
  QCoreApplication::processEvents();
  require(!candidate_panel->isVisible(), "Double-click must expand the preview");
  expand->click();
  QCoreApplication::processEvents();
  require(candidate_panel->isVisible() && video->winId() == original_target, "Button must restore the same target");
  check_idle_preview(dialog);
  // The three lists of the candidate matrix say that they are lists; the browser's fields take these words.
  for (const char* list :
       {"stitchExperimentControlPoints", "stitchExperimentFrameCounts", "stitchExperimentStartFrames"})
    require(
        widget<QLineEdit>(dialog, list)->toolTip().startsWith("Comma-separated "),
        "A list field of the candidate matrix must say that it takes a list");
  auto* control_points = widget<QLineEdit>(dialog, "stitchExperimentControlPoints");
  auto* start_time = widget<QTimeEdit>(dialog, "stitchExperimentPreviewStart");
  auto* duration = widget<QSpinBox>(dialog, "stitchExperimentPreviewDuration");
  const QString original_control_points = control_points->text();
  const QTime original_start_time = start_time->time();
  const int original_duration = duration->value();
  control_points->setText("111,222");
  start_time->setTime(QTime(0, 0, 7, 250));
  duration->setValue(17);
  expand->click();
  tabs->setCurrentIndex(1);
  QCoreApplication::processEvents();
  require(
      candidate_panel->isVisible() && workflow_panel->isVisible() && !preview_panel->isVisible() &&
          widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->isVisible() &&
          expand->accessibleName() == "Maximize preview",
      "Opening Workflow must restore preview focus and show its diagnostics");
  require(
      candidate_panel->isAncestorOf(control_points) &&
          candidate_panel->isAncestorOf(widget<QTableWidget>(dialog, "stitchExperimentCandidates")) &&
          widget<QLabel>(dialog, "stitchExperimentStatus")->isVisible(),
      "Candidate inputs, queue and status must remain available beside Workflow");
  auto* local_log = widget<QPlainTextEdit>(dialog, "stitchExperimentLog");
  require(
      local_log->height() > workflow_panel->height() / 2 &&
          widget<QComboBox>(dialog, "stitchWorkflowProfile")->mapTo(workflow_panel, QPoint()).y() < 30 &&
          widget<QPushButton>(dialog, "viewStitchExperimentRunnerLogButton")->isVisible(),
      "Current runner output must use available Workflow space below its execution controls");
  if (!screenshot_dir.isEmpty())
    require(dialog.grab().save(screenshot_dir + "/stitch-layout-workflow.png"), "Cannot capture Workflow tab");
  tabs->setCurrentIndex(0);
  QCoreApplication::processEvents();
  require(
      candidate_panel->isVisible() && splitter->sizes() == normal_splitter_sizes && video->winId() == original_target &&
          control_points->text() == "111,222" && start_time->time() == QTime(0, 0, 7, 250) && duration->value() == 17,
      "Changing experiment tabs must preserve drafts, split geometry and the native video target");
  require(
      !widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton")->isEnabled(),
      "Changing experiment tabs must not start playback");
  check_preview_layout(dialog);
  control_points->setText(original_control_points);
  start_time->setTime(original_start_time);
  duration->setValue(original_duration);
  const QRect normal_geometry = dialog.geometry();
  auto* maximize = widget<QToolButton>(dialog, "maximizeStitchExperimentWindowButton");
  maximize->click();
  require(wait_until([&] { return dialog.isMaximized(); }, 1000), "Window action must maximize");
  const bool physically_maximized = wait_until(
      [&] {
        const QSize available = dialog.screen()->availableGeometry().size();
        // Xwayland may report the whole monitor as available even when
        // GNOME reserves a dock. Check substantial screen coverage and a
        // real size change, rather than guessing decoration/panel widths.
        return dialog.size() != normal_geometry.size() && dialog.width() >= available.width() * 0.8 &&
            dialog.height() >= available.height() * 0.8;
      },
      2000);
  if (!physically_maximized || qEnvironmentVariableIntValue("HSTREAM_TEST_LAYOUT_ONLY") != 0)
    qWarning() << "Maximize geometry:" << dialog.geometry() << "normal:" << normal_geometry
               << "screen:" << dialog.screen()->geometry() << "available:" << dialog.screen()->availableGeometry()
               << "DPR:" << dialog.devicePixelRatioF() << "flags:" << dialog.windowFlags();
  require(
      physically_maximized,
      "Window manager must actually enlarge the owned modal window, not merely set Qt's maximized flag");
  require(maximize->text() == "Restore window", "Maximize action must follow the window state");
  check_preview_layout(dialog);
  expand->click();
  QCoreApplication::processEvents();
  require(!candidate_panel->isVisible(), "Preview must expand while the window is maximized");
  expand->click();
  maximize->click();
  require(
      wait_until([&] { return !dialog.isMaximized() && dialog.geometry() == normal_geometry; }, 2000),
      "Window restore must recover its original geometry without a manual resize");
  require(
      candidate_panel->isVisible() && video->winId() == original_target,
      "Window restore must preserve layout and native GPU target");
  check_idle_preview(dialog);
  dialog.resize(original_size);
  QCoreApplication::processEvents();
}

void exercise_frame_navigation(const QString& root) {
  const QString path = root + "/navigation.png";
  QImage fixture(1024, 576, QImage::Format_RGB32);
  fixture.fill(Qt::darkCyan);
  require(fixture.save(path), "Cannot save navigation fixture");
  QDialog dialog;
  auto* layout = new QHBoxLayout(&dialog);
  auto* left = new CalibrationFrameView(&dialog);
  auto* right = new CalibrationFrameView(&dialog);
  layout->addWidget(left);
  layout->addWidget(right);
  dialog.resize(800, 400);
  dialog.show();
  left->load(path.toStdString());
  right->load(path.toStdString());
  QCoreApplication::processEvents();
  const QTransform right_transform = right->transform();
  const QPoint fitted_anchor(120, 90);
  for (int delta : {120, -120, -120}) {
    const QPointF before = left->mapToScene(fitted_anchor);
    QWheelEvent wheel(
        fitted_anchor,
        left->viewport()->mapToGlobal(fitted_anchor),
        {},
        QPoint(0, delta),
        Qt::NoButton,
        Qt::NoModifier,
        Qt::NoScrollPhase,
        false);
    QApplication::sendEvent(left->viewport(), &wheel);
    QCoreApplication::processEvents();
    require(
        QLineF(before, left->mapToScene(fitted_anchor)).length() < 4.0,
        "Pointer anchoring must also work when zooming from or below fitted size");
  }
  left->actualSize();
  require(
      std::abs(left->transform().m11() * left->devicePixelRatioF() - 1.0) < 0.001,
      "Actual size must show one image pixel per display pixel");
  for (int i = 0; i < 5; ++i)
    left->zoomIn();
  QCoreApplication::processEvents();
  const QPoint anchor(120, 90);
  const QPointF before = left->mapToScene(anchor);
  QWheelEvent wheel(
      anchor,
      left->viewport()->mapToGlobal(anchor),
      {},
      QPoint(0, 120),
      Qt::NoButton,
      Qt::NoModifier,
      Qt::NoScrollPhase,
      false);
  QApplication::sendEvent(left->viewport(), &wheel);
  require(QLineF(before, left->mapToScene(anchor)).length() < 2.0, "Wheel zoom must stay anchored at the pointer");
  const int scroll_before = left->horizontalScrollBar()->value();
  const auto mouse = [&](QEvent::Type type, QPoint position, Qt::MouseButton button, Qt::MouseButtons buttons) {
    QMouseEvent event(type, position, left->viewport()->mapToGlobal(position), button, buttons, Qt::NoModifier);
    QApplication::sendEvent(left->viewport(), &event);
  };
  mouse(QEvent::MouseButtonPress, anchor, Qt::LeftButton, Qt::LeftButton);
  mouse(QEvent::MouseMove, anchor + QPoint(50, 20), Qt::NoButton, Qt::LeftButton);
  mouse(QEvent::MouseButtonRelease, anchor + QPoint(50, 20), Qt::LeftButton, Qt::NoButton);
  require(left->horizontalScrollBar()->value() != scroll_before, "Dragging must pan a zoomed image");
  const QTransform zoomed = left->transform();
  left->load(path.toStdString());
  require(
      left->transform() == zoomed && right->transform() == right_transform,
      "Reloading the same image must retain zoom without affecting the other camera");
  dialog.resize(900, 450);
  QCoreApplication::processEvents();
  require(left->transform() == zoomed, "Resize must retain manual zoom");
  left->fitImage();
  require(left->transform().m11() < zoomed.m11(), "Fit must restore the whole image");
  require(QFile::link(path, root + "/navigation-link.png"), "Cannot create rejected image symlink");
  left->load((root + "/navigation-link.png").toStdString());
  require(left->pixmap().isNull() && left->message().contains("limits"), "Inspector must reject symlink images");
}

void exercise_reference_defaults(const QString& game, const QString& root) {
  for (const QString& reference : {QString("00:00:00"), QString("00:00:07.125"), QString("-00:00:01")}) {
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        100,
        1,
        reference,
        nullptr,
        {},
        "00:03:45.125");
    const auto expected = reference == "00:00:00" ? QString("00:03:45.125") : reference;
    auto* first = widget<QLineEdit>(dialog, "stitchExperimentStartFrames");
    auto* passage = widget<QTimeEdit>(dialog, "stitchExperimentPreviewStart");
    require(first->text() == expected, "Only a zero reference must inherit the main Playback start");
    const QTime zero(0, 0);
    require(
        passage->time() == (reference.startsWith('-') ? zero : QTime::fromString(expected, "HH:mm:ss.zzz")),
        "Passage start must default to the effective first absolute calibration time");
    if (reference != "00:00:00")
      continue;
    passage->setTime(zero);
    first->setText(",00:00:08.375,-00:00:01");
    first->editingFinished();
    require(passage->time() == QTime(0, 0, 8, 375), "Use the first time in a calibration matrix");
    passage->setTime(QTime(0, 1, 17));
    first->setText("00:00:00.000,00:00:12");
    first->editingFinished();
    require(passage->time() == QTime(0, 1, 17), "A nonzero passage start must survive calibration edits");
    passage->setTime(zero);
    first->editingFinished();
    require(passage->time() == QTime(0, 3, 45, 125), "A zero first matrix entry must resolve to Playback start");
  }
}

void exercise_match_selection_queue(const QString& game, const QString& root) {
  {
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    auto* selection = widget<QComboBox>(dialog, "stitchExperimentControlPointSelection");
    require(selection->currentData() == "quality-coverage", "New experiment defaults must select Quality + coverage");
    selection->setCurrentIndex(selection->findData("both"));
    add_options(dialog);
    add_options(dialog);
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    require(table->rowCount() == 2, "Both must queue two distinct candidates and deduplicate repeated additions");
    require(
        table->horizontalHeaderItem(10)->text() == "Match selection" &&
            table->item(0, 10)->text() == "Quality + coverage" && table->item(1, 10)->text() == "Legacy",
        "Each experiment row must show its exact selection mode");
    if (const QString path = qEnvironmentVariable("HSTREAM_MATCH_SELECTION_SCREENSHOT"); !path.isEmpty()) {
      dialog.resize(1800, 900);
      dialog.show();
      dialog.findChild<QSplitter*>()->setSizes({1100, 700});
      QCoreApplication::processEvents();
      require(dialog.grab().save(path), "Cannot save match-selection comparison screenshot");
    }
  }
  const auto opened = OpenStitchingExperimentStore(game.toStdString());
  require(opened.ok(), "Cannot open match-selection store");
  const auto saved = LoadStitchingExperimentStore(*opened);
  require(saved.ok() && saved->experiments.size() == 2, "Both match-selection candidates must survive reopening");
  for (size_t i = 0; i < 2; ++i) {
    const auto& workspace = saved->experiments[i].workspace;
    const std::string expected = i == 0 ? "quality-coverage" : "legacy";
    const auto config = YAML::LoadFile((workspace.game_directory / "_hockeymon/config.yaml").string());
    require(
        workspace.settings.control_point_selection == expected &&
            config["stitching"]["control_point_selection"].as<std::string>() == expected,
        "Stored rows and immutable worker configs must freeze the same mode");
  }
}

void exercise_shared_queue_capacity(const QString& game, const QString& root) {
  StitchingExperimentDialog dialog(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      100,
      1,
      "00:00:00");
  dialog.show();
  auto* start = widget<QPushButton>(dialog, "startStitchExperimentBatchButton");
  auto* rows = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(!start->isEnabled(), "A newly opened empty queue must disable Start");
  {
    StitchingExperimentDialog writer(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        220,
        1,
        "00:00:00");
    add_options(writer);
  }
  require(
      wait_until([&] { return start->isEnabled(); }, 5000) && rows->rowCount() == 0,
      "A new external candidate must enable Start without changing the displayed rows");
  const auto idle = hm::game_operation::Inspect(game.toStdString());
  require(idle.ok() && !idle->has_value(), "Observing an external queue must leave the game unowned");
  start->click();
  require(
      wait_until(
          [&] { return widget<QLabel>(dialog, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
          10000) &&
          rows->rowCount() == 1 && rows->item(0, 1)->text() == "220",
      "Start from an initially empty observer must load and run the new candidate");
  discard_experiments(dialog);
  QStringList points;
  for (int i = 0; i < 64; ++i)
    points.append(QString::number(100 + i));
  auto* counts = widget<QLineEdit>(dialog, "stitchExperimentControlPoints");
  counts->setText(points.join(','));
  // Each of the 64 workspaces is independently committed and synced to disk.
  add_options(dialog, 120000);
  auto* add = widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton");
  require(rows->rowCount() == 64 && !add->isEnabled(), "The full shared queue must disable Add");
  counts->setText("250");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot inspect the full queue");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok() && catalog->experiments.size() == 64, "Full queue was not committed");
  const auto key = catalog->experiments.front().workspace.game_directory.lexically_relative(store->directory).string();
  require(RemoveStitchingExperiments(*store, {key}).ok(), "Cannot free a slot from another client");
  require(
      wait_until([&] { return add->isEnabled(); }, 5000) && rows->rowCount() == 64 && counts->text() == "250",
      "An external removal must enable Add while preserving the open matrix and draft");
  add_options(dialog);
  require(
      rows->rowCount() == 64 && rows->item(63, 1)->text() == "250" && !add->isEnabled(),
      "Add must refresh the full queue and use exactly the freed slot");
  require(DiscardStitchingExperimentStore(*store).ok(), "Cannot discard the full queue from another client");
  require(
      wait_until([&] { return add->isEnabled() && !start->isEnabled(); }, 5000) &&
          !std::filesystem::exists(store->directory),
      "Observing an externally discarded store must expose Add without recreating any files");
  add_options(dialog);
  require(
      rows->rowCount() == 1 && rows->item(0, 1)->text() == "250" && start->isEnabled(),
      "Explicit Add must recreate a discarded store and queue only the current draft");
}

void exercise_filtering_queue(const QString& game, const QString& root) {
  {
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    auto* epipolar = widget<QCheckBox>(dialog, "stitchExperimentEpipolarRansac");
    auto* homography = widget<QCheckBox>(dialog, "stitchExperimentHomographyConsistency");
    const auto baseline = hm::baseline_config::load();
    require(baseline.ok(), "Cannot load experiment filtering defaults");
    const auto defaults = hm::stitching::read_control_point_filtering(baseline->values);
    require(
        defaults.ok() && epipolar->isChecked() == defaults->epipolar_ransac &&
            homography->isChecked() == defaults->homography_consistency,
        "Experiment filters must use the shipped baseline");
    for (bool e : {false, true}) {
      for (bool h : {false, true}) {
        epipolar->setChecked(e);
        homography->setChecked(h);
        add_options(dialog);
        add_options(dialog);
      }
    }
    require(
        widget<QTableWidget>(dialog, "stitchExperimentCandidates")->rowCount() == 4,
        "Geometric filter combinations must create distinct deduplicated candidates");
  }
  const auto opened = OpenStitchingExperimentStore(game.toStdString());
  require(opened.ok(), "Cannot open filtering store");
  const auto saved = LoadStitchingExperimentStore(*opened);
  require(saved.ok() && saved->experiments.size() == 4, "Filter combinations must survive closing the dialog");
  for (size_t i = 0; i < 4; ++i) {
    const auto& workspace = saved->experiments[i].workspace;
    const hm::stitching::ControlPointFiltering expected{i >= 2, i % 2 != 0};
    const auto config = YAML::LoadFile((workspace.game_directory / "_hockeymon/config.yaml").string());
    const auto actual = hm::stitching::read_control_point_filtering(config);
    require(
        workspace.settings.control_point_filtering == expected && actual.ok() && *actual == expected,
        "Stored candidates and their worker configs must retain exact filtering choices");
  }
}

void exercise_resolution_queue(const QString& game, const QString& root) {
  auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  for (bool auto_setting : {false, true}) {
    if (auto_setting)
      config["stitching"]["control_point_resolution"] = "auto";
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
    StitchingExperimentDialog defaults(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    require(
        widget<QComboBox>(defaults, "stitchExperimentControlPointResolution")->currentData() == "2k",
        "New experiments must use 2K for missing and auto settings");
  }
  config["stitching"]["control_point_resolution"] = "1k";
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  {
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    auto* size = widget<QComboBox>(dialog, "stitchExperimentControlPointResolution");
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    require(
        size->isEnabled() && size->currentData() == "1k" && size->count() == 3,
        "Experiments must initialize the same saved SuperPoint size choices as main");
    for (const auto& choice : {"1k", "native", "2k"}) {
      size->setCurrentIndex(size->findData(choice));
      add_options(dialog);
      add_options(dialog);
    }
    require(table->rowCount() == 3, "Different image sizes must form distinct deduplicated candidates");
    const auto opened = OpenStitchingExperimentStore(game.toStdString());
    require(opened.ok(), "Cannot open resolution test store");
    const auto saved = LoadStitchingExperimentStore(*opened);
    require(saved.ok() && saved->experiments.size() == 3, "All resolution variants must persist");
    const std::array<std::string, 3> expected{"1k", "native", "2k"};
    for (size_t row = 0; row < expected.size(); ++row) {
      const auto& workspace = saved->experiments[row].workspace;
      const auto yaml = YAML::LoadFile((workspace.game_directory / "_hockeymon/config.yaml").string());
      require(
          workspace.settings.control_point_resolution == expected[row] &&
              yaml["stitching"]["control_point_resolution"].as<std::string>() == expected[row] &&
              table->item(static_cast<int>(row), 6)->text() == "Anchor only" &&
              !table->item(static_cast<int>(row), 7)->text().isEmpty(),
          "Candidate rows and private configs must retain each chosen size and frame policy");
    }
  }
  {
    StitchingExperimentDialog reopened(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    require(
        widget<QTableWidget>(reopened, "stitchExperimentCandidates")->rowCount() == 3,
        "Reopening must restore all sizes");
  }
  config["stitching"]["control_point_matcher"] = "loftr";
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  StitchingExperimentDialog fixed(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      10,
      1,
      "00:00:00");
  require(
      !widget<QComboBox>(fixed, "stitchExperimentControlPointResolution")->isEnabled(),
      "Fixed-size matchers must not offer ineffective image size choices");
  config["stitching"]["control_point_resolution"] = "invalid";
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  StitchingExperimentDialog invalid(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      10,
      1,
      "00:00:00");
  require(
      !widget<QPushButton>(invalid, "addStitchExperimentsToBatchButton")->isEnabled() &&
          widget<QPushButton>(invalid, "startStitchExperimentBatchButton")->isEnabled(),
      "Invalid current size must block new candidates without blocking already frozen queued solves");
}

void exercise_generated_matcher(const QString& game, const QString& root) {
  auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  config["stitching"]["control_point_matcher"] = "loftr";
  config["stitching"]["mapping_backend"] = "opencv-magsac";
  config["stitching"]["projection"] = "rectilinear";
  config["hstream_ui"]["generated_stitching_backend_choices"] = YAML::Load(R"(
control_point_matcher: loftr
mapping_backend: opencv-magsac
projection: rectilinear
previous_control_point_matcher: superpoint-lightglue
previous_mapping_backend: nona
previous_projection: cylindrical
)");
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  StitchingExperimentDialog dialog(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      10,
      1,
      "00:00:00");
  require(
      widget<QComboBox>(dialog, "stitchExperimentControlPointMatcher")->currentData() == "superpoint-lightglue" &&
          widget<QComboBox>(dialog, "stitchExperimentControlPointResolution")->isEnabled(),
      "Experiments must initialize from saved matcher intent rather than a previous temporary CLI override");
  add_options(dialog);
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open generated matcher test store");
  const auto saved = LoadStitchingExperimentStore(*store);
  require(saved.ok() && saved->experiments.size() == 1, "Restored matcher candidate must persist");
  const auto yaml =
      YAML::LoadFile((saved->experiments[0].workspace.game_directory / "_hockeymon/config.yaml").string());
  require(
      yaml["stitching"]["control_point_matcher"].as<std::string>() == "superpoint-lightglue" &&
          yaml["stitching"]["mapping_backend"].as<std::string>() == "nona" &&
          yaml["stitching"]["projection"].as<std::string>() == "cylindrical",
      "Queued candidates must preserve the restored backend while freezing their matcher");
}

void exercise_matcher_queue(const QString& game, const QString& root) {
  auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  hm::stitching::write_control_point_filtering(config, {true, true});
  config["stitching"]["control_point_matcher"] = "dedode-lightglue";
  config["stitching"]["control_point_resolution"] = "1k";
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  const std::array<std::string, 4> choices{"superpoint-lightglue", "dedode-lightglue", "loftr", "akaze-hamming"};
  QStringList labels;
  {
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    auto* matcher = widget<QComboBox>(dialog, "stitchExperimentControlPointMatcher");
    auto* size = widget<QComboBox>(dialog, "stitchExperimentControlPointResolution");
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    require(
        matcher->count() == 4 && matcher->currentData() == "dedode-lightglue",
        "Matcher choices must match main controls and initialize from the effective game setting");
    for (const auto& choice : choices) {
      matcher->setCurrentIndex(matcher->findData(QString::fromStdString(choice)));
      require(
          size->isEnabled() == (choice == "superpoint-lightglue"), "Only SuperPoint may offer variable feature sizes");
      labels.push_back(matcher->currentText());
      add_options(dialog);
      add_options(dialog);
    }
    require(table->rowCount() == 4, "Matcher variants must be distinct and identical additions deduplicated");
    matcher->setCurrentIndex(matcher->findData("superpoint-lightglue"));
    require(size->currentData() == "1k", "Switching matchers must preserve the selected SuperPoint size");
    const auto store = OpenStitchingExperimentStore(game.toStdString());
    require(store.ok(), "Cannot open matcher test store");
    const auto saved = LoadStitchingExperimentStore(*store);
    require(saved.ok() && saved->experiments.size() == choices.size(), "Every matcher must persist");
    for (size_t row = 0; row < choices.size(); ++row) {
      const auto& workspace = saved->experiments[row].workspace;
      const auto yaml = YAML::LoadFile((workspace.game_directory / "_hockeymon/config.yaml").string());
      require(
          workspace.settings.control_point_matcher == choices[row] &&
              yaml["stitching"]["control_point_matcher"].as<std::string>() == choices[row] &&
              table->item(static_cast<int>(row), 8)->text() == labels[static_cast<int>(row)],
          "Queued settings, configs and labels must retain their own matcher");
      require(
          table->item(static_cast<int>(row), 7)->text() ==
              (row == 0       ? "1K"
                   : row == 1 ? "1024 × 576"
                   : row == 2 ? "1600 px maximum"
                              : "1920 px maximum"),
          "Each row must describe its own processing size after the editor changes");
    }
  }
  config["stitching"]["control_point_matcher"] = "loftr";
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  StitchingExperimentDialog reopened(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      10,
      1,
      "00:00:00");
  auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  require(table->rowCount() == 4, "Reopening must restore matcher variants");
  for (int row = 0; row < 4; ++row)
    require(table->item(row, 8)->text() == labels[row], "Saved matcher labels must survive main config changes");
}

template <typename T>
T* camera_widget(StitchingExperimentDialog& dialog, const char* name) {
  auto* tabs = widget<QTabWidget>(dialog, "stitchExperimentCameraTabs");
  require(
      tabs->count() == 2 && tabs->tabText(0) == "Left camera" && tabs->tabText(1) == "Right camera",
      "Experiment optics must have one ordered tab per camera");
  auto* result = tabs->widget(0)->findChild<T*>(name);
  require(result != nullptr, "Missing camera optics control");
  return result;
}

void exercise_input_lens_queue(const QString& game, const QString& root) {
  using namespace hm::stitching;
  auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  config["stitching"]["camera_configs"]["auto"] =
      YAML::Load("{display_name: Game Auto fallback, horizontal_fov: 117.25, vertical_fov: 90}");
  for (const char* inherited : {"null", "{}", "{projection: null}"}) {
    auto empty = YAML::Clone(config);
    empty["stitching"].remove("camera_config");
    empty["stitching"]["camera_fov"] = YAML::Load("{horizontal_fov: null}");
    empty["stitching"]["input_lens"] = YAML::Load(inherited);
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(empty)));
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    require(
        camera_widget<QComboBox>(dialog, "cameraProfileCombo")->currentData() == "auto",
        "Inherit-only game optics must retain Auto in experiments");
  }
  {
    auto legacy = YAML::Clone(config);
    legacy["stitching"]["camera_config"] = YAML::Node(YAML::NodeType::Null);
    legacy["stitching"]["camera_fov"]["horizontal_fov"] = 123;
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(legacy)));
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    require(
        camera_widget<QComboBox>(dialog, "cameraProfileCombo")->currentData() == "manual" &&
            camera_widget<QDoubleSpinBox>(dialog, "sourceCameraHorizontalFovSpin")->value() == 123,
        "A null camera selector must preserve explicit legacy optics in experiments");
  }
  StitchCameraSelection camera{"gopro-hero-11", 121.413487813061, 90};
  camera.input_lens.projection = "full-frame-fisheye";
  camera.input_lens.optimization = "fixed";
  camera.input_lens.distortion[1] = 0.0208293582808693;
  camera.input_lens.center_offset = {-10.102540338009 / 7680, 620.178405843678 / 4320};
  for (bool auto_fov : {false, true}) {
    for (bool auto_lens : {false, true}) {
      auto inherited = camera;
      inherited.auto_fov = auto_fov;
      inherited.auto_lens = auto_lens;
      write_stitch_camera_selection(config, inherited);
      write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
      StitchingExperimentDialog dialog(
          game,
          "/bin/false",
          root,
          root + "/_hockeymon/config.yaml",
          QProcessEnvironment::systemEnvironment(),
          10,
          1,
          "00:00:00");
      require(
          camera_widget<QCheckBox>(dialog, "sourceCameraAutoFovCheck")->isChecked() == auto_fov &&
              camera_widget<QCheckBox>(dialog, "sourceOptics_inputLensAutoCheck")->isChecked() == auto_lens &&
              camera_widget<QDoubleSpinBox>(dialog, "sourceCameraHorizontalFovSpin")->isReadOnly() == auto_fov &&
              camera_widget<QDoubleSpinBox>(dialog, "sourceOptics_inputLensBSpin")->isReadOnly() == auto_lens,
          "Experiments must inherit both saved main-camera policies, including explicit manual and mixed choices");
    }
  }
  write_stitch_camera_selection(config, camera);
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  {
    StitchingExperimentDialog dialog(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        10,
        1,
        "00:00:00");
    require(
        camera_widget<QComboBox>(dialog, "sourceOptics_inputLensProjectionCombo")->currentData() ==
                "full-frame-fisheye" &&
            camera_widget<QComboBox>(dialog, "sourceOptics_inputLensOptimizationCombo")->currentData() == "fixed",
        "Experiment lens controls must initialize from the game");
    require(
        std::abs(
            camera_widget<QDoubleSpinBox>(dialog, "sourceOptics_inputLensCenterYSpin")->value() -
            camera.input_lens.center_offset[1] * 100) < 0.000001,
        "Center offsets must display percentages");
    add_options(dialog);
    camera_widget<QDoubleSpinBox>(dialog, "sourceOptics_inputLensBSpin")->setValue(0.03);
    add_options(dialog);
    add_options(dialog);
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    require(table->rowCount() == 2, "Different lens corrections must create distinct candidates");
    require(
        table->item(0, 9)->toolTip().contains("0.020829") && table->item(1, 9)->toolTip().contains("0.03"),
        "Candidate table must describe each frozen lens");
  }
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open input lens store");
  const auto saved = LoadStitchingExperimentStore(*store);
  require(saved.ok() && saved->experiments.size() == 2, "Lens candidates must survive closing the dialog");
  for (size_t row = 0; row < 2; ++row) {
    auto expected = camera;
    if (row)
      expected.input_lens.distortion[1] = 0.03;
    const auto& workspace = saved->experiments[row].workspace;
    const auto yaml = YAML::LoadFile((workspace.game_directory / "_hockeymon/config.yaml").string());
    const auto actual = read_stitch_camera_selection(yaml);
    require(
        workspace.settings.camera && workspace.settings.camera->input_cameras.size() == 2 &&
            workspace.settings.camera->for_source("left.mp4") == expected && actual.ok() &&
            actual->for_source("left.mp4") == expected && actual->for_source("right.mp4") == camera,
        "Candidate config and saved history must retain full precision optics and FOV");
    require(
        !yaml["stitching"]["auto_input_lens_frozen"].as<bool>(),
        "Named candidates must not freeze a future Auto selection");
  }
  StitchingExperimentDialog reopened(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      10,
      1,
      "00:00:00");
  auto* restored_table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  require(
      restored_table->rowCount() == 2 && restored_table->item(0, 9)->toolTip().contains("0.020829") &&
          restored_table->item(1, 9)->toolTip().contains("0.03"),
      "Reopening must restore both exact lens variants");
  // A new dialog deliberately permits another solve; only repeated additions
  // in the same dialog are deduplicated.
  add_options(reopened);
  add_options(reopened);
  require(restored_table->rowCount() == 3, "Reopened lens additions must follow the ordinary retry policy");
  auto* profiles = camera_widget<QComboBox>(reopened, "cameraProfileCombo");
  profiles->setCurrentIndex(profiles->findData("gopro-mission-1"));
  require(
      camera_widget<QCheckBox>(reopened, "sourceCameraAutoFovCheck")->isChecked() &&
          camera_widget<QCheckBox>(reopened, "sourceOptics_inputLensAutoCheck")->isChecked() &&
          camera_widget<QDoubleSpinBox>(reopened, "sourceCameraHorizontalFovSpin")->isReadOnly() &&
          camera_widget<QDoubleSpinBox>(reopened, "sourceOptics_inputLensBSpin")->isReadOnly(),
      "Selecting a named profile must enable both Auto policies for new candidates");
  require(
      camera_widget<QComboBox>(reopened, "sourceOptics_inputLensProjectionCombo")->currentData() ==
              "full-frame-fisheye" &&
          camera_widget<QComboBox>(reopened, "sourceOptics_inputLensOptimizationCombo")->currentData() == "fixed" &&
          std::abs(
              camera_widget<QDoubleSpinBox>(reopened, "sourceOptics_inputLensCenterYSpin")->value() -
              camera.input_lens.center_offset[1] * 100) < 0.000001,
      "Changing the candidate camera must reset its lens to the selected profile defaults");
  add_options(reopened);
  require(restored_table->rowCount() == 4, "Changed camera profile must create a separate candidate");
  const auto changed_profile = LoadStitchingExperimentStore(*store);
  require(
      changed_profile.ok() && changed_profile->experiments.back().workspace.settings.camera &&
          changed_profile->experiments.back().workspace.settings.camera->for_source("left.mp4").configuration ==
              "gopro-mission-1" &&
          changed_profile->experiments.back().workspace.settings.camera->for_source("left.mp4").automatic_fov() &&
          changed_profile->experiments.back().workspace.settings.camera->for_source("left.mp4").automatic_lens() &&
          changed_profile->experiments.back().workspace.settings.camera->for_source("left.mp4").horizontal_fov == 108 &&
          changed_profile->experiments.back().workspace.settings.camera->for_source("left.mp4").input_lens ==
              camera.input_lens,
      "Candidate history must freeze the selected camera and its lens defaults");
  profiles->setCurrentIndex(profiles->findData("auto"));
  require(
      !camera_widget<QLabel>(reopened, "sourceOptics_inputLensMetadataStatus")->text().isEmpty() &&
          camera_widget<QDoubleSpinBox>(reopened, "sourceCameraHorizontalFovSpin")->isReadOnly() &&
          !camera_widget<QComboBox>(reopened, "sourceOptics_inputLensProjectionCombo")->isEnabled(),
      "Experiment Auto must explain its metadata result and protect imported values");
  add_options(reopened);
  const auto automatic = LoadStitchingExperimentStore(*store);
  require(
      automatic.ok() && automatic->experiments.back().workspace.settings.camera &&
          automatic->experiments.back().workspace.settings.camera->for_source("left.mp4").configuration == "auto" &&
          automatic->experiments.back().workspace.settings.camera->for_source("left.mp4").horizontal_fov == 117.25,
      "New Auto candidate keeps its camera selection and game-specific fallback");
  const auto automatic_config =
      YAML::LoadFile((automatic->experiments.back().workspace.game_directory / "_hockeymon/config.yaml").string());
  require(
      automatic_config["stitching"]["auto_input_lens_frozen"].as<bool>(),
      "Auto candidate snapshots must disable metadata reimport in the runner");
  const int auto_rows = restored_table->rowCount();
  camera_widget<QCheckBox>(reopened, "sourceOptics_inputLensAutoCheck")->setChecked(false);
  add_options(reopened);
  add_options(reopened);
  require(
      restored_table->rowCount() == auto_rows + 1,
      "A policy-only lens change creates a distinct candidate, while identical additions deduplicate");
  camera_widget<QCheckBox>(reopened, "sourceCameraAutoFovCheck")->setChecked(false);
  add_options(reopened);
  require(
      restored_table->rowCount() == auto_rows + 2,
      "A policy-only FOV change creates a distinct candidate without changing geometry");
  const auto manual_policy = LoadStitchingExperimentStore(*store);
  require(
      manual_policy.ok() && manual_policy->experiments.back().workspace.settings.camera &&
          !manual_policy->experiments.back().workspace.settings.camera->for_source("left.mp4").automatic_fov() &&
          !manual_policy->experiments.back().workspace.settings.camera->for_source("left.mp4").automatic_lens(),
      "Candidate history must retain the selected independent policies");
  profiles->setCurrentIndex(profiles->findData("gopro-hero-11"));
  camera_widget<QCheckBox>(reopened, "sourceCameraAutoFovCheck")->setChecked(true);
  camera_widget<QCheckBox>(reopened, "sourceOptics_inputLensAutoCheck")->setChecked(false);
  require(
      camera_widget<QDoubleSpinBox>(reopened, "sourceCameraHorizontalFovSpin")->isReadOnly() &&
          !camera_widget<QDoubleSpinBox>(reopened, "sourceOptics_inputLensBSpin")->isReadOnly(),
      "Experiment FOV and correction automation must be independent");
  add_options(reopened);
  const auto mixed = LoadStitchingExperimentStore(*store);
  require(mixed.ok(), "Mixed-source candidate must save");
  const auto& mixed_workspace = mixed->experiments.back().workspace;
  const auto mixed_yaml = YAML::LoadFile((mixed_workspace.game_directory / "_hockeymon/config.yaml").string());
  const auto mixed_selection = read_stitch_camera_selection(mixed_yaml);
  require(mixed_selection.ok(), "Mixed-source selection must read");
  const auto mixed_camera = mixed_selection->for_source("left.mp4");
  require(
      mixed_camera.configuration == "gopro-hero-11" && mixed_camera.automatic_fov() && !mixed_camera.automatic_lens() &&
          mixed_yaml["stitching"]["auto_input_lens_frozen"].as<bool>(),
      "Named profiles with one automatic source must freeze both resolved values for replay");
  profiles->setCurrentIndex(profiles->findData("manual"));
  require(
      !camera_widget<QCheckBox>(reopened, "sourceCameraAutoFovCheck")->isChecked() &&
          !camera_widget<QCheckBox>(reopened, "sourceOptics_inputLensAutoCheck")->isChecked() &&
          !camera_widget<QDoubleSpinBox>(reopened, "sourceCameraHorizontalFovSpin")->isReadOnly() &&
          !camera_widget<QDoubleSpinBox>(reopened, "sourceOptics_inputLensBSpin")->isReadOnly(),
      "Selecting Manual must turn off both policies and allow editing candidate optics");
}

void exercise_player_queue(const QString& game, const QString& root) {
  auto initial = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  initial["game"]["stitching"]["frame_offsets"]["left"] = 0;
  initial["game"]["stitching"]["frame_offsets"]["right"] = 70.330809;
  initial["stitching"]["sync_method"] = "auto";
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(initial)));
  const QString runner = root + "/record-runner.sh";
  const QString arguments = root + "/runner-arguments.txt";
  write(
      runner,
      "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$HSTREAM_TEST_ARGUMENTS\"\n"
      "printf '\\033['; sleep 0.1; printf '31mcolored <error>  text\\033[0m\\n'\n"
      "printf '%s\\n' 'HSTREAM_CALIBRATION stage=calibration status=failed message=Hugin control-point optimization "
      "RMS is too large: 100.549635 pixels. Try enabling Epipolar RANSAC and Homography consistency check under "
      "Advanced geometric filtering, then retry calibration with those settings' "
      "'HSTREAM_CALIBRATION stage=calibration status=failed message=Pipeline failed during stitching calibration' "
      "'INTERNAL: App run failed'\nexit 13\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot make test runner executable");
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/queue-output");
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 4, "00:00:00");
  dialog.show();
  QCoreApplication::processEvents();
  auto* players = widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames");
  auto* duration = widget<QSpinBox>(dialog, "stitchExperimentPlayerScanDuration");
  auto* remove = widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton");
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(
      players->isChecked() && duration->isEnabled() && duration->value() == 60 && duration->maximum() == 300,
      "Player selection must default on with bounded search controls");
  widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("-00:00:01");
  require(
      players->isEnabled() && players->text() == "Prefer player-rich frames" && duration->isEnabled(),
      "An unconfigured end-relative experiment must retain player selection controls");
  widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("00:00:00");
  players->setChecked(false);
  require(!duration->isEnabled(), "Disabling player selection must disable its search controls");
  add_options(dialog);
  require(table->item(0, 6)->text() == "Ordinary", "Unchecked queue must label ordinary frames");
  players->setChecked(true);
  add_options(dialog);
  add_options(dialog);
  require(
      table->rowCount() == 2 && table->item(0, 0)->text().startsWith("Baseline") &&
          table->item(1, 0)->text().startsWith("Players"),
      "Automatic selection must reuse and upgrade an already queued ordinary baseline");
  require(
      table->item(0, 6)->text() == "Ordinary (baseline)" && table->item(1, 6)->text() == "Player-rich (pending)",
      "Rows must distinguish the ordinary baseline from the pending player selection");
  duration->setValue(120);
  add_options(dialog);
  require(table->rowCount() == 2, "Changing search duration must retain the original immutable selection request");
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("150");
  add_options(dialog);
  require(
      table->rowCount() == 3 && table->item(2, 0)->text().startsWith("Players"),
      "A control-point variant must reuse the group's selection without another baseline");
  players->setChecked(false);
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("200");
  widget<QCheckBox>(dialog, "stitchExperimentSharedRotation")->setChecked(false);
  widget<QLineEdit>(dialog, "stitchExperimentRotations")->setText("-1/2");
  add_options(dialog);
  require(
      table->rowCount() == 4 && table->item(3, 0)->text().startsWith("Players"),
      "Unchecked variants must retain the group's selected frames while changing solve geometry");
  require(
      table->item(3, 6)->text() == "Player-rich (pending)",
      "A row's frame policy must reflect inherited selection even when the checkbox is off");
  widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("00:00:01");
  add_options(dialog);
  require(
      table->rowCount() == 4 && status->text().contains("same frame count"),
      "One frame count must not silently create another reference-time selection");
  widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("00:00:00");
  table->selectRow(1);
  remove->click();
  require(table->rowCount() == 1, "Removing the selection owner must remove every reuse dependent");
  players->setChecked(true);
  widget<QCheckBox>(dialog, "stitchExperimentSharedRotation")->setChecked(true);
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100");
  add_options(dialog);
  table->selectRow(0);
  remove->click();
  require(table->rowCount() == 0, "Removing a baseline must remove all dependent candidates");
  widget<QLineEdit>(dialog, "stitchExperimentFrameCounts")->setText("1,4");
  add_options(dialog);
  require(table->rowCount() == 3, "A one-frame candidate must not add a redundant scan or baseline");
  table->selectRow(2);
  remove->click();
  require(
      table->rowCount() == 2 && table->item(1, 0)->text().startsWith("Candidate"),
      "Removing the last automatic dependency must leave an ordinary baseline");
  discard_experiments(dialog);
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100,150,200,250");
  widget<QLineEdit>(dialog, "stitchExperimentFrameCounts")->setText("1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16");
  add_options(dialog);
  require(
      table->rowCount() == 0 && status->text().contains("64-candidate"),
      "The queue limit must count baselines and automatic rows without partially adding them");
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100");
  widget<QLineEdit>(dialog, "stitchExperimentFrameCounts")->setText("2");
  add_options(dialog);
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot inspect queued calibration store");
  const auto queued = LoadStitchingExperimentStore(*store);
  require(queued.ok() && queued->experiments.size() == 2, "Cannot inspect queued baseline");
  const auto baseline = queued->experiments.front().workspace.game_directory;
  const auto baseline_config = YAML::LoadFile((baseline / "_hockeymon/config.yaml").string());
  require(
      baseline_config["hstream_ui"]["stitching_calibration"]["stale_from"].as<std::string>() == "features" &&
          baseline_config["game"]["stitching"]["frame_offsets"]["right"].as<double>() == 70.330809,
      "New baseline must preserve synchronization when invalidating solve artifacts");
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000),
      "Failed automatic bootstrap did not finish its dependent queue");
  const QByteArray args = read(arguments);
  require(
      args.contains("--stitching-calibration-only\n") && args.contains("--stitching-calibration-with-ice-mask\n") &&
          !args.contains("--stitching-player-scan-output") && !args.contains("--force-reconfigure") &&
          !args.contains("--render-realtime"),
      "Baseline must prepare its rink mask without forcing synchronization before player scanning");
  require(
      table->item(0, 5)->text().contains("RMS is too large") &&
          table->item(0, 5)->toolTip().contains("Runner exited 13") &&
          table->item(1, 5)->text().contains("baseline calibration failed") &&
          table->item(1, 5)->text().contains("RMS is too large"),
      "A failed bootstrap must prevent its dependent scan from launching");
  auto* log = widget<QPlainTextEdit>(dialog, "stitchExperimentLog");
  require(
      log->toPlainText().contains("colored <error>  text\n") && !log->toPlainText().contains(QChar(0x1b)),
      "Runner log must render split ANSI sequences while preserving literal text and line breaks");
  const QString filtering_hint =
      "Try enabling Epipolar RANSAC and Homography consistency check under Advanced geometric filtering";
  require(
      table->item(0, 5)->text().contains(filtering_hint) && table->item(0, 5)->toolTip().contains(filtering_hint) &&
          table->item(1, 5)->text().contains(filtering_hint) && log->toPlainText().contains(filtering_hint),
      "Native filtering advice must reach candidate errors, tooltips, dependent rows and the runner log");
  const QString screenshot_dir = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  if (!screenshot_dir.isEmpty())
    require(dialog.grab().save(screenshot_dir + "/stitch-filtering-hint.png"), "Cannot capture filtering advice");
  require(log->document()->blockCount() > 3, "Log lines must remain separate blocks for bounded history");
  auto colored = log->document()->find("colored");
  const QColor expected =
      log->palette().color(QPalette::Base).lightness() < 128 ? QColor("#bf616a") : QColor("#b42318");
  require(
      !colored.isNull() && colored.charFormat().foreground().color() == expected,
      "Runner log must apply the shared ANSI foreground color");
  table->selectRow(0);
  bool retained_color = false;
  QTimer::singleShot(0, &dialog, [&]() {
    if (auto* viewer = dialog.findChild<QDialog*>("stitchExperimentRunnerLogViewer")) {
      auto* contents = viewer->findChild<QPlainTextEdit*>("stitchExperimentRetainedRunnerLog");
      if (contents) {
        const auto match = contents->document()->find("colored");
        retained_color = !match.isNull() && match.charFormat().foreground().color() == expected &&
            !contents->toPlainText().contains(QChar(0x1b));
      }
      viewer->accept();
    }
  });
  widget<QPushButton>(dialog, "viewStitchExperimentRunnerLogButton")->click();
  require(retained_color, "Retained runner logs must render ANSI colors too");
  require(
      read(QString::fromStdString((baseline / "runner.log").string())).contains('\x1b'),
      "Display formatting must preserve the original retained runner output");
  require(remove->isEnabled(), "Failed attempts must be removable after their runners stop");
  remove->click();
  const auto removed = LoadStitchingExperimentStore(*store);
  require(
      table->rowCount() == 0 && removed.ok() && removed->experiments.empty() && !std::filesystem::exists(baseline) &&
          !std::filesystem::exists(queued->experiments.back().workspace.game_directory),
      "Removing a failed baseline must delete dependent rows and all private files");
  dialog.reject();
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Player queue dialog did not close");
}

// A renamed game must still open Stitching Experiments. Its saved rows name
// the old directory, so that history is kept aside and a new one starts.
void exercise_moved_history(const QString& game, const QString& root) {
  const auto environment = QProcessEnvironment::systemEnvironment();
  const auto open = [&](const QString& directory) {
    auto dialog = std::make_unique<StitchingExperimentDialog>(
        directory, "/bin/false", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    dialog->show();
    return dialog;
  };
  const auto close = [](StitchingExperimentDialog& dialog) {
    dialog.reject();
    require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Experiment history did not close");
  };
  const auto queue_one = [](StitchingExperimentDialog& dialog, const QString& points) {
    widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText(points);
    widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(false);
    add_options(dialog);
  };
  const auto kept = [](const QString& directory) {
    return QDir(directory + "/_hockeymon")
        .entryList({".stitching-experiments-unusable-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
  };
  {
    auto queued = open(game);
    queue_one(*queued, "100,150");
    require(
        widget<QTableWidget>(*queued, "stitchExperimentCandidates")->rowCount() == 2,
        "Moved-history fixture must queue two rows");
    close(*queued);
  }
  // A name that shares nothing with the old one, so a message naming only one is caught.
  const QString renamed = root + "/relocated-game";
  require(QDir().rename(game, renamed), "Cannot rename the fixture game");
  QString kept_path;
  {
    auto reopened = open(renamed);
    auto* table = widget<QTableWidget>(*reopened, "stitchExperimentCandidates");
    const auto status = widget<QLabel>(*reopened, "stitchExperimentStatus")->text();
    const auto copies = kept(renamed);
    if (copies.size() != 1)
      std::cerr << status.toStdString() << '\n';
    require(copies.size() == 1, "A history saved for another directory must be kept under its own name");
    kept_path = renamed + "/_hockeymon/" + copies.front();
    require(
        table->rowCount() == 0 && status.contains("could not be used") && status.contains(game) &&
            status.contains("but this game is " + renamed) && status.contains(kept_path) &&
            QFileInfo::exists(kept_path + "/index.yaml") &&
            QDir(kept_path + "/sessions").entryList(QDir::Dirs | QDir::NoDotAndDotDot).size() == 1,
        "A renamed game must open with an empty history and say where the saved one was kept");
    require(
        widget<QLabel>(*reopened, "stitchExperimentCacheLocation")->text().contains(status),
        "The explanation must also stay beside the cache location, where no later message replaces it");
    require(
        widget<QPushButton>(*reopened, "addStitchExperimentsToBatchButton")->isEnabled() &&
            !widget<QPushButton>(*reopened, "clearStitchExperimentBatchButton")->isEnabled(),
        "The new history must be editable, and Discard must not reach the kept copy");
    const QString screenshot_dir = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
    if (!screenshot_dir.isEmpty())
      require(
          reopened->grab().save(screenshot_dir + "/qt-renamed-game-history-kept.png"),
          "Cannot capture the renamed game");
    queue_one(*reopened, "100");
    require(table->rowCount() == 1, "The new history must accept rows");
    close(*reopened);
  }
  {
    auto reminded = open(renamed);
    auto* table = widget<QTableWidget>(*reminded, "stitchExperimentCandidates");
    auto* location = widget<QLabel>(*reminded, "stitchExperimentCacheLocation");
    require(
        table->rowCount() == 1 && table->item(0, 5)->text() == "Queued" &&
            !widget<QLabel>(*reminded, "stitchExperimentStatus")->text().contains("could not be used") &&
            location->text().contains("An earlier history that could not be used is kept in " + kept_path),
        "The new history must reopen with its row and keep listing the kept copy without repeating why");
    discard_experiments(*reminded);
    require(
        table->rowCount() == 0 && QFileInfo::exists(kept_path + "/index.yaml") && location->text().contains(kept_path),
        "Discarding the new history must leave the kept copy alone and keep listing it");
    close(*reminded);
  }
  // A second history that cannot be used gets a copy of its own. The first
  // copy stays listed beside the explanation for the second.
  QString second_path;
  {
    // The store Discard left behind it, with its owner marker: what is damaged
    // is a catalog in a store that is otherwise this game's own.
    const QString store_directory = renamed + "/_hockeymon/stitching-experiments";
    QFile catalog(store_directory + "/index.yaml");
    require(
        QFileInfo::exists(store_directory + "/owner.yaml") &&
            catalog.open(QIODevice::WriteOnly | QIODevice::Truncate) && catalog.write("experiments: [unterminated") > 0,
        "Cannot damage the fixture catalog");
    catalog.close();
    auto again = open(renamed);
    const auto copies = kept(renamed);
    require(copies.size() == 2, "A second unusable history must be kept under a name of its own");
    second_path =
        renamed + "/_hockeymon/" + (renamed + "/_hockeymon/" + copies[0] == kept_path ? copies[1] : copies[0]);
    const auto location = widget<QLabel>(*again, "stitchExperimentCacheLocation")->text();
    require(
        location.contains("could not be used: they do not validate") &&
            location.contains("They were kept in " + second_path + ",") &&
            location.contains("An earlier history that could not be used is kept in " + kept_path + ";") &&
            widget<QPushButton>(*again, "addStitchExperimentsToBatchButton")->isEnabled(),
        "A second kept history must be explained while the first one stays listed");
    close(*again);
  }
  require(
      QDir(kept_path).removeRecursively() && QDir(second_path).removeRecursively(),
      "Cannot delete the kept copies by hand");
  {
    auto cleared = open(renamed);
    const auto location = widget<QLabel>(*cleared, "stitchExperimentCacheLocation")->text();
    require(
        location.contains(renamed + "/_hockeymon/stitching-experiments") && !location.contains("could not be used") &&
            widget<QPushButton>(*cleared, "addStitchExperimentsToBatchButton")->isEnabled(),
        "A kept copy that was deleted by hand must no longer be listed beside the working store");
    close(*cleared);
  }
}

hm::stitching::PlayerFrameSelectionPlan selected_plan_fixture(const QString& game, YAML::Node& config);
void answer_close_guard(StitchingExperimentDialog& dialog, const char* choice, bool expect_use_enabled);

// The same with a completed main calibration and its saved frame bundle. Its
// row comes back in the new, empty history, which makes Discard available.
// Discard must leave the main calibration, its bundle and the kept history
// alone.
void exercise_moved_history_with_main(const QString& game, const QString& root) {
  using namespace hm::stitching;
  YAML::Node config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  auto plan = selected_plan_fixture(game, config);
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  std::vector<std::array<std::filesystem::path, 2>> inputs;
  for (size_t index = 0; index < plan.selected.size(); ++index) {
    std::array<std::filesystem::path, 2> pair;
    for (size_t camera = 0; camera < 2; ++camera) {
      pair[camera] = (game + QString("/input-%1-%2.png").arg(index).arg(camera)).toStdString();
      require(
          cv::imwrite(pair[camera].string(), cv::Mat(12, 16, CV_8UC3, cv::Scalar(index + 10, camera + 20, 30))),
          "Cannot create the main calibration's frame fixture");
    }
    inputs.push_back(pair);
  }
  require(
      PublishPlayerFrameInputs(game.toStdString(), plan, inputs).ok(),
      "Cannot publish the main calibration's frame bundle");
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  // The promoted calibration itself: project, maps, seam and panorama.
  for (const char* name : {"hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png", "panorama.tif"})
    write(game + "/_hockeymon/" + name, QByteArray("promoted ") + name);
  // Everything the main calibration owns in private state, by path below the
  // game: the saved frame bundle and the promoted artifacts.
  const auto frame_bundle = [](const QString& directory) {
    QMap<QString, QByteArray> files;
    QDirIterator walk(
        directory + "/_hockeymon/player-frame-inputs", QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (walk.hasNext()) {
      const QString path = walk.next();
      files.insert(QDir(directory).relativeFilePath(path), read(path));
    }
    for (const char* name : {"hm_project.pto", "mapping_0000.tif", "mapping_0001.tif", "seam_file.png", "panorama.tif"})
      files.insert(QString("_hockeymon/") + name, read(directory + "/_hockeymon/" + name));
    return files;
  };
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "fixture-main-calibration";
  config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  config["hstream_ui"]["stitching_calibration"]["control_points"] = 100;
  config["hstream_ui"]["stitching_calibration"]["frame_count"] = 2;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  const auto environment = QProcessEnvironment::systemEnvironment();
  const auto open = [&](const QString& directory) {
    auto dialog = std::make_unique<StitchingExperimentDialog>(
        directory, "/bin/false", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    dialog->show();
    return dialog;
  };
  const auto close = [](StitchingExperimentDialog& dialog) {
    dialog.reject();
    require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Main-calibration history did not close");
  };
  {
    auto queued = open(game);
    auto* table = widget<QTableWidget>(*queued, "stitchExperimentCandidates");
    require(
        table->rowCount() == 1 && table->item(0, 0)->text() == "Main calibration",
        "The fixture must list its main calibration");
    widget<QLineEdit>(*queued, "stitchExperimentControlPoints")->setText("100,150");
    add_options(*queued);
    require(table->rowCount() > 1, "The fixture must queue rows beside its main calibration");
    // Rows with selected frames are guarded on close.
    answer_close_guard(*queued, "stitchExperimentCloseDiscard", false);
  }
  // The main calibration's saved frames, outside the store: neither recovery
  // nor Discard may touch them.
  const auto saved_frames = frame_bundle(game);
  require(saved_frames.size() > 6, "The fixture must have a saved frame bundle and promoted artifacts");
  const QString renamed = root + "/relocated-main";
  require(QDir().rename(game, renamed), "Cannot rename the main-calibration fixture game");
  // The main game's configuration, which records the saved selection and its
  // fingerprint. Neither recovery nor Discard has any business in it.
  const QByteArray main_config = read(renamed + "/_hockeymon/config.yaml");
  auto reopened = open(renamed);
  auto* table = widget<QTableWidget>(*reopened, "stitchExperimentCandidates");
  const auto copies =
      QDir(renamed + "/_hockeymon")
          .entryList({".stitching-experiments-unusable-*"}, QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
  require(copies.size() == 1, "A renamed game with a main calibration must keep its saved history aside");
  const QString kept_path = renamed + "/_hockeymon/" + copies.front();
  require(
      table->rowCount() == 1 && table->item(0, 0)->text() == "Main calibration" &&
          widget<QLabel>(*reopened, "stitchExperimentStatus")->text().contains("could not be used") &&
          widget<QPushButton>(*reopened, "clearStitchExperimentBatchButton")->isEnabled() &&
          frame_bundle(renamed) == saved_frames && read(renamed + "/_hockeymon/config.yaml") == main_config,
      "The main calibration must be listed in the new history, where Discard is available, with its frames intact");
  // Something only a real discard removes: it deletes the store and starts another.
  const QString sentinel = renamed + "/_hockeymon/stitching-experiments/discarded-with-the-store";
  write(sentinel, "sentinel");
  bool told = false;
  QTimer::singleShot(0, reopened.get(), [&]() {
    if (auto* prompt = reopened->findChild<QMessageBox*>("stitchExperimentDiscardGuard"))
      told = prompt->informativeText().contains("kept beside the cache location is not deleted either");
  });
  discard_experiments(*reopened);
  require(told, "The Discard prompt must say that the kept history is not part of what it deletes");
  require(
      widget<QLabel>(*reopened, "stitchExperimentStatus")->text().contains("and so are the kept histories"),
      "The message after Discard must say that the kept history is still there");
  require(
      !QFileInfo::exists(sentinel) && QFileInfo::exists(renamed + "/_hockeymon/stitching-experiments/owner.yaml") &&
          frame_bundle(renamed) == saved_frames && read(renamed + "/_hockeymon/config.yaml") == main_config &&
          table->rowCount() == 1 && table->item(0, 0)->text() == "Main calibration" &&
          QFileInfo::exists(kept_path + "/index.yaml") &&
          widget<QLabel>(*reopened, "stitchExperimentCacheLocation")->text().contains(kept_path),
      "Discard beside a main calibration must delete the store and leave the calibration and the kept history alone");
  close(*reopened);
}

void answer_close_guard(StitchingExperimentDialog& dialog, const char* choice, bool expect_use_enabled) {
  bool saw_guard = false;
  bool correct_state = false;
  QTimer::singleShot(0, &dialog, [&] {
    auto* prompt = dialog.findChild<QMessageBox*>("stitchExperimentCloseGuard");
    if (!prompt)
      return;
    saw_guard = true;
    auto* cancel = prompt->findChild<QPushButton*>("stitchExperimentCloseCancel");
    auto* use = prompt->findChild<QPushButton*>("stitchExperimentCloseUse");
    correct_state = cancel && use && prompt->defaultButton() == cancel && use->isEnabled() == expect_use_enabled;
    if (auto* button = prompt->findChild<QPushButton*>(choice))
      button->click();
    else
      prompt->reject();
  });
  dialog.close();
  require(saw_guard && correct_state, "Close guard must default to Cancel and enforce selected-candidate readiness");
}

// The main window imports a recording by linking to it where it is, so a game
// it filled holds links under _hockeymon/hstream-ui/<role>/. Add queues such a
// game's candidates; the same link from anywhere else in private state is not
// an import, and its refusal names the video and offers no batch.
void exercise_imported_recordings(const QString& root) {
  const QString recordings = root + "/imported-recordings";
  write(recordings + "/left.mp4", "left");
  write(recordings + "/right.mp4", "right");
  const QString right = "_hockeymon/hstream-ui/right/right.mp4";
  const auto imported_game = [&](const QString& name, const QString& left) {
    const QString game = root + "/" + name;
    write(
        game + "/_hockeymon/config.yaml",
        QString("game:\n  videos:\n    left: [%1]\n    right: [%2]\n").arg(left, right).toUtf8());
    for (const QString& alias : {left, right}) {
      require(QDir().mkpath(QFileInfo(game + "/" + alias).absolutePath()), "Cannot create an imported role directory");
      require(
          QFile::link(recordings + "/" + QFileInfo(alias).fileName(), game + "/" + alias),
          "Cannot link an imported recording");
    }
    return game;
  };
  const auto open = [&](const QString& game) {
    auto dialog = std::make_unique<StitchingExperimentDialog>(
        game,
        "/bin/false",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        100,
        1,
        "00:00:00");
    dialog->show();
    widget<QCheckBox>(*dialog, "stitchExperimentPreferPlayerFrames")->setChecked(false);
    return dialog;
  };
  {
    const QString left = "_hockeymon/hstream-ui/left/left.mp4";
    const QString game = imported_game("imported-recordings-game", left);
    const auto dialog = open(game);
    auto* status = widget<QLabel>(*dialog, "stitchExperimentStatus");
    auto* table = widget<QTableWidget>(*dialog, "stitchExperimentCandidates");
    const auto queued = [&] {
      const auto* state = table->rowCount() == 1 ? table->item(0, 5) : nullptr;
      return state && state->text() == "Queued" &&
          widget<QLineEdit>(*dialog, "stitchExperimentControlPoints")->isEnabled() &&
          widget<QPushButton>(*dialog, "startStitchExperimentBatchButton")->isEnabled();
    };
    widget<QPushButton>(*dialog, "addStitchExperimentsToBatchButton")->click();
    // A refusal says why in the status line; either outcome ends the wait.
    wait_until([&] { return queued() || status->text().startsWith("Could not persist the queued candidates"); }, 30000);
    // HSTREAM_TEST_SCREENSHOT_DIR keeps a picture of the dialog as Add left it.
    if (const QString pictures = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR"); !pictures.isEmpty()) {
      QCoreApplication::processEvents();
      require(
          dialog->grab().save(pictures + "/stitch-imported-recordings.png"), "Cannot keep the imported game's picture");
    }
    if (!queued())
      std::cerr << status->text().toStdString() << '\n';
    require(queued(), "Add must queue a candidate of recordings the main window imported and offer its batch");
    const auto store = OpenStitchingExperimentStore(game.toStdString());
    require(store.ok(), "Cannot open the imported game's experiment store");
    const auto saved = LoadStitchingExperimentStore(*store);
    require(saved.ok() && saved->experiments.size() == 1, "The imported game's candidate must persist");
    const auto candidate = saved->experiments[0].workspace.game_directory;
    for (const QString& alias : {left, right}) {
      require(
          std::filesystem::read_symlink(candidate / alias.toStdString()) ==
              std::filesystem::canonical((recordings + "/" + QFileInfo(alias).fileName()).toStdString()),
          "A queued candidate must link to the imported recording itself");
    }
    dialog->reject();
    require(wait_until([&] { return !dialog->isVisible(); }, 1000), "The imported game's dialog did not close");
  }
  {
    const QString game = imported_game("linked-elsewhere-game", "_hockeymon/inputs/left.mp4");
    const auto dialog = open(game);
    auto* status = widget<QLabel>(*dialog, "stitchExperimentStatus");
    // A refused Add leaves the editor as it is; the status line says why.
    widget<QPushButton>(*dialog, "addStitchExperimentsToBatchButton")->click();
    require(
        wait_until([&] { return status->text().startsWith("Could not persist the queued candidates"); }, 30000),
        "A refused Add must report that nothing was queued");
    require(
        status->text().contains("must be inside the selected game: _hockeymon/inputs/left.mp4") &&
            !widget<QPushButton>(*dialog, "startStitchExperimentBatchButton")->isEnabled(),
        "A link out of the game that the import did not make must be refused by name, with no batch offered");
    const auto store = OpenStitchingExperimentStore(game.toStdString());
    require(store.ok(), "Cannot open the refused game's experiment store");
    const auto saved = LoadStitchingExperimentStore(*store);
    require(saved.ok() && saved->experiments.empty(), "A refused game must persist no candidate");
    dialog->reject();
    require(wait_until([&] { return !dialog->isVisible(); }, 1000), "The refused game's dialog did not close");
  }
}

void exercise_queued_reopen(const QString& game, const QString& root) {
  const auto environment = QProcessEnvironment::systemEnvironment();
  {
    StitchingExperimentDialog queued(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    queued.show();
    widget<QLineEdit>(queued, "stitchExperimentControlPoints")->setText("100,150");
    widget<QCheckBox>(queued, "stitchExperimentPreferPlayerFrames")->setChecked(true);
    add_options(queued);
    require(
        widget<QTableWidget>(queued, "stitchExperimentCandidates")->rowCount() == 3,
        "Queued persistence fixture must contain one baseline and two Players rows");
    queued.reject();
    require(wait_until([&] { return !queued.isVisible(); }, 1000), "Queued history did not close");
  }
  {
    StitchingExperimentDialog reopened(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 200, 2, "00:00:00");
    reopened.show();
    auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
    require(
        table->rowCount() == 3 && table->item(0, 5)->text() == "Queued" && table->item(2, 5)->text() == "Queued",
        "Unstarted rows and settings must survive closing the dialog");
    widget<QCheckBox>(reopened, "stitchExperimentPreferPlayerFrames")->setChecked(false);
    add_options(reopened);
    require(
        table->rowCount() == 4 && table->item(3, 0)->text().startsWith("Players"),
        "An unchecked option must share the restored queue's count owner across sessions");
    reopened.reject();
    require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Extended queued history did not close");
  }
  {
    auto recording_environment = environment;
    recording_environment.insert("HSTREAM_TEST_ARGUMENTS", root + "/queued-reopen-arguments.txt");
    StitchingExperimentDialog restored(
        game,
        root + "/record-runner.sh",
        root,
        root + "/_hockeymon/config.yaml",
        recording_environment,
        200,
        2,
        "00:00:00");
    restored.show();
    auto* table = widget<QTableWidget>(restored, "stitchExperimentCandidates");
    require(table->rowCount() == 4, "Every queued row must reappear after another reopen");
    widget<QPushButton>(restored, "startStitchExperimentBatchButton")->click();
    require(
        wait_until(
            [&] { return widget<QLabel>(restored, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
            10000),
        "Restored queued dependencies did not complete their failed bootstrap");
    require(
        table->item(0, 5)->text().contains("RMS is too large") &&
            table->item(1, 5)->text().contains("baseline calibration failed") &&
            table->item(3, 5)->text().contains("shared frame selection") &&
            table->item(3, 5)->text().contains("RMS is too large") &&
            table->item(3, 5)->toolTip() == table->item(3, 5)->text(),
        "Restored cross-session dependencies must fail closed when their baseline fails");
    restored.reject();
    require(wait_until([&] { return !restored.isVisible(); }, 1000), "Completed restored queue did not close");
  }
}

void exercise_restart_remaining_failures(const QString& game, const QString& root) {
  const QString calls = game + "/restart-calls";
  const QString runner = game + "/restart-runner";
  write(runner, "#!/bin/sh\nprintf 'RUN\\n' >> \"$HSTREAM_RESTART_CALLS\"\nexit 13\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare restart runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_RESTART_CALLS", calls);
  {
    StitchingExperimentDialog dialog(
        game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    dialog.show();
    widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(false);
    widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100,150,200");
    add_options(dialog);
    auto* start = widget<QPushButton>(dialog, "startStitchExperimentBatchButton");
    auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
    start->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000),
        "Initial failure batch stalled");
    require(read(calls).count("RUN\n") == 3 && start->isEnabled(), "Start must allow failed rows to retry");
    const auto screenshot = qEnvironmentVariable("HSTREAM_BATCH_RESTART_SCREENSHOT");
    if (!screenshot.isEmpty())
      require(dialog.grab().save(screenshot), "Cannot save batch restart screenshot");
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    table->selectRow(1);
    widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton")->click();
    require(table->rowCount() == 2, "Removed failure stayed in the batch");
    start->click();
    require(wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000), "Restarted batch stalled");
    require(read(calls).count("RUN\n") == 5, "Restart did not run exactly the retained failures once");
    dialog.reject();
    require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Restart dialog did not close");
  }
  StitchingExperimentDialog reopened(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  reopened.show();
  auto* start = widget<QPushButton>(reopened, "startStitchExperimentBatchButton");
  require(start->isEnabled(), "Retained failures cannot restart after reopening");
  start->click();
  require(
      wait_until(
          [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
          10000),
      "Reopened restart stalled");
  require(read(calls).count("RUN\n") == 7, "Reopened restart lost or duplicated candidates");
  reopened.reject();
  require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Reopened restart did not close");
}

void exercise_preparation_failure(const QString& game, const QString& root) {
  auto environment = QProcessEnvironment::systemEnvironment();
  const QString arguments = root + "/partial-preparation-arguments.txt";
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  require(QFile::rename(game + "/right.mp4", game + "/right.offline"), "Cannot interrupt baseline source preparation");
  {
    StitchingExperimentDialog dialog(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    dialog.show();
    widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(true);
    widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100,150");
    widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")->click();
    require(
        wait_until(
            [&] {
              return widget<QLabel>(dialog, "stitchExperimentStatus")
                  ->text()
                  .startsWith("Could not persist the queued candidates:");
            },
            30000),
        "Baseline preparation failure did not finish");
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    require(
        table->rowCount() == 3 && table->item(1, 5)->text().contains("earlier queued workspace") &&
            table->item(2, 5)->text().contains("earlier queued workspace"),
        "A failed baseline preparation must stop both its Players owner and dependent solve");
    require(
        !widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->isEnabled(),
        "A partially prepared queue cannot start");
    table->selectRow(0);
    auto* remove = widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton");
    require(remove->isEnabled(), "Failure before workspace creation must still be removable");
    remove->click();
    require(table->rowCount() == 0, "Removing an unprepared baseline must remove all dependent rows");
    dialog.reject();
    require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Failed preparation dialog did not close");
  }
  require(QFile::rename(game + "/right.offline", game + "/right.mp4"), "Cannot restore failed baseline source");
  StitchingExperimentDialog reopened(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  reopened.show();
  require(
      widget<QTableWidget>(reopened, "stitchExperimentCandidates")->rowCount() == 0 &&
          !widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->isEnabled() && !QFile::exists(arguments),
      "Reopening partial preparation must never run orphan Players candidates as ordinary solves");
  reopened.reject();
}

hm::stitching::PlayerFrameSelectionPlan selected_plan_fixture(const QString& game, YAML::Node& config) {
  using namespace hm::stitching;
  config["game"]["stitching"]["frame_offsets"]["left"] = 0;
  config["game"]["stitching"]["frame_offsets"]["right"] = 0;
  config["stitching"]["stitch_frame_time"] = "00:00:00.000";
  const auto context = player_frame_source_context(config, 0);
  require(context.ok(), "Saved-plan source context failed");
  PlayerFrameSelectionPlan plan;
  plan.settings.frame_count = 2;
  plan.context = {
      {"source_context", *context},
      {"baseline_generation", "fixture"},
      {"output_generation", "fixture"},
      {"detector_identity", "fixture"},
      {"rink_mask_sha256", "fixture"},
      {"rink_mask_revision", "fixture"},
      {"fieldmask_settings", "fixture"},
      {"output_rotation_degrees", "0"},
      {"decode_anchor_ns", "0"}};
  for (const char* camera : {"left.mp4", "right.mp4"}) {
    auto binding = BindPlayerFrameSource((game + "/" + camera).toStdString());
    require(binding.ok(), "Saved-plan source binding failed");
    plan.sources.push_back(*binding);
  }
  for (uint64_t i = 0; i < 2; ++i) {
    PlayerFrameObservation frame;
    frame.pair.timeline_pts_ns = i * kPlayerFrameSecond;
    for (size_t camera = 0; camera < 2; ++camera)
      frame.pair.cameras[camera] = {plan.sources[camera].path, i * kPlayerFrameSecond};
    frame.eligible_people = 1;
    frame.coverage = {5};
    frame.size_band_counts = {1, 0, 0};
    frame.quality = 1;
    plan.selected.push_back(frame);
  }
  auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  require(fingerprint.ok(), "Saved-plan fingerprint failed");
  plan.fingerprint = *fingerprint;
  return plan;
}

void exercise_match_save_retry(const QString& game, const QString& root) {
  using namespace hm::stitching;
  YAML::Node config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  auto plan = selected_plan_fixture(game, config);
  config["stitching"]["control_point_matcher"] = "superpoint-lightglue";
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  auto calibration = config["hstream_ui"]["stitching_calibration"];
  calibration["invalidation_id"] = "match-save-retry-main";
  calibration["status"] = "complete";
  calibration["control_points"] = 100;
  calibration["frame_count"] = 2;
  CalibrationMatchSet automatic;
  automatic.selection_fingerprint = plan.fingerprint;
  const auto context = CalibrationMatchSourceContext(config, game.toStdString());
  require(context.ok(), "Cannot identify retry fixture media");
  automatic.source_context = *context;
  std::vector<std::array<std::filesystem::path, 2>> inputs;
  for (size_t pair = 0; pair < 2; ++pair) {
    CalibrationMatchFrame frame;
    for (size_t camera = 0; camera < 2; ++camera) {
      frame.images[camera] = (game + QString("/retry-%1-%2.png").arg(pair).arg(camera)).toStdString();
      frame.sizes[camera] = {80, 60};
      frame.source_paths[camera] = plan.sources[camera].path;
      frame.source_seconds[camera] = double(pair);
      require(
          cv::imwrite(frame.images[camera].string(), cv::Mat(60, 80, CV_8UC3, cv::Scalar(40, 80, 120))),
          "Cannot write retry fixture camera image");
    }
    for (int point = 0; point < 12; ++point)
      frame.matches.push_back({{float(10 + point), 20}, {float(12 + point), 22}, 0.9f});
    inputs.push_back(frame.images);
    automatic.frames.push_back(std::move(frame));
  }
  require(PublishPlayerFrameInputs(game.toStdString(), plan, inputs).ok(), "Cannot retain retry fixture inputs");
  const auto snapshot = PublishCalibrationMatches(game.toStdString(), automatic);
  require(snapshot.ok(), "Cannot retain retry fixture matches");
  calibration["match_snapshot"] = *snapshot;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  const QString runner = root + "/match-retry-runner.sh";
  const QString marker = root + "/match-retry-runner-started";
  write(runner, "#!/bin/sh\nprintf started > \"$HSTREAM_MATCH_RETRY_MARKER\"\nexit 13\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot make retry fixture runner executable");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_MATCH_RETRY_MARKER", marker);
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/match-retry-output");
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  dialog.show();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(table->rowCount() == 1, "Retry fixture must expose its main calibration");
  add_options(dialog);
  {
    // Remove a row ahead of the edited candidate, then queue an unrelated row
    // in the other dialog while this editor still has the older table order.
    StitchingExperimentDialog other(
        game, runner, root, root + "/_hockeymon/config.yaml", environment, 350, 2, "00:00:00");
    auto* other_table = widget<QTableWidget>(other, "stitchExperimentCandidates");
    other_table->selectRow(1);
    widget<QPushButton>(other, "removeStitchExperimentFromBatchButton")->click();
    require(other_table->rowCount() == 1, "Could not remove the earlier queue row");
    add_options(other);
    require(other_table->rowCount() == 2 && other_table->item(1, 1)->text() == "350", "Cannot queue unrelated solve");
  }
  table->selectRow(0);
  bool finished = false;
  std::string failure;
  QTimer interactions;
  interactions.setInterval(10);
  QObject::connect(&interactions, &QTimer::timeout, &dialog, [&] {
    if (auto* inspector = dialog.findChild<QDialog*>("stitchExperimentFrameInspector")) {
      if (auto* edit = inspector->findChild<QPushButton*>("stitchExperimentEditMatches"))
        edit->click();
      return;
    }
    auto* found = dialog.findChild<QDialog*>("matchEditorDialog");
    if (!found)
      return;
    interactions.stop();
    QPointer<MatchEditorDialog> editor(static_cast<MatchEditorDialog*>(found));
    try {
      auto* selection = editor->findChild<QComboBox*>("matchEditorSelection");
      auto* coordinate = editor->findChild<QDoubleSpinBox*>("matchEditorCoordinate0");
      auto* save = editor->findChild<QPushButton*>("matchEditorSave");
      auto* undo = editor->findChild<QPushButton*>("matchEditorUndo");
      auto* redo = editor->findChild<QPushButton*>("matchEditorRedo");
      auto* status = editor->findChild<QLabel*>("matchEditorStatus");
      require(selection && coordinate && save && undo && redo && status, "Retry editor controls are unavailable");
      selection->setCurrentIndex(0);
      coordinate->setValue(17.25);
      require(editor->editedSet().frames[0].matches[0].left.x == 17.25f, "Retry fixture must change an endpoint");
      require(QFile::rename(game + "/left.mp4", game + "/left.mp4.hidden"), "Cannot hide retry source media");
      save->click();
      require(editor && editor->isVisible() && !save->isEnabled(), "Editor must remain open while saving");
      require(wait_until([&] { return !editor || save->isEnabled(); }, 30000), "Failed save did not finish");
      require(QFile::rename(game + "/left.mp4.hidden", game + "/left.mp4"), "Cannot restore retry source media");
      require(editor && editor->isVisible(), "Failed save must retain the same open editor");
      require(
          editor->editedSet().frames[0].matches[0].left.x == 17.25f && undo->isEnabled() &&
              (status->text().contains("NOT_FOUND") || status->text().contains("FAILED_PRECONDITION")),
          "Failed save must preserve edited points, history, and a visible error");
      require(table->rowCount() == 2 && !QFile::exists(marker), "Failed save must not publish or run a candidate");
      undo->click();
      require(editor->editedSet().frames[0].matches[0].left.x == 10.0f, "Undo history must survive failed saving");
      redo->click();
      require(editor->editedSet().frames[0].matches[0].left.x == 17.25f, "Redo must recover the unsaved endpoint");
      save->click();
      require(
          wait_until([&] { return !editor || !editor->isVisible(); }, 30000), "Successful retry did not close editor");
      require(table->rowCount() == 3, "Starting the edited solve must refresh the shared queue");
      const auto store = OpenStitchingExperimentStore(game.toStdString());
      require(store.ok(), "Cannot inspect retry catalog");
      const auto catalog = LoadStitchingExperimentStore(*store);
      require(
          catalog.ok() && catalog->experiments.size() == 2 && catalog->experiments.front().state == "queued",
          "Starting the edited candidate must preserve the unrelated queued solve");
      const auto& workspace = catalog->experiments.back().workspace;
      require(workspace.settings.manual_control_points.has_value(), "Retry candidate must retain manual identity");
      const auto saved = LoadCalibrationMatches(workspace.game_directory, *workspace.settings.manual_control_points);
      require(
          saved.ok() && saved->frames[0].matches[0].left.x == 17.25f && saved->automatic_fingerprint == *snapshot,
          "Successful retry must persist the original unsaved endpoint and automatic provenance");
    } catch (const std::exception& error) {
      failure = error.what();
      if (editor)
        editor->done(QDialog::Rejected);
    }
    finished = true;
  });
  interactions.start();
  widget<QPushButton>(dialog, "inspectStitchExperimentFramesButton")->click();
  require(wait_until([&] { return finished; }, 30000), "Retry editor interaction did not finish");
  if (!failure.empty())
    throw std::runtime_error(failure);
  require(wait_until([&] { return QFile::exists(marker); }, 30000), "Successful save did not start recalibration");
  require(
      wait_until([&] { return widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->isEnabled(); }, 30000),
      "Retry fixture runner did not finish");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot inspect the finished match retry");
  const auto final = LoadStitchingExperimentStore(*store);
  require(
      final.ok() && final->experiments.size() == 2 && final->experiments.front().state == "queued" &&
          final->experiments.back().state == "failed" &&
          final->experiments.back().workspace.settings.manual_control_points,
      "Only the edited solve may run after its original table position changes");
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Retry dialog did not close after its runner stopped");
}

struct QueuedOwnerFixture {
  StitchingExperimentStore store;
  StoredStitchingExperiment baseline;
  StoredStitchingExperiment owner;
};

QueuedOwnerFixture queued_owner_fixture(const QString& game, const QString& root) {
  {
    StitchingExperimentDialog queued(
        game,
        root + "/record-runner.sh",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        100,
        2,
        "00:00:00");
    queued.show();
    widget<QCheckBox>(queued, "stitchExperimentPreferPlayerFrames")->setChecked(true);
    add_options(queued);
    queued.reject();
    require(wait_until([&] { return !queued.isVisible(); }, 1000), "Owner fixture queue did not close");
  }
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open owner fixture store");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok() && catalog->experiments.size() == 2, "Owner fixture must contain baseline and owner");
  QueuedOwnerFixture fixture{*store, catalog->experiments[0], catalog->experiments[1]};
  // Reopening deliberately defers artifact validation until Play/Use. Neither
  // regression reaches those paths or needs a GPU-generated panorama.
  fixture.baseline.state = "complete";
  fixture.baseline.artifact_generation_id = "completed-baseline-fixture";
  require(SaveStitchingExperiment(fixture.store, fixture.baseline).ok(), "Cannot complete baseline fixture");
  return fixture;
}

void exercise_baseline_retry(const QString& game, const QString& root, const std::string& change) {
  auto fixture = queued_owner_fixture(game, root);
  fixture.owner.state = "failed";
  fixture.owner.failure = "Cancelled before a frame selection was frozen";
  require(SaveStitchingExperiment(fixture.store, fixture.owner).ok(), "Cannot retain failed selection fixture");
  if (change == "unchanged") {
    // The unchanged reuse path persists its existing baseline again. Exercise
    // a queued baseline so the fixture does not need panorama artifacts.
    fixture.baseline.state = "queued";
    require(SaveStitchingExperiment(fixture.store, fixture.baseline).ok(), "Cannot queue reusable baseline fixture");
  }
  QString reference = "00:00:00";
  if (change == "reference") {
    reference = "00:00:10";
  } else if (change == "source") {
    auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
    config["stitching"]["camera_fov"]["horizontal_fov"] = 126.5;
    config["game"]["stitching"]["frame_offsets"]["left"] = 0;
    config["game"]["stitching"]["frame_offsets"]["right"] = 5;
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  } else if (change == "legacy") {
    const QString path = QString::fromStdString((fixture.store.directory / "index.yaml").string());
    auto catalog = YAML::Load(read(path).toStdString());
    for (auto row : catalog["experiments"])
      row.remove("source_config_revision");
    write(path, QByteArray::fromStdString(YAML::Dump(catalog)));
  }
  StitchingExperimentDialog reopened(
      game,
      root + "/record-runner.sh",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      150,
      2,
      reference);
  reopened.show();
  add_options(reopened);
  auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  const bool fresh_baseline = change != "unchanged";
  const auto catalog = LoadStitchingExperimentStore(fixture.store);
  if (!catalog.ok() || catalog->experiments.size() != (fresh_baseline ? 4 : 3))
    std::cerr << "Baseline retry " << change << ": "
              << widget<QLabel>(reopened, "stitchExperimentStatus")->text().toStdString() << '\n';
  require(
      catalog.ok() && catalog->experiments.size() == (fresh_baseline ? 4 : 3) &&
          table->rowCount() == static_cast<int>(catalog->experiments.size()),
      "A retry must reuse only a baseline with the same source snapshot and reference");
  const auto& owner = catalog->experiments.back();
  const auto& baseline = catalog->experiments[fresh_baseline ? 2 : 0];
  require(
      owner.baseline_workspace_key ==
              baseline.workspace.game_directory.lexically_relative(fixture.store.directory).generic_string() &&
          owner.source_config_revision == baseline.source_config_revision &&
          owner.source_config_revision ==
              QCryptographicHash::hash(read(game + "/_hockeymon/config.yaml"), QCryptographicHash::Sha256)
                  .toHex()
                  .toStdString() &&
          baseline.workspace.settings.stitch_frame_time == reference.toStdString(),
      "A retry's selection owner must bind the compatible baseline and actual source revision");
  if (change == "source") {
    for (const auto* row : {&baseline, &owner}) {
      const auto config = YAML::LoadFile((row->workspace.game_directory / "_hockeymon/config.yaml").string());
      require(
          config["stitching"]["camera_fov"]["horizontal_fov"].as<double>() == 126.5 &&
              config["game"]["stitching"]["frame_offsets"]["right"].as<double>() == 5,
          "A retried baseline and candidate must retain corrected camera and synchronization settings");
    }
  }
  auto* start = widget<QPushButton>(reopened, "startStitchExperimentBatchButton");
  start->click();
  require(
      wait_until(
          [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
          10000),
      "Retried and newly queued selection owners blocked the batch before execution");
  if (fresh_baseline)
    answer_close_guard(reopened, "stitchExperimentCloseDiscard", false);
  else
    reopened.reject();
  require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Baseline retry fixture did not close");
}

void exercise_queued_source_change(const QString& game, const QString& root, bool during_copy) {
  const auto environment = QProcessEnvironment::systemEnvironment();
  {
    StitchingExperimentDialog queued(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    queued.show();
    add_options(queued);
    queued.reject();
    require(wait_until([&] { return !queued.isVisible(); }, 1000), "Source-change fixture queue did not close");
  }
  auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  config["stitching"]["camera_fov"]["horizontal_fov"] = 126.5;
  config["game"]["stitching"]["frame_offsets"]["left"] = 0;
  config["game"]["stitching"]["frame_offsets"]["right"] = 5;
  const QByteArray changed = QByteArray::fromStdString(YAML::Dump(config));
  if (!during_copy)
    write(game + "/_hockeymon/config.yaml", changed);
  StitchingExperimentDialog reopened(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 150, 2, "00:00:00");
  reopened.show();
  auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(reopened, "stitchExperimentStatus");
  bool changed_during_copy = false;
  if (during_copy) {
    QObject::connect(table, &QTableWidget::itemChanged, &reopened, [&](QTableWidgetItem* item) {
      if (!changed_during_copy && item->row() == 2 && item->column() == 5 && item->text() == "Queued") {
        changed_during_copy = true;
        write(game + "/_hockeymon/config.yaml", changed);
      }
    });
  }
  widget<QPushButton>(reopened, "addStitchExperimentsToBatchButton")->click();
  const bool source_change_rejected = wait_until(
      [&] {
        return during_copy ? status->text().startsWith("Could not persist the queued candidates:")
                           : status->text().contains("different or unverified source settings");
      },
      10000);
  if (!source_change_rejected)
    std::cerr << "Queued source change (during copy=" << during_copy << ", copied=" << changed_during_copy
              << ", rows=" << table->rowCount() << "): " << status->text().toStdString() << '\n';
  require(source_change_rejected, "Changed source settings must fail clearly before joining an unfinished selection");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot inspect source-change fixture store");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(
      catalog.ok() && catalog->experiments.size() == 2 &&
          (!during_copy || (changed_during_copy && table->item(2, 5)->text().contains("configuration changed"))),
      "A rejected addition must preserve the saved queue without claiming different source inputs");
  if (during_copy) {
    table->selectRow(2);
    widget<QPushButton>(reopened, "removeStitchExperimentFromBatchButton")->click();
  }
  require(
      table->rowCount() == 2 && widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->isEnabled(),
      "Removing a rejected addition must leave the saved queue runnable");
  reopened.reject();
  require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Rejected source-change addition did not close");
}

void exercise_pre_run_cancellation(const QString& game, const QString& root) {
  const auto fixture = queued_owner_fixture(game, root);
  const QString arguments = game + "/runner-arguments.txt";
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  StitchingExperimentDialog dialog(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  dialog.show();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* cancel = widget<QPushButton>(dialog, "cancelStitchExperimentsButton");
  bool cancelled_preparation = false;
  QObject::connect(table, &QTableWidget::itemChanged, &dialog, [&](QTableWidgetItem* item) {
    if (item->row() == 1 && item->column() == 5 && item->text() == "Preparing saved frames…") {
      cancelled_preparation = cancel->isEnabled();
      cancel->click();
    }
  });
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  require(
      wait_until(
          [&] { return widget<QLabel>(dialog, "stitchExperimentStatus")->text().startsWith("Batch cancelled."); },
          10000),
      "Owner preparation cancellation did not finish");
  require(
      cancelled_preparation && table->item(1, 5)->text() == "Cancelled" && !QFile::exists(arguments),
      "Cancellation must happen during saved-frame preparation before any runner starts");
  const auto replacement = ReserveStitchingExperimentFrameCount(
      fixture.store, 2, 0, fixture.baseline.workspace, "replacement-after-preparation-cancel");
  require(
      replacement.ok() && !replacement->has_value(), "A cancelled preparing owner must release its count reservation");
  require(
      ReleaseStitchingExperimentFrameCount(
          fixture.store, 2, fixture.baseline.workspace, "replacement-after-preparation-cancel")
          .ok(),
      "Cannot release replacement test reservation");
  table->selectRow(1);
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Cancelled preparation dialog did not close");
}

void exercise_unexpected_pre_run_selection(const QString& game, const QString& root) {
  const auto fixture = queued_owner_fixture(game, root);
  const QString arguments = game + "/runner-arguments.txt";
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  StitchingExperimentDialog dialog(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 200, 2, "00:00:00");
  dialog.show();
  // Model main acquiring a selection between Add's initial fingerprint query
  // and workspace creation, leaving the queued index unaware of that plan.
  const QString path =
      QString::fromStdString((fixture.owner.workspace.game_directory / "_hockeymon/config.yaml").string());
  YAML::Node config = YAML::Load(read(path).toStdString());
  const auto plan = selected_plan_fixture(game, config);
  config["stitching"]["calibration_frame_selection"] = hm::stitching::PlayerFrameSelectionPlanYaml(plan);
  write(path, QByteArray::fromStdString(YAML::Dump(config)));
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000),
      "Unexpected saved selection preparation did not finish");
  require(
      table->item(1, 5)->text().contains("Unavailable") && !QFile::exists(arguments),
      "Unexpected saved frames must fail closed before launching a runner");
  const auto conflicting = ReserveStitchingExperimentFrameCount(
      fixture.store, 2, 0, fixture.baseline.workspace, "unexpected-plan-conflicting-reservation");
  require(!conflicting.ok(), "Unexpected saved frames must retain their count reservation");
  add_options(dialog);
  require(
      table->rowCount() == 2 && status->text().contains("unavailable") &&
          !widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->isEnabled(),
      "The same dialog must not queue a replacement scan after discovering unexpected frozen frames");
  table->selectRow(1);
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Unexpected-plan dialog did not close");
}

void exercise_frozen_selection_recovery(const QString& game, const QString& root, const std::string& scenario) {
  using namespace hm::stitching;
  const QByteArray main_config = read(game + "/_hockeymon/config.yaml");
  auto fixture = queued_owner_fixture(game, root);
  write(game + "/_hockeymon/panorama.tif", "retained-main-panorama");
  auto& owner = fixture.owner;
  owner.reservation_token = "frozen-selection-recovery-reservation";
  owner.state = scenario == "failed" ? "failed" : "scan";
  // No Linux process can use this session ID (above pid_max). A missing PID
  // with a nonempty token is deliberately unconfirmed in the other scenario.
  owner.process_session_id = scenario == "unconfirmed" || scenario == "failed" ? 0 : 2147483647;
  owner.process_token = scenario == "failed" ? "" : "frozen-selection-recovery-process";
  require(SaveStitchingExperiment(fixture.store, owner).ok(), "Cannot persist interrupted scan owner");
  const auto reserved =
      ReserveStitchingExperimentFrameCount(fixture.store, 2, 0, owner.workspace, owner.reservation_token);
  require(reserved.ok() && !reserved->has_value(), "Cannot reserve interrupted scan count");
  const QString config_path =
      QString::fromStdString((owner.workspace.game_directory / "_hockeymon/config.yaml").string());
  YAML::Node config = YAML::Load(read(config_path).toStdString());
  const auto plan = selected_plan_fixture(game, config);
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  if (scenario == "corrupt")
    config["stitching"]["calibration_frame_selection"]["fingerprint"] = std::string(64, '0');
  write(
      config_path,
      scenario == "malformed" ? QByteArray("[invalid YAML") : QByteArray::fromStdString(YAML::Dump(config)));

  const QString arguments = game + "/runner-arguments.txt";
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  StitchingExperimentDialog reopened(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 200, 2, "00:00:00");
  reopened.show();
  auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(reopened, "stitchExperimentStatus");
  require(table->rowCount() == 2, "Interrupted scan history must survive reopening");
  const auto recovered = LoadStitchingExperimentStore(fixture.store);
  require(recovered.ok(), "Cannot inspect recovered count owner");
  if (scenario == "corrupt" || scenario == "malformed" || scenario == "unconfirmed") {
    require(
        table->item(1, 5)->text().contains("Unavailable") && recovered->selected_by_count.empty() &&
            recovered->experiments[1].selection_fingerprint.empty() &&
            table->item(1, 6)->text() == "Player-rich (unavailable)",
        "Malformed plans and unconfirmed processes must remain unavailable without publishing a selection");
    const auto conflicting = ReserveStitchingExperimentFrameCount(
        fixture.store, 2, 0, fixture.baseline.workspace, "conflicting-recovery-reservation");
    require(!conflicting.ok(), "Failed recovery must retain its count reservation");
    add_options(reopened);
    require(
        table->rowCount() == 2 && status->text().contains("unavailable") &&
            !widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->isEnabled() &&
            !QFile::exists(arguments),
        "An unavailable count must not silently queue a replacement baseline or scan");
    require(
        scenario == "unconfirmed"
            ? recovered->experiments[1].state == "scan" && !recovered->experiments[1].process_token.empty()
            : recovered->experiments[1].state == "failed" && recovered->experiments[1].process_session_id == 0 &&
                recovered->experiments[1].process_token.empty(),
        "Only confirmed-dead process intent may be cleared independently of corrupt selection metadata");
    discard_experiments(reopened);
    require(
        read(game + "/_hockeymon/config.yaml") == main_config &&
            read(game + "/_hockeymon/panorama.tif") == "retained-main-panorama" && read(game + "/left.mp4") == "left" &&
            read(game + "/right.mp4") == "right",
        "Explicit experiment discard must preserve Main configuration, calibration and source media");
    if (scenario != "unconfirmed") {
      require(
          table->rowCount() == 0 && status->text().startsWith("Experiment history and caches deleted.") &&
              !QDir(QString::fromStdString(owner.workspace.game_directory.string())).exists(),
          "Confirmed-dead corrupt selection history must remain explicitly discardable");
      reopened.reject();
      require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Discarded corrupt history did not close");
      return;
    }
    require(
        table->rowCount() == 2 && status->text().startsWith("Could not discard experiments:") &&
            QDir(QString::fromStdString(owner.workspace.game_directory.string())).exists(),
        "Unconfirmed process ownership must still prevent explicit discard");
  } else {
    require(
        recovered->experiments[1].state == "frozen" &&
            recovered->experiments[1].selection_fingerprint == plan.fingerprint &&
            recovered->experiments[1].process_session_id == 0 && recovered->experiments[1].process_token.empty() &&
            recovered->selected_by_count.at(2) ==
                owner.workspace.game_directory.lexically_relative(fixture.store.directory).generic_string(),
        "Stopped config publication must atomically recover the exact frozen count owner");
    table->selectRow(1);
    require(
        widget<QPushButton>(reopened, "inspectStitchExperimentFramesButton")->isEnabled(),
        "A recovered selection must remain inspectable");
    add_options(reopened);
    require(
        table->rowCount() == 3 && table->item(2, 0)->text().startsWith("Players"),
        "An unchecked same-count option must reuse recovered frames without another baseline");
    widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000),
        "Recovered-frame solve did not finish");
    const auto completed = LoadStitchingExperimentStore(fixture.store);
    require(
        completed.ok() && completed->experiments.size() == 3 &&
            completed->experiments.back().selection_fingerprint == plan.fingerprint &&
            table->item(2, 5)->text().contains("RMS is too large") &&
            !read(arguments).contains("--force-reconfigure") &&
            !read(arguments).contains("--stitching-player-scan-output"),
        "Recovered exact frames must reach one direct solve without a baseline or player scan");
  }
  table->selectRow(1);
  answer_close_guard(reopened, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Recovery dialog did not close");
}

void exercise_actual_workspace_selection(const QString& game, const QString& root, bool player_group) {
  using namespace hm::stitching;
  const QByteArray original = read(game + "/_hockeymon/config.yaml");
  YAML::Node selected_config = YAML::Load(original.toStdString());
  const auto plan = selected_plan_fixture(game, selected_config);
  selected_config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  const QString arguments = game + "/runner-arguments.txt";
  const QString runner = game + "/record-all-runs.sh";
  write(
      runner,
      "#!/bin/sh\nprintf '%s\\n' RUN \"$@\" >> \"$HSTREAM_TEST_ARGUMENTS\"\n"
      "printf '%s\\n' 'FAILED_PRECONDITION: Player overlap mapping canvas mismatch'\nexit 13\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot make snapshot runner executable");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  dialog.show();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  bool published_between_lookup_and_copy = false;
  QObject::connect(table, &QTableWidget::itemChanged, &dialog, [&](QTableWidgetItem* item) {
    if (!published_between_lookup_and_copy && item->row() == 0 && item->column() == 5 && item->text() == "Queued") {
      published_between_lookup_and_copy = true;
      write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(selected_config)));
    }
  });
  widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(player_group);
  if (player_group) {
    widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100,150");
  }
  add_options(dialog);
  const int initial_count = player_group ? 3 : 1;
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open actual-snapshot store");
  const auto copied = LoadStitchingExperimentStore(*store);
  require(
      published_between_lookup_and_copy && copied.ok() &&
          copied->experiments.size() == static_cast<std::size_t>(initial_count) && table->rowCount() == initial_count,
      "Snapshot race fixture must publish after Add lookup and before workspace creation");
  for (int row = 0; row < initial_count; ++row) {
    const auto& record = copied->experiments[row];
    const auto actual =
        ReusableStitchingExperimentSelectionFingerprint(record.workspace.game_directory, record.workspace.settings);
    require(
        actual.ok() && *actual == plan.fingerprint && record.saved_selection_fingerprint == plan.fingerprint &&
            record.selection_fingerprint == plan.fingerprint && table->item(row, 0)->text().startsWith("Players") &&
            record.source_config_revision ==
                QCryptographicHash::hash(read(game + "/_hockeymon/config.yaml"), QCryptographicHash::Sha256)
                    .toHex()
                    .toStdString(),
        "Ordinary, baseline and dependent rows must bind both saved fingerprints and their label to the copied plan");
  }
  // Main now requests another count. The copied frame set must still own count
  // two before any solve completes, including another Add in this dialog.
  YAML::Node moved_main = YAML::Load(original.toStdString());
  moved_main["stitching"]["calibration_frame_count"] = 3;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(moved_main)));
  widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(false);
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("200");
  add_options(dialog);
  require(
      table->rowCount() == initial_count + 1 && table->item(initial_count, 0)->text().startsWith("Players"),
      "A later same-count Add must retain the actual copied plan after Main changes counts");
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000),
      "Actual-snapshot batch did not finish");
  const auto completed = LoadStitchingExperimentStore(*store);
  require(
      completed.ok() && completed->experiments.size() == static_cast<std::size_t>(initial_count + 1),
      "Actual-snapshot completed history is missing");
  for (int row = 0; row <= initial_count; ++row)
    require(
        completed->experiments[row].selection_fingerprint == plan.fingerprint &&
            table->item(row, 5)->text().contains("Player overlap mapping canvas mismatch"),
        "Copied inputs must reach every direct solve even when the former baseline fails");
  const QByteArray runs = read(arguments);
  require(
      runs.count("RUN\n") == initial_count + 1 && !runs.contains("--force-reconfigure") &&
          !runs.contains("--stitching-player-scan-output"),
      "Actual-snapshot rows must solve once each without recapturing or scanning frames");
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Actual-snapshot dialog did not close");
}

void exercise_known_selection_copy_race(const QString& game, const QString& root) {
  using namespace hm::stitching;
  const QByteArray original = read(game + "/_hockeymon/config.yaml");
  YAML::Node selected_config = YAML::Load(original.toStdString());
  const auto plan = selected_plan_fixture(game, selected_config);
  selected_config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(selected_config)));
  const QString arguments = game + "/runner-arguments.txt";
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  StitchingExperimentDialog dialog(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  dialog.show();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  bool moved_main = false;
  QObject::connect(table, &QTableWidget::itemChanged, &dialog, [&](QTableWidgetItem* item) {
    if (!moved_main && item->row() == 1 && item->column() == 5 && item->text() == "Queued") {
      moved_main = true;
      YAML::Node replacement = YAML::Load(original.toStdString());
      replacement["stitching"]["calibration_frame_count"] = 3;
      write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(replacement)));
    }
  });
  widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")->click();
  require(
      wait_until(
          [&] {
            return widget<QLabel>(dialog, "stitchExperimentStatus")
                ->text()
                .startsWith("Could not persist the queued candidates:");
          },
          10000),
      "A known selection disappearing during workspace creation must fail explicitly");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open rejected known-selection snapshot");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(
      moved_main && table->rowCount() == 2 && table->item(1, 0)->text().startsWith("Players") &&
          table->item(1, 5)->text().contains("saved frame selection changed") && catalog.ok() &&
          catalog->experiments.empty() &&
          !widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->isEnabled() && !QFile::exists(arguments),
      "A known saved selection cannot silently become an ordinary queued solve after Main changes counts");
  dialog.reject();
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Rejected known-selection snapshot did not close");
}

void exercise_failed_ordinary_selection_recovery(
    const QString& game,
    const QString& root,
    bool remove_recovered = false) {
  using namespace hm::stitching;
  auto environment = QProcessEnvironment::systemEnvironment();
  const QString arguments = game + "/runner-arguments.txt";
  environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
  {
    StitchingExperimentDialog queued(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    queued.show();
    widget<QCheckBox>(queued, "stitchExperimentPreferPlayerFrames")->setChecked(false);
    add_options(queued);
    queued.reject();
    require(wait_until([&] { return !queued.isVisible(); }, 1000), "Ordinary recovery fixture did not close");
  }
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open ordinary recovery fixture");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok() && catalog->experiments.size() == 1, "Ordinary recovery fixture must contain one row");
  auto ordinary = catalog->experiments.front();
  ordinary.state = "failed";
  require(
      ordinary.selection_owner_sequence == 0 && ordinary.selection_fingerprint.empty() &&
          SaveStitchingExperiment(*store, ordinary).ok(),
      "Cannot persist the legacy failed ordinary row");
  const QString path = QString::fromStdString((ordinary.workspace.game_directory / "_hockeymon/config.yaml").string());
  YAML::Node config = YAML::Load(read(path).toStdString());
  const auto plan = selected_plan_fixture(game, config);
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  write(path, QByteArray::fromStdString(YAML::Dump(config)));
  StitchingExperimentDialog reopened(
      game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 200, 2, "00:00:00");
  reopened.show();
  auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  const auto recovered = LoadStitchingExperimentStore(*store);
  require(
      recovered.ok() && recovered->experiments.front().selection_fingerprint == plan.fingerprint &&
          recovered->selected_by_count.at(2) ==
              ordinary.workspace.game_directory.lexically_relative(store->directory).generic_string() &&
          table->rowCount() == 1 && table->item(0, 0)->text().startsWith("Players"),
      "A failed ordinary row's owned plan must recover as the count owner without a scan dependency");
  if (remove_recovered) {
    require(recovered->experiments.front().state == "frozen", "Recovery must retain a stopped frozen attempt");
    table->selectRow(0);
    auto* remove = widget<QPushButton>(reopened, "removeStitchExperimentFromBatchButton");
    require(remove->isEnabled(), "Recovered failed attempts must be removable");
    remove->click();
    const auto remaining = LoadStitchingExperimentStore(*store);
    require(
        table->rowCount() == 0 && remaining.ok() && remaining->experiments.empty() &&
            remaining->selected_by_count.empty() && !std::filesystem::exists(ordinary.workspace.game_directory),
        "Removing a recovered attempt must delete private files and forget its frozen count");
    reopened.reject();
    require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Recovery removal dialog did not close");
    return;
  }
  add_options(reopened);
  require(table->rowCount() == 2, "Recovered ordinary frames must create only one direct solve");
  widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->click();
  require(
      wait_until(
          [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
          10000),
      "Recovered ordinary frames did not reach a direct solve");
  require(
      table->item(1, 5)->text().contains("RMS is too large") && !read(arguments).contains("--force-reconfigure") &&
          !read(arguments).contains("--stitching-player-scan-output"),
      "A recovered ordinary row must reuse its exact frames without baseline or scan");
  answer_close_guard(reopened, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Ordinary recovery dialog did not close");
}

void exercise_saved_selection(const QString& game, const QString& root) {
  using namespace hm::stitching;
  const QByteArray original = read(game + "/_hockeymon/config.yaml");
  YAML::Node config = YAML::Load(original.toStdString());
  auto plan = selected_plan_fixture(game, config);
  const auto fingerprint = PlayerFrameSelectionFingerprint(plan);
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  std::vector<std::array<std::filesystem::path, 2>> inputs;
  for (size_t index = 0; index < plan.selected.size(); ++index) {
    std::array<std::filesystem::path, 2> pair;
    for (size_t camera = 0; camera < 2; ++camera) {
      pair[camera] = (game + QString("/input-%1-%2.png").arg(index).arg(camera)).toStdString();
      require(
          cv::imwrite(pair[camera].string(), cv::Mat(12, 16, CV_8UC3, cv::Scalar(index + 10, camera + 20, 30))),
          "Cannot create retained input fixture");
    }
    inputs.push_back(pair);
  }
  require(PublishPlayerFrameInputs(game.toStdString(), plan, inputs).ok(), "Cannot publish retained frame fixture");
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  config["hstream_ui"]["stitching_calibration"]["invalidation_id"] = "fixture-main-calibration";
  config["hstream_ui"]["stitching_calibration"]["status"] = "complete";
  config["hstream_ui"]["stitching_calibration"]["control_points"] = 100;
  config["hstream_ui"]["stitching_calibration"]["frame_count"] = 2;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  const QString match_directory = game + "/_hockeymon/calibration-frame-inspection/fixture-main-calibration";
  require(QDir().mkpath(match_directory), "Cannot create generation-owned match fixture");
  const auto match_images = MakeCalibrationMatchImages(
      {cv::Mat(300, 600, CV_8UC3, cv::Scalar::all(64)), cv::Mat(400, 800, CV_8UC3, cv::Scalar::all(96))},
      {{{300, 150}, {200, 250}, 0.9f}, {{450, 75}, {100, 150}, 0.8f}});
  require(match_images.ok(), "Cannot render match fixture");
  for (size_t kind = 0; kind < 2; ++kind)
    require(
        cv::imwrite(
            (match_directory + (kind == 0 ? "/points_0.jpg" : "/matches_0.jpg")).toStdString(), (*match_images)[kind]),
        "Cannot save match fixture");
  {
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert("HM_OUTPUT_WORK_DIR", root + "/saved-output");
    const QString arguments = root + "/saved-runner-arguments.txt";
    environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
    StitchingExperimentDialog dialog(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    dialog.show();
    auto* points = widget<QLineEdit>(dialog, "stitchExperimentControlPoints");
    auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
    points->setText("100,150");
    add_options(dialog);
    require(
        table->rowCount() == 3 && table->item(0, 0)->text() == "Main calibration" &&
            table->item(1, 0)->text().startsWith("Players") && table->item(2, 0)->text().startsWith("Players"),
        "An unchecked saved selection must produce only solve candidates, without an ordinary baseline");
    table->selectRow(0);
    require(
        !widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton")->isEnabled(),
        "Main calibration must never be individually removable");
    widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("00:00:01");
    add_options(dialog);
    require(
        table->rowCount() == 3 && status->text().contains("reference"),
        qPrintable("Saved reference conflicts must fail: " + status->text()));
    widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("00:00:00");
    widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000),
        "Saved-plan solve queue stalled");
    require(
        !read(arguments).contains("--force-reconfigure") && !read(arguments).contains("--stitching-player-scan-output"),
        "Saved frames must solve directly without orientation reset or another scan");
    require(
        widget<QPlainTextEdit>(dialog, "stitchExperimentLog")
            ->toPlainText()
            .contains(QString::fromStdString(*fingerprint)),
        "Reuse must report the exact selection fingerprint");
    answer_close_guard(dialog, "stitchExperimentCloseCancel", false);
    require(dialog.isVisible() && table->rowCount() == 3, "Cancel must keep unapplied frozen plans");
    answer_close_guard(dialog, "stitchExperimentCloseDiscard", false);
    require(
        wait_until([&] { return !dialog.isVisible(); }, 1000), "Keeping results must close a failed saved-plan batch");
  }
  config["stitching"]["control_point_matcher"] = "loftr";
  config["stitching"]["projection_framing"]["horizontal_fov"] = 170;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  {
    auto environment = QProcessEnvironment::systemEnvironment();
    const QString arguments = root + "/reopened-runner-arguments.txt";
    environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
    require(
        QFile::rename(game + "/left.mp4", game + "/left.offline") &&
            QFile::rename(game + "/right.mp4", game + "/right.offline"),
        "Cannot take fixture sources offline");
    StitchingExperimentDialog reopened(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:01");
    reopened.show();
    auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
    require(
        table->rowCount() == 3 && table->item(0, 0)->text() == "Main calibration",
        "Reopening must restore the main calibration and every saved result");
    require(
        widget<QLabel>(reopened, "stitchExperimentCacheLocation")
            ->text()
            .contains(game + "/_hockeymon/stitching-experiments"),
        "Experiment storage must remain inside its associated game");
    table->selectRow(1);
    bool inspected_log = false;
    QTimer::singleShot(0, &reopened, [&]() {
      if (auto* viewer = reopened.findChild<QDialog*>("stitchExperimentRunnerLogViewer")) {
        auto* contents = viewer->findChild<QPlainTextEdit*>("stitchExperimentRetainedRunnerLog");
        inspected_log = contents && contents->toPlainText().contains("RMS is too large");
        viewer->accept();
      }
    });
    widget<QPushButton>(reopened, "viewStitchExperimentRunnerLogButton")->click();
    require(inspected_log, "Reopened historical rows must expose their retained runner output");
    table->selectRow(0);
    bool inspected_main = false;
    const QSize parent_size = reopened.size();
    QTimer::singleShot(0, &reopened, [&]() {
      if (auto* inspector = reopened.findChild<QDialog*>("stitchExperimentFrameInspector")) {
        auto* frames = inspector->findChild<QTableWidget*>("stitchExperimentSelectedFrames");
        auto* show = inspector->findChild<QCheckBox*>("stitchExperimentShowMatches");
        auto* points_only = inspector->findChild<QCheckBox*>("stitchExperimentMatchPointsOnly");
        auto* image =
            static_cast<CalibrationFrameView*>(inspector->findChild<QGraphicsView*>("stitchExperimentSelectedMatches"));
        auto* status = inspector->findChild<QLabel*>("stitchExperimentMatchStatus");
        inspected_main = frames && frames->rowCount() == 2 && show && show->isEnabled() && !show->isChecked() &&
            points_only && image && !image->isVisible() && status;
        if (inspected_main) {
          show->setChecked(true);
          QCoreApplication::processEvents();
          auto* grip = inspector->findChild<QSizeGrip*>();
          inspected_main &=
              inspector->windowType() == Qt::Window && inspector->isSizeGripEnabled() && grip && grip->isVisible();
          for (const QSize size : {QSize(1280, 820), QSize(1000, 700)}) {
            inspector->resize(size);
            QCoreApplication::processEvents();
            const QPixmap fitted = image->pixmap();
            inspected_main &= inspector->size() == size && reopened.size() == parent_size && !fitted.isNull() &&
                fitted.width() * image->transform().m11() <= image->viewport()->width() &&
                fitted.height() * image->transform().m22() <= image->viewport()->height();
          }
          const QRect inspector_normal_geometry = inspector->geometry();
          auto* maximize = inspector->findChild<QToolButton*>("maximizeCalibrationFramesWindowButton");
          inspected_main &= maximize && !maximize->icon().isNull();
          if (maximize) {
            maximize->click();
            inspected_main &= wait_until([&] { return inspector->isMaximized(); }, 1000);
            inspected_main &= wait_until(
                [&] {
                  const QSize available = inspector->screen()->availableGeometry().size();
                  return inspector->size() != inspector_normal_geometry.size() &&
                      inspector->width() >= available.width() * 0.8 && inspector->height() >= available.height() * 0.8;
                },
                2000);
            maximize->click();
            inspected_main &= wait_until(
                [&] { return !inspector->isMaximized() && inspector->geometry() == inspector_normal_geometry; }, 2000);
          }
          auto* zoom = inspector->findChild<QToolButton*>("stitchExperimentSelectedMatchesZoomIn");
          auto* fit = inspector->findChild<QToolButton*>("stitchExperimentSelectedMatchesFit");
          const double fitted_scale = image->transform().m11();
          inspected_main &= zoom && fit && !zoom->icon().isNull() && !fit->icon().isNull();
          if (zoom && fit) {
            zoom->click();
            inspected_main &= image->transform().m11() > fitted_scale;
            fit->click();
          }
          const QImage lines = image->pixmap().toImage();
          inspected_main &= image->isVisible() && points_only->isEnabled() && !lines.isNull();
          const QString screenshot = qEnvironmentVariable("HSTREAM_TEST_MATCH_SCREENSHOT");
          if (!screenshot.isEmpty())
            inspector->grab().save(screenshot);
          points_only->setChecked(true);
          const QImage points = image->pixmap().toImage();
          inspected_main &= !points.isNull() && points != lines;
          frames->selectRow(1);
          inspected_main &= !show->isEnabled() && !points_only->isEnabled() && !image->isVisible() &&
              status->text().contains("not recorded");
          frames->selectRow(0);
          inspected_main &= show->isEnabled() && image->isVisible();
          show->setChecked(false);
          inspected_main &= !image->isVisible();
        }
        inspector->accept();
      }
    });
    widget<QPushButton>(reopened, "inspectStitchExperimentFramesButton")->click();
    require(
        inspected_main,
        "Inspector must toggle saved matches/points, resize, and handle missing pair data without inference");
    require(!QFile::exists(arguments), "Main frame inspection must not launch baseline, scan or extraction");
    require(
        QFile::rename(game + "/left.offline", game + "/left.mp4") &&
            QFile::rename(game + "/right.offline", game + "/right.mp4"),
        "Cannot restore fixture sources");
    widget<QLineEdit>(reopened, "stitchExperimentStartFrames")->setText("00:00:00");
    add_options(reopened);
    require(table->rowCount() == 4, "A retained identical matrix must permit a new solve after configuration changes");
    add_options(reopened);
    require(table->rowCount() == 4, "Repeated Add with unchanged configuration must still suppress duplicates");
    const auto check_latest_inputs = [&](const PlayerFrameSelectionPlan& expected) {
      const auto opened = OpenStitchingExperimentStore(game.toStdString());
      require(opened.ok(), "Cannot open retained rerun catalog");
      const auto catalog = LoadStitchingExperimentStore(*opened);
      require(catalog.ok() && !catalog->experiments.empty(), "Cannot load retained rerun catalog");
      const auto& latest = catalog->experiments.back();
      const YAML::Node candidate_config =
          YAML::LoadFile((latest.workspace.game_directory / "_hockeymon/config.yaml").string());
      require(
          latest.workspace.settings.control_points == 100 &&
              latest.saved_selection_fingerprint == expected.fingerprint &&
              candidate_config["stitching"]["control_point_matcher"].as<std::string>() == "loftr" &&
              candidate_config["stitching"]["projection_framing"]["horizontal_fov"].as<int>() == 170,
          "Rerunning a saved matrix must use the current main solve settings and selection fingerprint");
      const auto retained = LoadPlayerFrameInputs(latest.workspace.game_directory, expected);
      require(retained.ok() && retained->has_value(), "The rerun must copy the exact frozen input bundle");
    };
    check_latest_inputs(plan);
    widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->click();
    require(
        wait_until(
            [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
            10000),
        "Reopened retained-frame solve did not finish");
    require(
        !read(arguments).contains("--force-reconfigure") && !read(arguments).contains("--stitching-player-scan-output"),
        "Reopened saved frames must solve without another baseline or scan");
    widget<QLineEdit>(reopened, "stitchExperimentControlPoints")->setText("150");
    add_options(reopened);
    require(table->rowCount() == 5, "Retain an unstarted solve using the previous main selection");
    widget<QLineEdit>(reopened, "stitchExperimentControlPoints")->setText("100");
    PlayerFrameSelectionPlan replacement = plan;
    replacement.selected.back().pair.timeline_pts_ns = 2 * kPlayerFrameSecond;
    for (auto& camera : replacement.selected.back().pair.cameras)
      camera.source_pts_ns = 2 * kPlayerFrameSecond;
    const auto replacement_fingerprint = PlayerFrameSelectionFingerprint(replacement);
    require(replacement_fingerprint.ok(), "Cannot fingerprint replacement selection");
    replacement.fingerprint = *replacement_fingerprint;
    require(
        PublishPlayerFrameInputs(game.toStdString(), replacement, inputs).ok(), "Cannot publish replacement selection");
    config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(replacement);
    config["stitching"]["calibration_frame_inputs_fingerprint"] = replacement.fingerprint;
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
    add_options(reopened);
    require(
        table->rowCount() == 6, "A replacement main fingerprint must permit a new identical solve in the same dialog");
    check_latest_inputs(replacement);
    add_options(reopened);
    require(table->rowCount() == 6, "Repeated Add of the replacement selection must still suppress duplicates");
    widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->click();
    require(
        wait_until(
            [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
            10000),
        "Queued solves must complete after main replaces their frozen selection");
    require(
        table->item(4, 5)->text().contains("RMS is too large") &&
            table->item(5, 5)->text().contains("RMS is too large"),
        "Both old and replacement solves must retain their actual runner result without a persistence error");
    const auto completed_store = OpenStitchingExperimentStore(game.toStdString());
    require(completed_store.ok(), "Cannot reopen completed selection history");
    const auto completed = LoadStitchingExperimentStore(*completed_store);
    require(
        completed.ok() && completed->experiments.size() == 5 &&
            completed->experiments[3].selection_fingerprint == plan.fingerprint &&
            completed->experiments[4].selection_fingerprint == replacement.fingerprint &&
            completed->selected_by_count.at(2) ==
                completed->experiments[4]
                    .workspace.game_directory.lexically_relative(completed_store->directory)
                    .generic_string(),
        "Late old-plan completion must preserve both histories and the current main count authority");
    discard_experiments(reopened);
    require(
        table->rowCount() == 1 && table->item(0, 0)->text() == "Main calibration" &&
            LoadPlayerFrameInputs(game.toStdString(), plan).ok(),
        "Explicit history discard must preserve the main calibration's immutable frame bundle");
    reopened.reject();
    require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Main-only reopened dialog did not close");
  }
  // A main-derived queued row must retain its count even if main switches to a
  // different count before any solve publishes selected_by_count for this one.
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  PlayerFrameSelectionPlan three = plan;
  three.settings.frame_count = 3;
  auto third = three.selected.back();
  third.pair.timeline_pts_ns = 2 * kPlayerFrameSecond;
  for (auto& camera : third.pair.cameras)
    camera.source_pts_ns = 2 * kPlayerFrameSecond;
  three.selected.push_back(third);
  const auto three_fingerprint = PlayerFrameSelectionFingerprint(three);
  require(three_fingerprint.ok(), "Cannot fingerprint alternate main frame count");
  three.fingerprint = *three_fingerprint;
  auto three_inputs = inputs;
  three_inputs.push_back(inputs.back());
  require(
      PublishPlayerFrameInputs(game.toStdString(), three, three_inputs).ok(), "Cannot publish alternate main count");
  {
    StitchingExperimentDialog observer(
        game,
        root + "/record-runner.sh",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        200,
        2,
        "00:00:00");
    observer.show();
    StitchingExperimentDialog queued(
        game,
        root + "/record-runner.sh",
        root,
        root + "/_hockeymon/config.yaml",
        QProcessEnvironment::systemEnvironment(),
        100,
        2,
        "00:00:00");
    queued.show();
    add_options(queued);
    config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(three);
    config["stitching"]["calibration_frame_inputs_fingerprint"] = three.fingerprint;
    config["hstream_ui"]["stitching_calibration"]["frame_count"] = 3;
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
    widget<QLineEdit>(queued, "stitchExperimentControlPoints")->setText("150");
    add_options(queued);
    auto* table = widget<QTableWidget>(queued, "stitchExperimentCandidates");
    require(
        table->rowCount() == 3 && table->item(2, 0)->text().startsWith("Players"),
        "In-memory Add must reuse the queued main-derived count after main switches counts");
    add_options(observer);
    auto* observer_rows = widget<QTableWidget>(observer, "stitchExperimentCandidates");
    require(
        observer_rows->rowCount() == 4 && observer_rows->item(3, 0)->text().startsWith("Players") &&
            observer_rows->item(3, 1)->text() == "200",
        "Add must discover another dialog's retained count and preserve this dialog's requested settings");
    add_options(observer);
    require(observer_rows->rowCount() == 4, "Refreshing another dialog's history must preserve Add deduplication");
    answer_close_guard(observer, "stitchExperimentCloseDiscard", false);
    answer_close_guard(queued, "stitchExperimentCloseDiscard", false);
    require(wait_until([&] { return !queued.isVisible(); }, 1000), "Retained-count queue did not close");
  }
  {
    auto environment = QProcessEnvironment::systemEnvironment();
    const QString arguments = root + "/retained-count-runner-arguments.txt";
    environment.insert("HSTREAM_TEST_ARGUMENTS", arguments);
    StitchingExperimentDialog reopened(
        game, root + "/record-runner.sh", root, root + "/_hockeymon/config.yaml", environment, 200, 2, "00:00:00");
    reopened.show();
    auto* table = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
    add_options(reopened);
    require(
        table->rowCount() == 5 && table->item(4, 0)->text().startsWith("Players"),
        "Reopening an unstarted frozen count must add only a solve, without a new baseline");
    widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->click();
    require(
        wait_until(
            [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
            10000),
        "Retained count solve queue did not finish");
    require(
        table->item(4, 5)->text().contains("RMS is too large") && !read(arguments).contains("--force-reconfigure") &&
            !read(arguments).contains("--stitching-player-scan-output"),
        "Retained count variants must run directly using their frozen inputs");
    const auto opened = OpenStitchingExperimentStore(game.toStdString());
    require(opened.ok(), "Cannot open retained-count results");
    const auto catalog = LoadStitchingExperimentStore(*opened);
    require(catalog.ok() && catalog->experiments.size() == 4, "Every retained-count solve must remain durable");
    for (const auto& row : catalog->experiments) {
      const auto retained = LoadPlayerFrameInputs(row.workspace.game_directory, plan);
      require(
          row.selection_fingerprint == plan.fingerprint && retained.ok() && retained->has_value(),
          "Every retained-count solve must preserve the original exact pairs and full PNG bundle");
    }
    require(
        catalog->selected_by_count.count(2), "Completed retained count must remain indexed beside main's other count");
    discard_experiments(reopened);
    reopened.reject();
  }
  write(game + "/_hockeymon/config.yaml", original);
}

void exercise_workflow_frame_selection(const QString& game, const QString& root) {
  using namespace hm::stitching;
  const QString working = root + "/workflow-selection-fixture";
  auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  const auto plan = selected_plan_fixture(game, config);
  config["stitching"]["calibration_frame_selection"] = PlayerFrameSelectionPlanYaml(plan);
  std::vector<std::array<std::filesystem::path, 2>> images(plan.selected.size());
  for (size_t pair = 0; pair < images.size(); ++pair) {
    for (size_t camera = 0; camera < 2; ++camera) {
      images[pair][camera] = (game + QString("/selected-%1-%2.png").arg(pair).arg(camera)).toStdString();
      require(
          cv::imwrite(images[pair][camera].string(), cv::Mat(12, 16, CV_8UC3, cv::Scalar(pair, camera, 30))),
          "Cannot write workflow saved-frame fixture");
    }
  }
  require(PublishPlayerFrameInputs(game.toStdString(), plan, images).ok(), "Cannot retain workflow frame inputs");
  config["stitching"]["calibration_frame_inputs_fingerprint"] = plan.fingerprint;
  config["workflow"]["registry"] = working.toStdString();
  config["workflow"]["poll_interval_ms"] = 100;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  write(
      working + "/scripts/hstream-workflow",
      "#!/bin/sh\ncase \"$1\" in\nprofiles) echo '{\"profiles\":[]}' ;;\n"
      "status) cat \"$HSTREAM_TEST_WORKFLOW_SNAPSHOT\" ;;\nesac\n");
  require(
      QFile::setPermissions(
          working + "/scripts/hstream-workflow", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare workflow selection observer");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_WORKFLOW_SNAPSHOT", working + "/state.json");
  StitchingExperimentDialog dialog(
      game, "/bin/false", working, game + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  dialog.show();
  add_options(dialog);
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(
      table->rowCount() == 2 && table->item(1, 6)->text() == "Player-rich (saved)",
      "Queued saved selection must be labeled before workflow admission");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open workflow selection fixture");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok() && catalog->experiments.size() == 1, "Missing workflow selection fixture");
  auto record = catalog->experiments.front();
  require(
      record.saved_selection_fingerprint == plan.fingerprint && record.selection_fingerprint == plan.fingerprint,
      "Workflow selection fixture must retain the exact saved plan");
  record.workflow_id = "selection-workflow";
  record.workflow_directory = store->game_directory / "_hockeymon/workflows" / record.workflow_id;
  record.workflow_active = true;
  record.state = "running";
  require(
      wait_until(
          [&] {
            const auto current = hm::game_operation::Inspect(store->game_directory);
            return current.ok() && !current->has_value();
          },
          5000),
      "Queued workspace preparation did not release its local owner");
  auto owner = hm::game_operation::LocalOwner("workflow", record.workflow_id, "selection-workflow-token");
  owner.workflow_directory = record.workflow_directory.string();
  {
    auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
    require(lock.ok() && (*lock)->Claim(owner).ok(), "Cannot claim workflow selection fixture");
  }
  hm::game_operation::RegisterAuthorization(store->game_directory, owner.token);
  const QString key =
      QString::fromStdString(record.workspace.game_directory.lexically_relative(store->directory).string());
  const auto publish = [&](const QString& state, bool released = false) {
    require(SaveStitchingExperiment(*store, record).ok(), "Cannot update workflow selection fixture");
    QJsonObject node{
        {"id", "solve"},
        {"kind", "experiment-run"},
        {"label", "Solve · 1"},
        {"candidate_id", key},
        {"state", state},
        {"reason", QString::fromStdString(record.failure)}};
    write(
        working + "/state.json",
        QJsonDocument(
            QJsonObject{
                {"workflow_id", QString::fromStdString(record.workflow_id)},
                {"state", released ? "succeeded" : "running"},
                {"owner_released", released},
                {"epoch", 0},
                {"revision", 1},
                {"nodes", QJsonArray{node}}})
            .toJson());
  };
  publish("running");
  auto* workflow = static_cast<StitchingWorkflow*>(widget<QWidget>(dialog, "stitchingWorkflowPane"));
  workflow->attach(QString::fromStdString(record.workflow_id));
  require(wait_until([&] { return table->item(1, 5)->text() == "running"; }, 5000), "Workflow snapshot did not arrive");
  const QString screenshot_dir = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  if (!screenshot_dir.isEmpty()) {
    dialog.resize(1800, 1000);
    widget<QSplitter>(dialog, "stitchExperimentSplitter")->setSizes({1000, 760});
    QCoreApplication::processEvents();
    table->scrollToItem(table->item(1, 6));
    require(dialog.grab().save(screenshot_dir + "/qt-workflow-saved-frames.png"), "Cannot capture saved-frame status");
  }
  const auto check_locked = [&](StitchingExperimentDialog& observed) {
    auto* rows = widget<QTableWidget>(observed, "stitchExperimentCandidates");
    rows->selectRow(1);
    require(
        rows->item(1, 6)->text() == "Player-rich (saved)" &&
            rows->item(1, 6)->toolTip().contains("no new player scan") &&
            rows->item(1, 6)->toolTip().contains("active workflow owns"),
        "Workflow ownership must preserve saved-frame status and explain its separate lock");
    require(
        widget<QPushButton>(observed, "inspectStitchExperimentFramesButton")->isEnabled() ==
            record.selection_workspace.has_value(),
        "Frame inspection must keep its existing adopted-input ownership fence");
    for (const char* name :
         {"addStitchExperimentsToBatchButton",
          "startStitchExperimentBatchButton",
          "removeStitchExperimentFromBatchButton",
          "clearStitchExperimentBatchButton",
          "previewStitchExperimentButton",
          "applyStitchExperimentButton"})
      require(
          !widget<QPushButton>(observed, name)->isEnabled(),
          "Saved-frame presentation must not unlock workflow actions");
  };
  check_locked(dialog);
  {
    StitchingExperimentDialog reopened(
        game, "/bin/false", working, game + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
    reopened.show();
    check_locked(reopened);
  }
  record.failure = "Saved frame inputs could not be verified";
  record.state = "failed";
  publish("unavailable");
  require(
      wait_until(
          [&] {
            return table->item(1, 5)->text() == "unavailable" &&
                table->item(1, 6)->text() == "Player-rich (unavailable)";
          },
          5000),
      "Unverified workflow inputs must remain unavailable");
  record.state = "quarantined";
  record.failure.clear();
  publish("blocked");
  require(
      wait_until(
          [&] {
            return table->item(1, 5)->text() == "blocked" && table->item(1, 6)->text() == "Player-rich (unavailable)";
          },
          5000),
      "Quarantined inputs must remain unavailable even without failure text");
  // An adopted input workspace is independent of a failed solve. Its retained
  // selection remains valid while the owner supervises retry or cleanup.
  auto selected = record.workspace;
  selected.root = record.workflow_directory / "attempts/frames/workspace";
  selected.game_directory = selected.root / selected.game_id;
  std::filesystem::create_directories(selected.root);
  std::filesystem::copy(
      record.workspace.game_directory,
      selected.game_directory,
      std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks);
  record.selection_workspace = selected;
  record.selection_attempt_id = "frames";
  record.state = "failed";
  record.failure = "Solver failed after the saved frames were verified";
  publish("failed");
  require(
      wait_until([&] { return table->item(1, 5)->text() == "failed"; }, 5000), "Failed solve snapshot did not arrive");
  check_locked(dialog);
  record.state = "complete";
  record.artifact_generation_id = "fixture-solve-generation";
  record.result_workspace = selected;
  record.result_attempt_id = "frames";
  record.workflow_active = false;
  record.failure.clear();
  publish("succeeded", true);
  // A later solve can publish the same count from its own result attempt.
  // Its catalog key then names this sibling, rather than the original frame stage.
  auto sibling_settings = record.workspace.settings;
  sibling_settings.control_point_matcher = "akaze-hamming";
  const auto workspace = CreateStitchingExperimentWorkspace(
      store->game_directory, record.workspace.root, sibling_settings, record.sequence + 1);
  require(workspace.ok(), "Cannot prepare a sibling using the workflow's frozen inputs");
  StoredStitchingExperiment sibling;
  sibling.workspace = *workspace;
  sibling.sequence = record.sequence + 1;
  sibling.selection_owner_sequence = record.sequence;
  sibling.selection_owner_workspace_key = key.toStdString();
  sibling.selection_fingerprint = plan.fingerprint;
  sibling.state = "complete";
  sibling.artifact_generation_id = "sibling-solve-generation";
  sibling.workflow_id = record.workflow_id;
  sibling.workflow_directory = record.workflow_directory;
  sibling.result_attempt_id = "sibling-solve";
  auto result = *workspace;
  result.root = record.workflow_directory / "attempts" / sibling.result_attempt_id / "workspace";
  result.game_directory = result.root / result.game_id;
  std::filesystem::create_directories(result.root);
  std::filesystem::copy(
      workspace->game_directory,
      result.game_directory,
      std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks);
  sibling.result_workspace = result;
  require(SaveStitchingExperiment(*store, sibling, true).ok(), "Cannot publish the sibling as the saved count owner");
  std::filesystem::remove_all(workspace->game_directory / "_hockeymon/player-frame-inputs");
  {
    auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
    require(
        lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok(),
        "Cannot release workflow selection fixture");
  }
  hm::game_operation::ForgetAuthorization(store->game_directory, owner.token);
  require(
      wait_until(
          [&] {
            return table->item(1, 5)->text() == "succeeded" && table->item(1, 6)->text() == "Player-rich (saved)" &&
                !table->item(1, 6)->toolTip().contains("active workflow owns") &&
                widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")->isEnabled();
          },
          5000),
      "Completion must release controls without changing the saved-frame policy");

  config["stitching"].remove("calibration_frame_selection");
  config["stitching"].remove("calibration_frame_inputs_fingerprint");
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  StitchingExperimentDialog variants(
      game, "/bin/false", working, game + "/_hockeymon/config.yaml", environment, 150, 2, "00:00:00");
  variants.show();
  auto* rows = widget<QTableWidget>(variants, "stitchExperimentCandidates");
  auto* matcher = widget<QComboBox>(variants, "stitchExperimentControlPointMatcher");
  matcher->setCurrentIndex(matcher->findData("akaze-hamming"));
  widget<QToolButton>(variants, "stitchExperimentGeometricFilteringToggle")->click();
  auto* epipolar = widget<QCheckBox>(variants, "stitchExperimentEpipolarRansac");
  auto* homography = widget<QCheckBox>(variants, "stitchExperimentHomographyConsistency");
  epipolar->setChecked(true);
  homography->setChecked(true);
  widget<QCheckBox>(variants, "stitchExperimentPreferPlayerFrames")->setChecked(false);
  const int retained_rows = rows->rowCount();
  add_options(variants);
  if (!screenshot_dir.isEmpty()) {
    variants.resize(1800, 1000);
    widget<QSplitter>(variants, "stitchExperimentSplitter")->setSizes({1150, 610});
    QCoreApplication::processEvents();
    rows->scrollToItem(rows->item(rows->rowCount() - 1, 8));
    require(variants.grab().save(screenshot_dir + "/qt-retained-akaze-variant.png"), "Cannot capture AKAZE variant");
  }
  require(
      rows->rowCount() == retained_rows + 1, "A completed workflow sibling must supply frames to a new AKAZE solve");
  epipolar->click();
  add_options(variants);
  homography->click();
  add_options(variants);
  widget<QLineEdit>(variants, "stitchExperimentControlPoints")->setText("350");
  add_options(variants);
  add_options(variants);
  require(
      rows->rowCount() == retained_rows + 4, "Each changed filter or point cap must queue one distinct AKAZE solve");
  widget<QLineEdit>(variants, "stitchExperimentFrameCounts")->setText("1");
  add_options(variants);
  require(rows->rowCount() == retained_rows + 5, "Changing just the frame count must queue another AKAZE solve");

  widget<QPushButton>(variants, "startStitchExperimentBatchButton")->click();
  require(
      wait_until(
          [&] { return widget<QLabel>(variants, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
          30000),
      "The retained workflow variants did not reach local solves");
  auto completed = LoadStitchingExperimentStore(*store);
  require(completed.ok() && completed->experiments.size() == 7, "Lost the saved AKAZE variant history");
  const auto sibling_key = workspace->game_directory.lexically_relative(store->directory).generic_string();
  for (size_t i = 2; i < 6; ++i) {
    const auto& variant = completed->experiments[i];
    const auto inputs = LoadPlayerFrameInputs(variant.workspace.game_directory, plan);
    require(
        variant.selection_owner_workspace_key == sibling_key && variant.selection_fingerprint == plan.fingerprint &&
            inputs.ok() && inputs->has_value() && variant.workspace.settings.control_point_matcher == "akaze-hamming" &&
            variant.workspace.settings.control_point_filtering == ControlPointFiltering{i == 2, i <= 3} &&
            variant.workspace.settings.control_points == (i < 5 ? 150 : 350),
        "Each AKAZE solve must use the adopted images, its own filtering and its own point cap");
  }
  require(
      completed->experiments.back().selection_fingerprint.empty() &&
          completed->experiments.back().workspace.settings.frame_count == 1,
      "One-frame solve must keep its own anchor policy");
  rows->selectRow(0);
  remove_completed_experiments(variants, false, 5);
  remove_completed_experiments(variants, true, 5);
  const auto remaining = LoadStitchingExperimentStore(*store);
  require(
      remaining.ok() && remaining->experiments.size() == 1 &&
          remaining->experiments.front().workspace.settings.frame_count == 1,
      "Removing the original frame owner must include its cached sibling and all four dependent variants");
}

#ifdef Q_OS_LINUX
int owned_preview_child(const QString& game) {
  const std::filesystem::path directory = game.toStdString();
  require(hm::game_operation::EnableIsolatedChildProof().ok(), "Cannot isolate preview fixture child");
  hm::game_operation::Owner owner;
  bool independent = false;
  {
    auto lock = hm::game_operation::Lock::Acquire(directory);
    require(lock.ok(), "Cannot acquire candidate admission");
    const auto current = (*lock)->Read();
    require(current.ok(), "Cannot inspect candidate admission");
    if (current->has_value()) {
      require(
          (*lock)->Authorize(hm::game_operation::Authorization(directory)).ok(),
          "Candidate preview did not inherit its exact workspace authorization");
      owner = **current;
    } else {
      const auto token = hm::game_operation::NewToken();
      require(token.ok(), "Cannot create candidate pipeline token");
      owner = hm::game_operation::LocalOwner("pipeline", *token, *token);
      require((*lock)->Claim(owner).ok(), "Cannot claim candidate pipeline");
      hm::game_operation::RegisterAuthorization(directory, owner.token);
      independent = true;
    }
  }
  const QString mode = qEnvironmentVariable("HSTREAM_TEST_PREVIEW_MODE");
  if (mode == "forced-stop") {
    std::signal(SIGINT, SIG_IGN);
    std::signal(SIGTERM, SIG_IGN);
  }
  const QString started = qEnvironmentVariable("HSTREAM_TEST_PREVIEW_STARTED");
  const QString release = qEnvironmentVariable("HSTREAM_TEST_PREVIEW_RELEASE");
  const int sequence =
      QFile::exists(started) ? QJsonDocument::fromJson(read(started)).object()["sequence"].toInt() + 1 : 1;
  const QJsonObject observation{
      {"sequence", sequence},
      {"game", game},
      {"owner_token", QString::fromStdString(owner.token)},
      {"independent", independent},
      {"phase", mode == "startup-stop" ? "startup" : "playing"}};
  QSaveFile marker(started);
  const QByteArray bytes = QJsonDocument(observation).toJson();
  require(
      marker.open(QIODevice::WriteOnly) && marker.write(bytes) == bytes.size() && marker.commit(),
      "Cannot publish candidate admission marker");
  int exit_code = 2;
  for (int attempt = 0; attempt < 6000; ++attempt) {
    if (QFile::exists(release)) {
      bool valid = false;
      const int requested = QString::fromUtf8(read(release)).trimmed().toInt(&valid);
      if (valid) {
        QFile::remove(release);
        exit_code = requested;
        break;
      }
    }
    if (mode != "startup-stop" && mode != "forced-stop") {
      pollfd input{STDIN_FILENO, POLLIN, 0};
      char command = 0;
      if (::poll(&input, 1, 0) > 0 && (input.revents & POLLIN) && ::read(STDIN_FILENO, &command, 1) == 1 &&
          command == 'q') {
        exit_code = 0;
        break;
      }
    }
    ::usleep(10000);
  }
  // This is the CLI's former independent-owner path. A forced startup exit
  // skips it, so only an owning outer supervisor can safely retire the claim.
  if (independent) {
    require(hm::game_operation::RetireIsolatedChildren(100, 10).ok(), "Cannot retire preview fixture descendants");
    require(hm::game_operation::ReleaseLocal(directory, owner.token, true).ok(), "Cannot release candidate pipeline");
  }
  return exit_code;
}
#endif

// What a solve leaves in a candidate's private game for a selection to publish: an 8 by 8 panorama of
// two cameras with valid maps, seam, project and canvas provenance. Returns the directory.
QString promotable_artifacts(const QString& fixtures) {
  require(QDir().mkpath(fixtures), "Cannot create promotable preview artifacts");
  cv::Mat map_x(8, 8, CV_16UC1), map_y(8, 8, CV_16UC1);
  for (int row = 0; row < 8; ++row)
    for (int column = 0; column < 8; ++column) {
      map_x.at<uint16_t>(row, column) = column;
      map_y.at<uint16_t>(row, column) = row;
    }
  for (const char* prefix : {"mapping_0000", "mapping_0001"}) {
    const QString path = fixtures + "/" + prefix + ".tif";
    require(cv::imwrite(path.toStdString(), cv::Mat(8, 8, CV_8UC3, cv::Scalar(1, 2, 3))), "Cannot write remap pixels");
    TIFF* tiff = TIFFOpen(path.toStdString().c_str(), "r+");
    require(tiff != nullptr, "Cannot open remap placement");
    TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_XPOSITION, 0.0f);
    TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
    const bool saved = TIFFRewriteDirectory(tiff);
    TIFFClose(tiff);
    require(
        saved && cv::imwrite((fixtures + "/" + prefix + "_x.tif").toStdString(), map_x) &&
            cv::imwrite((fixtures + "/" + prefix + "_y.tif").toStdString(), map_y),
        "Cannot write valid remap geometry");
  }
  for (const char* name : {"left.png", "right.png"})
    require(
        cv::imwrite((fixtures + "/" + name).toStdString(), cv::Mat(8, 8, CV_8UC1, cv::Scalar(255))),
        "Cannot write preview input");
  cv::Mat seam(8, 8, CV_8UC1, cv::Scalar(0));
  seam.colRange(4, 8).setTo(cv::Scalar(255));
  require(cv::imwrite((fixtures + "/seam_file.png").toStdString(), seam), "Cannot write the two-camera seam");
  for (const char* name : {"hm_project.pto", "autooptimiser_out.pto"})
    write(fixtures + "/" + name, "p f19 w8 h8 v180\ni w8 h8 f0 v108 y-25\ni w8 h8 f0 v108 y25\n");
  write(
      fixtures + "/stitching_canvas_provenance",
      "version=2\nmax-output-width=0\nmax-canvas-dimension=0\nsource-canvas-width=8\nsource-canvas-height=8\n"
      "canvas-width=8\ncanvas-height=8\nmax-output-width-applied=0\nmax-canvas-dimension-applied=0\n");
  return fixtures;
}

// Use selected, pressed in the dialog, on candidates made before and after the game's operator saved
// another Reference frame. The game keeps the record the desktop's saves write. This program has no
// main window, so the saves here are written by the test, through the routine the window's saves call.
// The runner is the stand-in of the default run, or the real one for --gpu-late-selection, which
// solves and publishes real calibrations.
void exercise_selection_after_saved_changes(
    const QString& game,
    const QString& runner,
    const QString& working,
    const QString& pipeline_config,
    const QProcessEnvironment& environment,
    int timeout_ms) {
  const QString config_path = game + "/_hockeymon/config.yaml";
  const QString sentence = "The selected calibration belongs to different inputs or geometry";
  // The operator's settings. Every save below is these with a Reference frame: a selection writes the
  // selected candidate's frame policy into the game's settings, and an operator who saves the earlier
  // settings again puts those controls back too.
  const YAML::Node settings = YAML::Load(read(config_path).toStdString());
  // What the desktop's save writes for a changed calibration input: the value, the record of the
  // inputs as saved, and a calibration that owes a Play.
  const auto save = [&](const char* reference) {
    YAML::Node config = YAML::Clone(settings);
    config["stitching"]["stitch_frame_time"] = reference;
    hm::stitching::RecordSavedStitchingCalibrationInputs(config);
    YAML::Node calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "pending";
    calibration["rink_mask_status"] = "pending";
    calibration["stale_from"] = "input";
    calibration["artifacts_invalidated"] = false;
    calibration["invalidation_id"] = QUuid::createUuid().toString(QUuid::WithoutBraces).toStdString();
    write(config_path, QByteArray::fromStdString(YAML::Dump(config)) + "\n");
  };
  const auto saved = [&] { return YAML::Load(read(config_path).toStdString()); };
  const auto reference = [&] { return saved()["stitching"]["stitch_frame_time"].as<std::string>(""); };
  const auto points_of = [&] { return saved()["hstream_ui"]["stitching_calibration"]["control_points"].as<int>(0); };
  const auto complete = [&] {
    return saved()["hstream_ui"]["stitching_calibration"]["status"].as<std::string>("") == "complete";
  };
  const auto record = [&] { return YAML::Dump(hm::stitching::RecordedStitchingCalibrationInputs(saved())); };
  // The published calibration's identity, empty while the game has none.
  const auto generation = [&] {
    QFile file(game + "/_hockeymon/" + hm::stitching::kStitchGenerationArtifact);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  // Candidates of these budgets, added in a dialog opened as the main window opens it with that
  // Reference frame displayed, then solved. `start` is their own first frame; empty leaves the field.
  const auto solve = [&](const char* displayed, const QString& points, const QString& frames, const QString& start) {
    StitchingExperimentDialog dialog(game, runner, working, pipeline_config, environment, 100, 1, displayed);
    dialog.show();
    widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText(points);
    widget<QLineEdit>(dialog, "stitchExperimentFrameCounts")->setText(frames);
    // Ordinary candidates: a count above one would otherwise add a baseline and a player search.
    widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(false);
    if (!start.isEmpty())
      widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText(start);
    auto* rows = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    const int before = rows->rowCount();
    add_options(dialog);
    const int added = rows->rowCount() - before;
    auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
    if (added != points.count(',') + 1)
      std::cerr << "Add answered: " << status->text().toStdString() << '\n';
    require(added == points.count(',') + 1, "Add did not queue one candidate for each budget");
    widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch complete."); }, timeout_ms),
        "The candidates did not complete");
    for (int row = before; row < rows->rowCount(); ++row) {
      if (rows->item(row, 5)->text() != "Ready")
        std::cerr << rows->item(row, 0)->text().toStdString() << ": " << rows->item(row, 5)->text().toStdString()
                  << '\n'
                  << widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->toPlainText().right(4000).toStdString()
                  << '\n';
      require(rows->item(row, 5)->text() == "Ready", "A candidate did not solve");
    }
  };
  struct Outcome {
    bool selected{false};
    QString status;
    QString log;
  };
  // Opens the dialog as the main window does, highlights the candidate made with that budget and presses
  // Use selected. A candidate is found by its budget: its number in the list is given anew at each open,
  // after the main calibration's when the game has a completed one.
  const auto use = [&](const char* displayed, const QString& points) {
    Outcome outcome;
    StitchingExperimentDialog dialog(
        game, runner, working, pipeline_config, environment, 100, 1, displayed, nullptr, [&] {
          outcome.selected = true;
        });
    dialog.show();
    auto* rows = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    int row = -1;
    for (int index = 0; index < rows->rowCount(); ++index)
      if (rows->item(index, 0)->text() != "Main calibration" && rows->item(index, 1)->text() == points)
        row = index;
    require(row >= 0, "A retained candidate is missing from the reopened dialog");
    rows->selectRow(row);
    auto* apply = widget<QPushButton>(dialog, "applyStitchExperimentButton");
    auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
    require(
        wait_until([&] { return apply->isEnabled(); }, 10000), "Use selected was not offered for a ready candidate");
    require(rows->currentRow() == row, "The highlighted candidate changed before Use selected was pressed");
    apply->click();
    require(
        wait_until(
            [&] {
              return outcome.selected ? !dialog.isVisible()
                                      : apply->isEnabled() && !status->text().startsWith("Publishing");
            },
            timeout_ms),
        "Use selected neither published nor answered");
    outcome.status = status->text();
    outcome.log = widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->toPlainText();
    require(outcome.selected != dialog.isVisible(), "A selection closes the dialog and a refusal leaves it open");
    std::cout << "Use selected on the candidate of " << points.toStdString() << " points, the game's saved record "
              << "holding Reference frame "
              << hm::stitching::RecordedStitchingCalibrationInputs(saved())["stitching"]["stitch_frame_time"]
                     .as<std::string>("")
              << ": " << (outcome.selected ? "selected" : "refused, \"" + outcome.status.toStdString() + "\"")
              << std::endl;
    return outcome;
  };
  const auto refused = [&](const Outcome& outcome) {
    return !outcome.selected && outcome.status == sentence &&
        outcome.log.contains("Candidate publication failed: FAILED_PRECONDITION: " + sentence);
  };

  // Two candidates under the operator's settings, with a first frame of their own.
  save("00:00:01");
  const std::string first_record = record();
  solve("00:00:01", "100,150", "1", "00:00:09");
  // The operator saves another Reference frame after the candidates were made.
  save("00:00:02");
  const std::string second_record = record();
  require(first_record != second_record, "A saved Reference frame must change the game's record");
  QByteArray kept = read(config_path);
  require(
      refused(use("00:00:02", "100")) && read(config_path) == kept && generation().isEmpty(),
      "A candidate made before a saved change must be refused in the one sentence, and nothing written");
  // A calibration made with the newer Reference frame completes: a candidate made under it is selected.
  solve("00:00:02", "120", "2", "");
  require(
      use("00:00:02", "120").selected && complete() && points_of() == 120 && reference() == "00:00:02" &&
          record() == second_record && !generation().isEmpty(),
      "A candidate made under the newer settings must be selected, and the record left as the operator saved it");
  kept = read(config_path);
  const QByteArray published = generation();
  require(
      refused(use("00:00:02", "150")) && read(config_path) == kept && generation() == published,
      "A completed calibration with the newer settings must not be replaced by an older candidate");
  // The earlier settings saved again: the first candidate, then the second. Each selection writes the
  // candidate's own first frame into the game's settings and leaves the record.
  save("00:00:01");
  require(record() == first_record, "The settings saved again must give the record the candidates carry");
  require(
      use("00:00:01", "100").selected && complete() && points_of() == 100 && reference() == "00:00:09" &&
          record() == first_record,
      "The settings saved back must select a candidate made under them, with its own first frame");
  require(
      use("00:00:09", "150").selected && complete() && points_of() == 150 && reference() == "00:00:09" &&
          record() == first_record,
      "A second candidate made under the same saved settings must be selected after the first");
  kept = read(config_path);
  require(
      refused(use("00:00:09", "120")) && read(config_path) == kept,
      "A candidate made under settings saved in between must be refused");
}

// The same with a runner that copies a solved calibration's files into the candidate.
void exercise_selection_after_saved_changes(const QString& game, const QString& root) {
  const QString working = root + "/late-selection-fixture";
  const QString fixtures = promotable_artifacts(working + "/artifacts");
  const QString runner = working + "/runner";
  write(runner, "#!/bin/sh\ncp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare the completing runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARTIFACTS", fixtures);
  exercise_selection_after_saved_changes(game, runner, working, game + "/_hockeymon/config.yaml", environment, 10000);
}

void exercise_completed_workflow_preview(const QString& game, const QString& root) {
  const QString working = root + "/workflow-preview-fixture";
  const QString screenshots = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  require(screenshots.isEmpty() || QDir().mkpath(screenshots), "Cannot prepare preview ownership screenshots");
  require(QDir().mkpath(working + "/scripts"), "Cannot create workflow preview fixture");
  write(working + "/scripts/hstream-workflow", "#!/bin/sh\necho '{\"profiles\":[]}'\n");
  require(
      QFile::setPermissions(
          working + "/scripts/hstream-workflow", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot isolate the initial workflow profile request");
  auto main_config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
  main_config["workflow"]["registry"] = working.toStdString();
  main_config["workflow"]["poll_interval_ms"] = 100;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(main_config)));
  const QString fixtures = promotable_artifacts(working + "/artifacts");
  const QString started = working + "/started";
  const QString release = working + "/release";
  const QString runner = working + "/runner";
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --enable-sinks=RENDER '*)\n"
      "exec \"$HSTREAM_TEST_BINARY\" --owned-preview-child \"$HM_GAME_DIR/$2\";;\nesac\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare workflow preview runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HSTREAM_TEST_ARTIFACTS", fixtures);
  environment.insert("HSTREAM_TEST_BINARY", QCoreApplication::applicationFilePath());
  environment.insert("HSTREAM_TEST_PREVIEW_STARTED", started);
  environment.insert("HSTREAM_TEST_PREVIEW_RELEASE", release);
  {
    StitchingExperimentDialog dialog(
        game, runner, working, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    dialog.show();
    add_options(dialog);
    widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
    require(
        wait_until(
            [&] { return widget<QLabel>(dialog, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
            10000),
        "Completed-workflow preview fixture did not calibrate");
  }
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open workflow preview store");
  auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok() && catalog->experiments.size() == 1, "Missing completed workflow preview fixture");
  auto record = catalog->experiments.front();
  record.workflow_id = "preview-workflow";
  record.workflow_directory = store->game_directory / "_hockeymon/workflows" / record.workflow_id;
  auto result = record.workspace;
  result.root = record.workflow_directory / "attempts/solve/workspace";
  result.game_directory = result.root / result.game_id;
  std::filesystem::create_directories(result.root);
  std::filesystem::copy(
      record.workspace.game_directory,
      result.game_directory,
      std::filesystem::copy_options::recursive | std::filesystem::copy_options::copy_symlinks);
  record.result_workspace = result;
  record.result_attempt_id = "solve";
  record.workflow_active = false;
  auto owner = hm::game_operation::LocalOwner("workflow", record.workflow_id, "preview-workflow-token");
  owner.workflow_directory = record.workflow_directory.string();
  {
    auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
    require(lock.ok() && (*lock)->Claim(owner).ok(), "Cannot claim completed workflow fixture");
  }
  hm::game_operation::RegisterAuthorization(store->game_directory, owner.token);
  require(SaveStitchingExperiment(*store, record).ok(), "Cannot adopt completed workflow preview fixture");
  {
    auto lock = hm::game_operation::Lock::Acquire(store->game_directory);
    require(
        lock.ok() && (*lock)->Release(owner.token, owner.revision, true).ok(),
        "Cannot release completed workflow fixture");
  }
  hm::game_operation::ForgetAuthorization(store->game_directory, owner.token);
  const QString workflow_state = working + "/state.json";
  const QString status_requested = working + "/status-requested";
  const QString status_release = working + "/status-release";
  environment.insert("HSTREAM_TEST_WORKFLOW_STATE", workflow_state);
  environment.insert("HSTREAM_TEST_STATUS_REQUESTED", status_requested);
  environment.insert("HSTREAM_TEST_STATUS_RELEASE", status_release);
  write(
      working + "/scripts/hstream-workflow",
      "#!/bin/sh\ncase \"$1\" in\nprofiles) echo '{\"profiles\":[]}' ;;\n"
      "status) touch \"$HSTREAM_TEST_STATUS_REQUESTED\"\n"
      "while [ ! -f \"$HSTREAM_TEST_STATUS_RELEASE\" ]; do sleep 0.01; done\n"
      "cat \"$HSTREAM_TEST_WORKFLOW_STATE\" ;;\nesac\n");
  require(
      QFile::setPermissions(
          working + "/scripts/hstream-workflow", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare completed workflow observer");
  write(workflow_state, R"({"workflow_id":"preview-workflow","state":"running","epoch":0,"revision":1,"nodes":[]})");
  for (const QString gesture : {"untouched", "click", "keyboard"}) {
    QFile::remove(status_requested);
    QFile::remove(status_release);
    bool received_snapshot = false;
    StitchingExperimentDialog dialog(
        game, runner, working, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    dialog.show();
    auto* tabs = widget<QTabWidget>(dialog, "stitchExperimentViewTabs");
    auto* rows = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    auto* workflow = dynamic_cast<StitchingWorkflow*>(widget<QWidget>(dialog, "stitchingWorkflowPane"));
    require(workflow != nullptr, "Missing typed workflow monitor");
    const auto update_snapshot = workflow->snapshotChanged;
    workflow->snapshotChanged = [&, update_snapshot](const QJsonObject& snapshot) {
      update_snapshot(snapshot);
      received_snapshot = true;
    };
    require(
        wait_until([&] { return QFile::exists(status_requested); }, 5000) && !received_snapshot &&
            tabs->currentIndex() == 0 && rows->rowCount() == 1 && rows->item(0, 5)->text() == "Ready",
        "Ready candidate must be available on initial Preview while workflow attachment is pending");
    if (gesture == "click") {
      const QPoint ready_row = rows->visualItemRect(rows->item(0, 0)).center();
      for (const auto event : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent click(
            event,
            ready_row,
            rows->viewport()->mapToGlobal(ready_row),
            Qt::LeftButton,
            event == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
            Qt::NoModifier);
        QApplication::sendEvent(rows->viewport(), &click);
      }
    } else if (gesture == "keyboard") {
      rows->setCurrentCell(-1, -1);
      rows->clearSelection();
      QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
      QApplication::sendEvent(rows, &down);
      require(rows->currentRow() == 0 && !rows->selectedItems().isEmpty(), "Keyboard did not select the ready row");
    }
    require(tabs->currentIndex() == 0, "Ready candidate interaction unexpectedly left Preview");
    write(status_release, "release");
    require(wait_until([&] { return received_snapshot; }, 5000), "Delayed workflow attachment did not complete");
    require(
        tabs->currentIndex() == (gesture == "untouched" ? 1 : 0),
        "Initial workflow attachment must respect an explicit ready-row choice, but otherwise select Workflow");
    require(!QFile::exists(started), "Selecting a ready candidate during attachment started playback");
    workflow->snapshotChanged = update_snapshot;
  }
  write(
      workflow_state,
      R"({"workflow_id":"preview-workflow","state":"succeeded","owner_released":true,"epoch":0,"revision":1,"nodes":[]})");
  const auto workspace_unowned = [&] {
    const auto current = hm::game_operation::Inspect(result.game_directory);
    if (absl::IsUnavailable(current.status()))
      return false;
    require(current.ok(), "Cannot inspect result workspace admission");
    return !current->has_value();
  };
  const auto main_unowned = [&] {
    const auto current = hm::game_operation::Inspect(store->game_directory);
    if (absl::IsUnavailable(current.status()))
      return false;
    require(current.ok(), "Cannot inspect main game admission");
    return !current->has_value();
  };
  const auto original_main_config = read(game + "/_hockeymon/config.yaml");
  const auto original_result_config =
      read(QString::fromStdString((result.game_directory / "_hockeymon/config.yaml").string()));
  for (const QString scenario : {"startup-stop", "normal", "failure", "forced-stop", "replay"}) {
    QFile::remove(started);
    QFile::remove(release);
    environment.insert("HSTREAM_TEST_PREVIEW_MODE", scenario);
    StitchingExperimentDialog dialog(
        game, runner, working, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
    dialog.show();
    widget<QTableWidget>(dialog, "stitchExperimentCandidates")->selectRow(0);
    widget<QCheckBox>(dialog, "stitchExperimentLoop")->setChecked(scenario == "replay");
    auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
    auto* stop = widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton");
    auto* apply = widget<QPushButton>(dialog, "applyStitchExperimentButton");
    require(
        wait_until([&] { return play->isEnabled(); }, 10000),
        "Completed workflow did not enable preview after reattach");
    AdmissionOwnershipObserver ownership([&] { return !workspace_unowned(); });
    play->installEventFilter(&ownership);
    apply->installEventFilter(&ownership);
    play->click();
    require(
        wait_until(
            [&] {
              return QFile::exists(started) &&
                  QJsonDocument::fromJson(read(started)).object()["sequence"].toInt() == 1 && stop->isEnabled();
            },
            10000),
        "Completed workflow preview failed to acquire separate local ownership");
    require(
        wait_until(
            [&] {
              const auto current = LoadStitchingExperimentStore(*store);
              return current.ok() && current->experiments.front().process_session_id > 0;
            },
            10000),
        "Started preview did not persist its process session");
    const auto running = LoadStitchingExperimentStore(*store);
    const auto admission = hm::game_operation::Inspect(store->game_directory);
    const auto candidate_admission = hm::game_operation::Inspect(result.game_directory);
    const auto child = QJsonDocument::fromJson(read(started)).object();
    require(
        running.ok() && running->experiments.front().process_session_id > 0 &&
            !running->experiments.front().process_token.empty() && admission.ok() && admission->has_value() &&
            (**admission).kind == "experiment" && candidate_admission.ok() && candidate_admission->has_value() &&
            QString::fromStdString((**candidate_admission).token) == child["owner_token"].toString() &&
            QFileInfo(child["game"].toString()).canonicalFilePath() ==
                QFileInfo(QString::fromStdString(result.game_directory.string())).canonicalFilePath(),
        "Completed workflow preview must own both main and the actual result workspace");
    if (scenario == "replay") {
      write(release, "0");
      require(
          wait_until(
              [&] {
                return QJsonDocument::fromJson(read(started)).object()["sequence"].toInt() == 2 && stop->isEnabled();
              },
              10000),
          "Preview loop did not start a second admitted result-workspace run");
      const auto replay_owner = hm::game_operation::Inspect(result.game_directory);
      require(
          replay_owner.ok() && replay_owner->has_value() && (**replay_owner).token != (**candidate_admission).token,
          "Replay must retire the prior candidate claim before admitting its next command");
    }
    if (scenario == "startup-stop" || scenario == "forced-stop" || scenario == "replay")
      stop->click();
    else
      write(release, scenario == "failure" ? "7" : "0");
    if (scenario == "startup-stop" || scenario == "forced-stop")
      require(
          !apply->isEnabled() && !workspace_unowned(),
          "Stop must not release candidate admission before cleanup proof");
    require(
        wait_until(
            [&] { return play->isEnabled() && apply->isEnabled() && workspace_unowned() && main_unowned(); }, 10000),
        "Completed workflow preview did not retire both main and candidate ownership after cleanup");
    require(
        !ownership.admitted_before_release,
        "Preview or promotion became available while the candidate workspace still had an admission owner");
    if (scenario == "startup-stop" && !screenshots.isEmpty())
      require(dialog.grab().save(screenshots + "/stopped-preview-ready.png"), "Cannot capture the stopped preview");
    catalog = LoadStitchingExperimentStore(*store);
    require(
        catalog.ok() && catalog->experiments.front().process_session_id == 0 &&
            catalog->experiments.front().process_token.empty() && catalog->experiments.front().state == "complete" &&
            catalog->experiments.front().workflow_id == record.workflow_id &&
            catalog->experiments.front().result_attempt_id == "solve" &&
            catalog->experiments.front().artifact_generation_id == record.artifact_generation_id &&
            catalog->experiments.front().result_workspace->game_directory == result.game_directory,
        "Preview success, failure or Stop changed the completed workflow result");
    require(
        read(game + "/_hockeymon/config.yaml") == original_main_config &&
            read(QString::fromStdString((result.game_directory / "_hockeymon/config.yaml").string())) ==
                original_result_config,
        "Preview cleanup must preserve both selected and candidate configuration");
  }
  for (const bool stale_owner : {false, true}) {
    bool promoted = false;
    bool screenshot_saved = true;
    StitchingExperimentDialog dialog(
        game, runner, working, game + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00", nullptr, [&] {
          promoted = true;
          if (!screenshots.isEmpty())
            screenshot_saved = dialog.grab().save(
                screenshots + (stale_owner ? "/stale-owner-promotion-succeeded.png" : "/promotion-succeeded.png"));
        });
    dialog.show();
    auto* rows = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
    rows->selectRow(rows->rowCount() - 1);
    auto* apply = widget<QPushButton>(dialog, "applyStitchExperimentButton");
    require(
        wait_until([&] { return apply->isEnabled(); }, 10000), "Stopped preview did not permit subsequent promotion");
    const QString source_state = QString::fromStdString((result.game_directory / "_hockeymon").string());
    QByteArray retained_owner;
    const QByteArray retained_config = read(source_state + "/config.yaml");
    const QByteArray retained_seam = read(source_state + "/seam_file.png");
    if (stale_owner) {
      auto orphan = hm::game_operation::LocalOwner("pipeline", "startup-preview", "orphaned-preview-token");
      orphan.process_id = 2147483647;
      {
        auto lock = hm::game_operation::Lock::Acquire(result.game_directory);
        require(lock.ok() && (*lock)->Claim(orphan).ok(), "Cannot model the retained candidate owner after Ready");
      }
      retained_owner = read(source_state + "/game-operation.yaml");
      require(
          hm::game_operation::Authorization(result.game_directory).empty(),
          "Recovery fixture must not authorize the orphaned candidate owner");
    }
    // A main-window reader can have the game's stitch lock when the promotion
    // worker starts. Let it go on the UI thread after the one click.
    auto reader = hm::stitching::lock_canvas_constraint_artifacts(store->game_directory);
    require(reader.ok(), "Cannot hold the main game's stitching artifacts");
    apply->click();
    QTimer::singleShot(150, &dialog, [&] { reader->reset(); });
    const bool completed = wait_until([&] { return promoted && !dialog.isVisible(); }, 10000);
    if (!completed)
      std::cerr << widget<QLabel>(dialog, "stitchExperimentStatus")->text().toStdString() << '\n'
                << widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->toPlainText().toStdString() << '\n';
    require(
        completed && screenshot_saved && dialog.result() == QDialog::Accepted && (stale_owner || workspace_unowned()) &&
            main_unowned(),
        "Use selected must publish the completed workflow result after preview cleanup and release admission");
    require(
        read(source_state + "/config.yaml") == retained_config &&
            read(source_state + "/seam_file.png") == retained_seam &&
            (!stale_owner || read(source_state + "/game-operation.yaml") == retained_owner),
        "Recovery promotion must preserve the source owner, configuration and published artifacts");
    const auto promoted_config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
    require(
        promoted_config["hstream_ui"]["stitching_calibration"]["status"].as<std::string>() == "complete" &&
            read(game + "/_hockeymon/autooptimiser_out.pto") == read(fixtures + "/autooptimiser_out.pto"),
        "Successful Use selected must publish the candidate's calibration and maps to main");
  }
}

void exercise_preview_and_promotion_failure(const QString& game, const QString& root) {
  const QString fixtures = root + "/synthetic-artifacts";
  require(QDir().mkpath(fixtures), "Cannot create synthetic artifacts");
  for (const char* name :
       {"mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"})
    require(
        cv::imwrite((fixtures + "/" + name).toStdString(), cv::Mat(8, 8, CV_16UC1, cv::Scalar(1))),
        "Cannot write TIFF fixture");
  require(
      cv::imwrite((fixtures + "/seam_file.png").toStdString(), cv::Mat(8, 8, CV_8UC1, cv::Scalar(255))),
      "Cannot write seam fixture");
  write(fixtures + "/hm_project.pto", "invalid promotion geometry");
  write(fixtures + "/autooptimiser_out.pto", "invalid promotion geometry");
  const QString runner = root + "/complete-runner.sh";
  const QString preview_release = root + "/preview-release";
  const QString preview_started = root + "/preview-started";
  const QString child_started = root + "/preview-child-started";
  const QString child_release = root + "/preview-child-release";
  const QString delayed_preview = root + "/delay-preview-cleanup";
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --enable-sinks=RENDER '*)\n"
      "if [ -f \"$HSTREAM_TEST_DELAY_PREVIEW\" ]; then\n"
      "  \"$HSTREAM_TEST_BINARY\" --preview-cleanup-child \"$HSTREAM_TEST_CHILD_STARTED\" "
      "\"$HSTREAM_TEST_CHILD_RELEASE\" &\nfi\n"
      "touch \"$HSTREAM_TEST_PREVIEW_STARTED\"\n"
      "while [ ! -f \"$HSTREAM_TEST_PREVIEW_RELEASE\" ]; do sleep 0.05; done\n"
      "exit \"$(cat \"$HSTREAM_TEST_PREVIEW_RELEASE\")\";;\nesac\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare completion runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/promotion-output");
  environment.insert("HSTREAM_TEST_ARTIFACTS", fixtures);
  environment.insert("HSTREAM_TEST_PREVIEW_RELEASE", preview_release);
  environment.insert("HSTREAM_TEST_PREVIEW_STARTED", preview_started);
  environment.insert("HSTREAM_TEST_BINARY", QCoreApplication::applicationFilePath());
  environment.insert("HSTREAM_TEST_DELAY_PREVIEW", delayed_preview);
  environment.insert("HSTREAM_TEST_CHILD_STARTED", child_started);
  environment.insert("HSTREAM_TEST_CHILD_RELEASE", child_release);
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();
  const auto original_config = read(game + "/_hockeymon/config.yaml");
  add_options(dialog);
  auto other = std::make_unique<StitchingExperimentDialog>(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 150, 1, "00:00:00");
  add_options(*other);
  require(
      widget<QTableWidget>(dialog, "stitchExperimentCandidates")->rowCount() == 1,
      "The first dialog should still display its original queue before Start");
  auto* remove = widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton");
  auto* tabs = widget<QTabWidget>(dialog, "stitchExperimentViewTabs");
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  require(tabs->currentIndex() == 1, "Starting a local batch must open Workflow");
  require(!remove->isEnabled(), "Removal must be disabled during batch execution");
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000), "Synthetic completion stalled");
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(
      table->rowCount() == 2 && table->item(0, 5)->text() == "Ready" && table->item(1, 5)->text() == "Ready",
      "Synthetic candidates must complete before testing removal and promotion failure");
  const auto idle = [&] {
    const auto owner = hm::game_operation::Inspect(game.toStdString());
    return owner.ok() && !owner->has_value();
  };
  require(wait_until(idle, 5000), "Completed local batch did not release the game");
  const QString catalog_path = game + "/_hockeymon/stitching-experiments/index.yaml";
  const auto completed_catalog = read(catalog_path);
  widget<QPushButton>(*other, "startStitchExperimentBatchButton")->click();
  auto* refreshed = widget<QTableWidget>(*other, "stitchExperimentCandidates");
  require(
      refreshed->item(0, 5)->text() == "Ready" && refreshed->item(1, 5)->text() == "Ready" &&
          !widget<QPushButton>(*other, "startStitchExperimentBatchButton")->isEnabled() && idle() &&
          read(catalog_path) == completed_catalog,
      "Starting from the other dialog must retain both completed solves and release its empty-batch claim");
  other.reset();
  require(tabs->currentIndex() == 1, "Batch completion must not steal the chosen Workflow tab");
  table->selectRow(1);
  tabs->setCurrentIndex(1);
  table->selectRow(0);
  require(tabs->currentIndex() == 0, "Selecting a different ready candidate must open Stitched preview");
  tabs->setCurrentIndex(1);
  const QPoint ready_row = table->visualItemRect(table->item(0, 0)).center();
  for (const auto event : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
    QMouseEvent click(
        event,
        ready_row,
        table->viewport()->mapToGlobal(ready_row),
        Qt::LeftButton,
        event == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
        Qt::NoModifier);
    QApplication::sendEvent(table->viewport(), &click);
  }
  require(tabs->currentIndex() == 0, "Clicking the selected ready candidate must open Stitched preview");
  for (const auto key : {Qt::Key_Return, Qt::Key_Space}) {
    tabs->setCurrentIndex(1);
    dialog.activateWindow();
    table->setFocus();
    QCoreApplication::processEvents();
    require(table->hasFocus() && table->currentRow() == 0, "Ready row must retain keyboard focus and selection");
    for (const auto event : {QEvent::KeyPress, QEvent::KeyRelease}) {
      QKeyEvent activate(event, key, Qt::NoModifier);
      QApplication::sendEvent(table, &activate);
    }
    require(
        tabs->currentIndex() == 0 && !QFile::exists(preview_started),
        "Return and Space on the selected ready row must open Preview without starting playback");
  }
  require(remove->isEnabled(), "Completed results must be removable after a batch");
  auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
  const WId target = video->winId();
  auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
  auto* stop = widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open completed history");
  const auto preview_owned = [&]() {
    const auto catalog = LoadStitchingExperimentStore(*store);
    require(catalog.ok(), "Cannot inspect preview ownership");
    return std::any_of(catalog->experiments.begin(), catalog->experiments.end(), [](const auto& candidate) {
      return candidate.process_session_id != 0 || !candidate.process_token.empty();
    });
  };
  // EnabledChange observes the synchronous NotRunning -> queued-completion
  // interval; an ordinary processEvents loop can drain it before assertions.
  AdmissionOwnershipObserver ownership(preview_owned);
  for (auto* control :
       {play,
        remove,
        widget<QPushButton>(dialog, "applyStitchExperimentButton"),
        widget<QPushButton>(dialog, "addStitchExperimentsToBatchButton")})
    control->installEventFilter(&ownership);
  widget<QCheckBox>(dialog, "stitchExperimentLoop")->setChecked(false);
  for (int exit_code : {0, 7, -1}) {
    QFile::remove(preview_release);
    QFile::remove(preview_started);
    play->click();
    require(
        wait_until([&] { return QFile::exists(preview_started) && stop->isEnabled(); }, 10000),
        "Preview fixture did not start");
    // The dialog records the process session when it handles the start, an
    // event pass after the runner may already have written its file.
    require(
        wait_until(
            [&] {
              const auto current = LoadStitchingExperimentStore(*store);
              return current.ok() && current->experiments.front().process_session_id > 0;
            },
            10000),
        "Started preview did not persist its process session");
    require(video->winId() == target, "Starting a preview must preserve its native target");
    require(!remove->isEnabled(), "Removal must be disabled during playback");
    const auto owner_before_tabs = hm::game_operation::Inspect(store->game_directory);
    const auto running_before_tabs = LoadStitchingExperimentStore(*store);
    require(
        owner_before_tabs.ok() && owner_before_tabs->has_value() && running_before_tabs.ok(),
        "Cannot inspect live preview ownership before changing tabs");
    tabs->setCurrentIndex(1);
    QCoreApplication::processEvents();
    require(stop->isEnabled() && preview_owned(), "Opening Workflow must leave the preview running");
    tabs->setCurrentIndex(0);
    QCoreApplication::processEvents();
    const auto owner_after_tabs = hm::game_operation::Inspect(store->game_directory);
    const auto running_after_tabs = LoadStitchingExperimentStore(*store);
    require(
        owner_after_tabs.ok() && owner_after_tabs->has_value() && running_after_tabs.ok() &&
            (**owner_after_tabs).token == (**owner_before_tabs).token &&
            running_after_tabs->experiments.front().process_session_id ==
                running_before_tabs->experiments.front().process_session_id &&
            video->winId() == target && stop->isEnabled(),
        "Changing tabs during playback must preserve the exact process owner and native target");
    check_external_preview(dialog);
    if (exit_code < 0) {
      auto* focus = widget<QToolButton>(dialog, "maximizeStitchExperimentButton");
      focus->click();
      require(
          !widget<QWidget>(dialog, "stitchExperimentCandidatePanel")->isVisible(), "Preview must focus before stop");
      stop->click();
      require(widget<QWidget>(dialog, "stitchExperimentCandidatePanel")->isVisible(), "Stop must restore the layout");
    } else
      write(preview_release, QByteArray::number(exit_code));
    require(wait_until([&] { return play->isEnabled(); }, 10000), "Preview did not release the native target");
    require(
        !preview_owned() && !ownership.admitted_before_release,
        "Preview completion must release durable ownership before enabling another preview, edit or promotion");
    require(remove->isEnabled(), "Removal must return after playback ends, fails, or is stopped");
    check_idle_preview(dialog);
    dialog.resize(dialog.size() + QSize(20, 10));
    check_idle_preview(dialog);
    require(video->winId() == target, "Finishing a preview must preserve its native target");
  }
#ifdef Q_OS_LINUX
  // A descendant that outlives the preview's runner keeps the preview's
  // ownership, and its exit must release that ownership without invalidating
  // the completed solve. Stop asks a running preview to finish on its standard
  // input, which this runner does not read: the release file written after
  // Stop is what ends the runner here. The process guard then retires what the
  // runner left with SIGTERM, which the descendant ignores, so the guard has
  // nothing to report until the descendant is released.
  struct ReleaseChild {
    QString path;
    ~ReleaseChild() {
      write(path, "release");
    }
  } release_child{child_release};
  write(delayed_preview, "delay");
  QFile::remove(preview_release);
  QFile::remove(preview_started);
  play->click();
  require(
      wait_until([&] { return QFile::exists(child_started) && stop->isEnabled(); }, 10000),
      "Delayed preview child did not start");
  stop->click();
  // The runner ends here. The descendant it left stays until it is released.
  write(preview_release, "0");
  QElapsedTimer cleanup_wait;
  cleanup_wait.start();
  // Looked at with the runner gone and the descendant alive, well before the
  // dialog's forced stop: a timer asks the guard for it about three seconds
  // after Stop, 2.85 s at the earliest, and it would end the descendant.
  require(wait_until([&] { return cleanup_wait.elapsed() >= 1000; }, 2500), "Cleanup wait stalled");
  auto* apply = widget<QPushButton>(dialog, "applyStitchExperimentButton");
  require(
      !play->isEnabled() && !apply->isEnabled() && preview_owned(),
      "A live unconfirmed preview descendant must retain ownership and block promotion");
  write(child_release, "release");
  const bool released = wait_until([&] { return play->isEnabled() && apply->isEnabled(); }, 10000);
  const QString screenshot_dir = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  if (!screenshot_dir.isEmpty())
    dialog.grab().save(screenshot_dir + "/stitch-preview-stopped.png");
  require(released, "Delayed preview cleanup must restore Play and Use selected without another solve");
  require(
      !preview_owned() && !ownership.admitted_before_release && table->item(0, 5)->text() == "Ready",
      "Stopping a delayed preview must preserve the ready result and release durable ownership first");
  QFile::remove(delayed_preview);
#endif
  const auto before = LoadStitchingExperimentStore(*store);
  require(before.ok() && before->experiments.size() == 2, "Completed history must be durable");
  const auto removed_directory = before->experiments.front().workspace.game_directory;
  const auto retained_directory = before->experiments.back().workspace.game_directory;
  auto* still = widget<QWidget>(dialog, "stitchExperimentStillPreview");
  for (const auto& path : {removed_directory, retained_directory}) {
    auto config = YAML::LoadFile((path / "_hockeymon/config.yaml").string());
    auto calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "complete";
    calibration.remove("stale_from");
    calibration.remove("artifacts_invalidated");
    write(
        QString::fromStdString((path / "_hockeymon/config.yaml").string()),
        QByteArray::fromStdString(YAML::Dump(config)));
    QImage image(800, 240, QImage::Format_RGB32);
    image.fill(path == removed_directory ? Qt::red : Qt::blue);
    require(image.save(QString::fromStdString((path / "_hockeymon/s.png").string())), "Cannot save candidate still");
  }
  auto shows = [&](Qt::GlobalColor color) {
    if (!still->isVisible())
      return false;
    const auto image = still->grab().toImage();
    return !image.isNull() && image.pixelColor(image.width() / 2, image.height() / 2) == QColor(color);
  };
  require(wait_until([&] { return shows(Qt::red); }, 10000), "Selected completed candidate must show its still");
  table->selectRow(1);
  require(still->isHidden(), "Switching candidate must immediately hide the previous still");
  require(wait_until([&] { return shows(Qt::blue); }, 10000), "Switching candidate must load its own image");
  QFile::remove(preview_release);
  QFile::remove(preview_started);
  play->click();
  require(still->isHidden(), "Play must clear the candidate still before process startup");
  require(wait_until([&] { return stop->isEnabled(); }, 10000), "Candidate playback did not start");
  write(preview_release, "0");
  require(wait_until([&] { return shows(Qt::blue); }, 10000), "Playback completion must restore selected candidate");
  table->selectRow(0);
  require(wait_until([&] { return shows(Qt::red); }, 10000), "Returning to the first candidate must restore its image");
  const auto index_path = QString::fromStdString((store->directory / "index.yaml").string());
  const auto original_index = read(index_path);
  remove_completed_experiments(dialog, false);
  require(
      table->rowCount() == 2 && read(index_path) == original_index &&
          std::filesystem::exists(removed_directory / "_hockeymon/mapping_0000.tif"),
      "Cancel must preserve completed rows, their catalog, and saved artifacts");
  remove_completed_experiments(dialog, true);
  const auto after = LoadStitchingExperimentStore(*store);
  require(
      table->rowCount() == 1 && after.ok() && after->experiments.size() == 1 &&
          !std::filesystem::exists(removed_directory) && std::filesystem::exists(retained_directory) &&
          read(game + "/_hockeymon/config.yaml") == original_config && read(game + "/left.mp4") == "left",
      "Confirmed removal must delete only the selected completed result");
  table->selectRow(0);
  answer_close_guard(dialog, "stitchExperimentCloseUse", true);
  require(
      wait_until([&] { return widget<QPushButton>(dialog, "applyStitchExperimentButton")->isEnabled(); }, 10000),
      "Failed promotion did not restore controls");
  require(
      dialog.isVisible() &&
          widget<QPlainTextEdit>(dialog, "stitchExperimentLog")->toPlainText().contains("publication failed"),
      "Failed promotion must retain the dialog and its results");
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
  require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Keeping results must close completed results");
  const auto retained_config_path = QString::fromStdString((retained_directory / "_hockeymon/config.yaml").string());
  const auto retained_config = read(retained_config_path);
  for (const QString scenario : {"pending", "changed-generation", "unconfirmed", "quarantined", "failed"}) {
    auto history = LoadStitchingExperimentStore(*store);
    require(history.ok() && history->experiments.size() == 1, "Cannot load preview recovery fixture");
    auto legacy = history->experiments.front();
    const auto original_generation = legacy.artifact_generation_id;
    legacy.state = scenario == "quarantined" || scenario == "unconfirmed" ? "quarantined" : "failed";
    legacy.failure = legacy.state == "quarantined" ? "Preview process group still active; workspace retained"
                                                   : "Previous run stopped before durable completion";
    legacy.process_session_id = scenario == "quarantined" ? 2147483647 : 0;
    legacy.process_token = legacy.state == "quarantined" ? "previous-preview-owner" : "";
    if (scenario == "changed-generation")
      legacy.artifact_generation_id = "different-committed-generation";
    if (scenario == "pending") {
      auto config = YAML::Load(retained_config.toStdString());
      config["hstream_ui"]["stitching_calibration"]["status"] = "pending";
      write(retained_config_path, QByteArray::fromStdString(YAML::Dump(config)));
    }
    require(SaveStitchingExperiment(*store, legacy).ok(), "Cannot save legacy preview failure");
    {
      StitchingExperimentDialog recovery(
          game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
      recovery.show();
      widget<QTableWidget>(recovery, "stitchExperimentCandidates")->selectRow(0);
      const bool expected = scenario == "failed" || scenario == "quarantined";
      require(
          widget<QPushButton>(recovery, "applyStitchExperimentButton")->isEnabled() == expected &&
              widget<QPushButton>(recovery, "previewStitchExperimentButton")->isEnabled() == expected,
          "Preview history recovery requires a stopped owner and the unchanged completed calibration");
      const auto saved = LoadStitchingExperimentStore(*store);
      require(
          saved.ok() && (saved->experiments.front().state == "complete") == expected,
          "Recovered preview completion must survive another reopen");
    }
    write(retained_config_path, retained_config);
    history = LoadStitchingExperimentStore(*store);
    require(history.ok(), "Cannot restore preview recovery fixture");
    auto ready = history->experiments.front();
    ready.state = "complete";
    ready.failure.clear();
    ready.process_session_id = 0;
    ready.process_token.clear();
    ready.artifact_generation_id = original_generation;
    require(SaveStitchingExperiment(*store, ready).ok(), "Cannot restore completed preview fixture");
  }
  StitchingExperimentDialog reopened(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  reopened.show();
  auto* restored = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
  require(restored->rowCount() == 1, "Reopening must retain the surviving completed result");
  restored->selectRow(0);
  require(
      widget<QPushButton>(reopened, "removeStitchExperimentFromBatchButton")->isEnabled(),
      "Completed results must be removable after reopening");
  remove_completed_experiments(reopened, true);
  const auto empty = LoadStitchingExperimentStore(*store);
  require(restored->rowCount() == 0 && empty.ok() && empty->experiments.empty(), "Last result must be removable");
  reopened.reject();
}

// A ROCm desktop starts the same launches, and its runner is the AMD application. That parser must
// take every option of them: one it does not know ends a candidate before it claims its game.
hm::program::AmdPipelineOptions amd_launch(const QString& arguments) {
  std::vector<std::string> words{"hstream-cli"};
  for (const auto& word : arguments.split(' ', Qt::SkipEmptyParts))
    words.push_back(word.toStdString());
  const auto parsed = hm::program::ParseAmdPipelineOptions(words, /*help=*/false);
  if (!parsed.ok())
    throw std::runtime_error("The AMD runner refuses a launch of the dialog: " + parsed.status().ToString());
  return *parsed;
}

// What the fake runner of exercise_player_scan_launch leaves in a baseline's game once it has copied
// the artifacts there: the rink mask a Players row's scan requires, bound to the output those
// artifacts give, as an automatic mask.
int publish_fixture_rink_mask(const QString& game) {
  const std::string directory = game.toStdString();
  if (!cv::imwrite(directory + "/_hockeymon/rink_mask_0.png", cv::Mat(8, 8, CV_8UC1, cv::Scalar(255))))
    return 3;
  const auto generation = hm::stitching::current_stitched_output_generation_id(directory);
  if (!generation.ok()) {
    std::cerr << "Rink mask fixture: " << generation.status() << '\n';
    return 4;
  }
  auto config = YAML::LoadFile(directory + "/_hockeymon/config.yaml");
  config["stitching"]["rink_mask_frame_time"] = "auto";
  config["rink"]["stitched_output_generation"] = *generation;
  write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  return 0;
}

// A Players row's scan is one more launch of the runner. No other case here reaches it: their
// baselines fail or have no rink mask. Here a fake runner completes the baseline with its mask, so
// the dialog starts the scan, and a ROCm desktop's runner must take that launch as it takes a solve.
void exercise_player_scan_launch(const QString& game, const QString& root) {
  const QString fixtures = root + "/scan-launch-artifacts";
  require(QDir().mkpath(fixtures), "Cannot create scan launch artifacts");
  for (const char* name :
       {"mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"})
    require(
        cv::imwrite((fixtures + "/" + name).toStdString(), cv::Mat(8, 8, CV_16UC1, cv::Scalar(1))),
        "Cannot write scan launch TIFF fixture");
  for (const char* name : {"mapping_0000.tif", "mapping_0001.tif"}) {
    TIFF* tiff = TIFFOpen((fixtures + "/" + name).toStdString().c_str(), "r+");
    require(tiff != nullptr, "Cannot open a scan launch TIFF fixture");
    TIFFSetField(tiff, TIFFTAG_XRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_YRESOLUTION, 1.0f);
    TIFFSetField(tiff, TIFFTAG_XPOSITION, 0.0f);
    TIFFSetField(tiff, TIFFTAG_YPOSITION, 0.0f);
    const bool written = TIFFRewriteDirectory(tiff);
    TIFFClose(tiff);
    require(written, "Cannot place a scan launch TIFF fixture");
  }
  require(
      cv::imwrite((fixtures + "/seam_file.png").toStdString(), cv::Mat(8, 8, CV_8UC1, cv::Scalar(255))),
      "Cannot write scan launch seam fixture");
  write(fixtures + "/hm_project.pto", "scan launch fixture geometry");
  write(fixtures + "/autooptimiser_out.pto", "scan launch fixture geometry");
  const QString captured = root + "/scan-launch-args";
  const QString runner = root + "/scan-launch-runner.sh";
  // The scan is recorded and fails; the baseline before it is completed with its rink mask.
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --stitching-player-scan-output='*)\n"
      "printf '%s' \"$*\" > \"$HSTREAM_TEST_CAPTURED_ARGS\"\nexit 7;;\nesac\n"
      "printf '%s' \"$*\" > \"$HSTREAM_TEST_CAPTURED_ARGS.baseline\"\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n"
      "exec \"$HSTREAM_TEST_BINARY\" --publish-fixture-rink-mask \"$HM_GAME_DIR/$2\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare scan launch runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/scan-launch-output");
  environment.insert("HSTREAM_TEST_ARTIFACTS", fixtures);
  environment.insert("HSTREAM_TEST_CAPTURED_ARGS", captured);
  environment.insert("HSTREAM_TEST_BINARY", QCoreApplication::applicationFilePath());
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  dialog.show();
  QCoreApplication::processEvents();
  auto* players = widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames");
  auto* duration = widget<QSpinBox>(dialog, "stitchExperimentPlayerScanDuration");
  require(players->isChecked(), "The scan launch fixture needs player selection");
  duration->setValue(45);
  widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText("-00:00:03");
  add_options(dialog);
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(
      table->rowCount() == 2 && table->item(0, 0)->text().startsWith("Baseline") &&
          table->item(1, 0)->text().startsWith("Players"),
      "The scan launch fixture queues a baseline and its Players row");
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 30000),
      "The scan launch batch did not finish");
  require(
      table->item(0, 5)->text() == "Ready",
      ("The fixture baseline did not complete with its rink mask: " + table->item(0, 5)->text()).toStdString().c_str());
  require(
      QFile::exists(captured) && table->item(1, 5)->text().contains("Runner exited 7"),
      ("The Players row did not start its scan: " + table->item(1, 5)->text()).toStdString().c_str());
  const QString launch = read(captured);
  require(!root.contains(' '), "The launch fixture needs paths without spaces");
  require(
      !launch.contains("--stitching-calibration-only") && !launch.contains("--clean-expected-invalidation-id") &&
          !launch.contains("--stitch-frame-time") && launch.contains("--enable-sinks=FAKE"),
      "A scan reads a completed baseline: it is no calibration and names no owner");
  const auto scan = amd_launch(launch);
  require(
      scan.player_scan_output && QString::fromStdString(*scan.player_scan_output).contains("/player-scan-") &&
          scan.player_scan_interval_ms == 500 && scan.player_scan_frame_count == 2 &&
          scan.limit == uint64_t{45} * 1000000000 && scan.sinks == std::set<std::string>{"FAKE"} &&
          !scan.calibration_only && !scan.materialize_selected_frames && !scan.expected_invalidation &&
          !scan.saved_stitch_time && scan.preview_windows.empty() && !scan.realtime,
      "The AMD runner must read a Players row's scan as a bounded scan of two pairs into a report");
  // The dialog always freezes a Playback start, so its scans are the wrapping kind.
  require(
      scan.player_scan_reference == "-00:00:03" && scan.player_scan_playback_start.has_value() && !scan.start,
      "The AMD runner must read the scan's reference and its frozen Playback start");
  const auto baseline = amd_launch(read(captured + ".baseline"));
  require(
      baseline.calibration_only && baseline.calibration_with_mask && !baseline.player_scan_output,
      "The AMD runner must read the scan's baseline as a stitching-only solve with its ice mask");
  table->selectRow(0);
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
  require(wait_until([&] { return !dialog.isVisible(); }, 5000), "Scan launch dialog did not close");
}

// Seam blend is a render-time choice, so the dialog offers it as a preview control rather than a
// matrix axis: switching it replays the selected candidate against the calibration it already has.
void exercise_blend_preview(const QString& game, const QString& root) {
  write(
      game + "/_hockeymon/config.yaml",
      "game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\n"
      "stitching: {blend_mode: laplacian, blend_feather_fraction: 0.05}\n"
      "pipeline: {hmstitcher: {private-properties: {blend_mode: Alpha, blend_feather_fraction: 0.2}}}\n");
  const QString captured = root + "/blend-preview-args";
  const QString runner = root + "/blend-runner.sh";
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --enable-sinks=RENDER '*)\n"
      "printf '%s' \"$*\" > \"$HSTREAM_TEST_CAPTURED_ARGS\"\nexit 0;;\nesac\n"
      "printf '%s' \"$*\" > \"$HSTREAM_TEST_CAPTURED_ARGS.calibration\"\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare blend runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/blend-output");
  environment.insert("HSTREAM_TEST_ARTIFACTS", root + "/synthetic-artifacts");
  environment.insert("HSTREAM_TEST_CAPTURED_ARGS", captured);
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();

  auto* blend = widget<QComboBox>(dialog, "stitchExperimentBlendMode");
  auto* feather = widget<QDoubleSpinBox>(dialog, "stitchExperimentBlendFeather");
  auto* feather_row = widget<QWidget>(dialog, "stitchExperimentBlendFeatherRow");
  require(
      blend->currentData().toString() == "alpha" && feather->value() == 0.2,
      "The dialog must open on the seam blend the game already has");
  require(!feather_row->isHidden(), "The feather width must be visible for alpha");
  blend->setCurrentIndex(blend->findData("laplacian"));
  require(feather_row->isHidden(), "The feather width must disappear for laplacian");

  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100");
  add_options(dialog);
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000), "Blend batch stalled");
  require(
      read(captured + ".calibration").contains("--options=stitching.blend_mode=laplacian"),
      "Calibration must receive the chosen blend so inherited offline modes cannot reject startup");
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(table->rowCount() == 1, "Blend fixture must produce one candidate");
  table->selectRow(0);
  widget<QCheckBox>(dialog, "stitchExperimentLoop")->setChecked(false);
  auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");

  const auto preview_arguments = [&] {
    QFile::remove(captured);
    play->click();
    require(wait_until([&] { return QFile::exists(captured) && play->isEnabled(); }, 10000), "Blend preview stalled");
    return read(captured);
  };

  auto* first = widget<QLineEdit>(dialog, "stitchExperimentStartFrames");
  first->setText("00:00:12.125");
  first->editingFinished();
  auto* passage = widget<QTimeEdit>(dialog, "stitchExperimentPreviewStart");
  passage->setTime(QTime(0, 0));
  const QString laplacian_args = preview_arguments();
  require(laplacian_args.contains("--start-time=00:00:12.125"), "Play must resolve a passage reset to zero");
  require(
      laplacian_args.contains("--options=stitching.blend_mode=laplacian"),
      "The preview must carry the selected seam blend");
  require(!laplacian_args.contains("blend_feather_fraction"), "A mode without a width must not send one");
  // The calibration is unchanged by any of this, which is the point of offering blend here.
  require(laplacian_args.contains("--stitching-calibration-only"), "The preview must stay a stitching-only graph");
  require(laplacian_args.contains("--render-realtime"), "Candidate playback must request normal speed");

  blend->setCurrentIndex(blend->findData("alpha"));
  feather->setValue(0.3);
  passage->setTime(QTime(0, 1, 3));
  const QString alpha_args = preview_arguments();
  require(alpha_args.contains("--start-time=00:01:03"), "Play must use an explicit nonzero passage start");
  require(
      alpha_args.contains("--options=stitching.blend_mode=alpha,stitching.blend_feather_fraction=0.3"),
      "Alpha must carry both the mode and its width");

  // The fixture's paths hold no space, so each launch splits back into its arguments.
  require(!root.contains(' '), "The launch fixture needs paths without spaces");
  const auto solve = amd_launch(read(captured + ".calibration"));
  require(
      solve.calibration_only && solve.sinks == std::set<std::string>{"FAKE"} && solve.expected_invalidation &&
          solve.saved_stitch_time && solve.limit == uint64_t{1000000000} && !solve.realtime &&
          solve.preview_windows.empty(),
      "The AMD runner must read a candidate solve as an owned stitching-only run of one second into a fake sink");
  const auto replay = amd_launch(alpha_args);
  require(
      replay.calibration_only && replay.sinks == std::set<std::string>{"RENDER"} && replay.realtime &&
          replay.preview_windows.count("stitched") == 1 && replay.preview_active == "stitched" && replay.start &&
          replay.limit && !replay.expected_invalidation,
      "The AMD runner must read a candidate preview as paced stitching-only playback in the Stitched window");

  answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
  require(wait_until([&] { return !dialog.isVisible(); }, 5000), "Blend dialog did not close");

  write(game + "/_hockeymon/config.yaml", "stitching: {blend_mode: multiblend}\n");
  StitchingExperimentDialog unsupported(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  auto* unsupported_mode = widget<QComboBox>(unsupported, "stitchExperimentBlendMode");
  require(
      unsupported_mode->currentData().toString() == "multiblend" &&
          unsupported_mode->currentText().contains("not supported"),
      "Unsupported modes must remain visible rather than silently selecting Laplacian");
  unsupported_mode->setCurrentIndex(unsupported_mode->findData("laplacian"));
  require(
      unsupported_mode->currentData().toString() == "laplacian",
      "Selecting Laplacian must replace the unsupported initial choice");

  write(game + "/_hockeymon/config.yaml", "stitching: {blend_mode: alpha, blend_feather_fraction: 1.5}\n");
  StitchingExperimentDialog invalid(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  require(
      !widget<QComboBox>(invalid, "stitchExperimentBlendMode")->isEnabled() &&
          widget<QLabel>(invalid, "stitchExperimentStatus")->text().contains("Cannot load seam blend"),
      "Invalid blend values must be reported rather than clamped to another preview setting");
}

// Stop and Close ask a running preview to end on its standard input. The AMD application executes
// a command when its line ends, where the NVIDIA one takes each byte, so this runner waits for the
// line. A command it never gets leaves it running until the dialog's forced stop three seconds
// later, which kills it before it can say how it ended.
void exercise_line_command_stop(const QString& game, const QString& root) {
  const QString started = root + "/line-runner-started";
  const QString ended = root + "/line-runner-ended";
  const QString runner = root + "/line-runner.sh";
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --enable-sinks=RENDER '*)\n"
      ": > \"$HSTREAM_TEST_LINE_STARTED\"\n"
      "if IFS= read -r command && [ \"$command\" = q ]; then : > \"$HSTREAM_TEST_LINE_ENDED\"; fi\n"
      "exit 0;;\nesac\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare the line-command runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/line-command-output");
  environment.insert("HSTREAM_TEST_ARTIFACTS", root + "/synthetic-artifacts");
  environment.insert("HSTREAM_TEST_LINE_STARTED", started);
  environment.insert("HSTREAM_TEST_LINE_ENDED", ended);
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();
  add_options(dialog);
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000), "Line-command batch stalled");
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(
      table->rowCount() == 1 && table->item(0, 5)->text() == "Ready",
      "The line-command fixture must produce one ready candidate");
  table->selectRow(0);
  widget<QCheckBox>(dialog, "stitchExperimentLoop")->setChecked(false);
  auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
  auto* stop = widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton");
  const auto start_preview = [&] {
    QFile::remove(started);
    QFile::remove(ended);
    play->click();
    // The forced stop counts from the command, so send it to a runner that is already reading.
    require(
        wait_until([&] { return QFile::exists(started) && stop->isEnabled(); }, 10000),
        "Line-command preview did not start");
  };
  start_preview();
  stop->click();
  require(
      wait_until([&] { return play->isEnabled() && !stop->isEnabled(); }, 10000), "Line-command preview did not stop");
  require(
      QFile::exists(ended) && table->item(0, 5)->text() == "Ready",
      "Stop must end a preview runner that takes its commands by the line, not leave it to the forced stop");

  start_preview();
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", false);
  require(wait_until([&] { return !dialog.isVisible(); }, 10000), "Closing during a line-command preview stalled");
  require(
      QFile::exists(ended),
      "Close must end a preview runner that takes its commands by the line, not leave it to the forced stop");
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open the line-command history");
  const auto saved = LoadStitchingExperimentStore(*store);
  require(
      saved.ok() && saved->experiments.size() == 1 && saved->experiments.front().state == "complete" &&
          saved->experiments.front().failure.empty() && saved->experiments.front().process_session_id == 0 &&
          saved->experiments.front().process_token.empty(),
      "Closing during a preview must keep the completed candidate and no process owner");
}

// A stop written while a preview's runner is still starting is not lost: it waits in the runner's
// standard input until the runner reads its commands. This runner sleeps before it reads. The dialog
// asks for a runner to be killed three seconds after Stop, and the process guard, which the request
// wakes, acts on that at once. So a runner that starts for a second and a half ends by the command,
// and one that starts for eight has been killed, five seconds earlier, before it read anything.
void exercise_starting_runner_stop(const QString& game, const QString& root) {
  const QString started = root + "/starting-runner-started";
  const QString ended = root + "/starting-runner-ended";
  const QString startup = root + "/starting-runner-startup";
  const QString runner = root + "/starting-runner.sh";
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --enable-sinks=RENDER '*)\n"
      ": > \"$HSTREAM_TEST_LINE_STARTED\"\n"
      "sleep \"$(cat \"$HSTREAM_TEST_STARTUP\")\"\n"
      "if IFS= read -r command && [ \"$command\" = q ]; then : > \"$HSTREAM_TEST_LINE_ENDED\"; fi\n"
      "exit 0;;\nesac\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot prepare the starting runner");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/starting-runner-output");
  environment.insert("HSTREAM_TEST_ARTIFACTS", root + "/synthetic-artifacts");
  environment.insert("HSTREAM_TEST_LINE_STARTED", started);
  environment.insert("HSTREAM_TEST_LINE_ENDED", ended);
  environment.insert("HSTREAM_TEST_STARTUP", startup);
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();
  add_options(dialog);
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, 10000), "Starting-runner batch stalled");
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(
      table->rowCount() == 1 && table->item(0, 5)->text() == "Ready",
      "The starting-runner fixture must produce one ready candidate");
  table->selectRow(0);
  widget<QCheckBox>(dialog, "stitchExperimentLoop")->setChecked(false);
  auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
  auto* stop = widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton");
  struct Startup {
    const char* seconds;
    bool reads_in_time;
  };
  for (const auto& [seconds, reads_in_time] : {Startup{"1.5", true}, Startup{"8", false}}) {
    write(startup, seconds);
    QFile::remove(started);
    QFile::remove(ended);
    play->click();
    // The runner says it started before it sleeps: the command below is written while it starts.
    require(
        wait_until([&] { return QFile::exists(started) && stop->isEnabled(); }, 10000),
        "Starting-runner preview did not start");
    stop->click();
    require(
        wait_until([&] { return play->isEnabled() && !stop->isEnabled(); }, 20000),
        "Starting-runner preview did not stop");
    require(table->item(0, 5)->text() == "Ready", "Stopping a preview must keep its candidate ready");
    if (reads_in_time)
      require(
          QFile::exists(ended),
          "A stop written while a preview's runner starts must wait for the runner to read it, not be lost");
    else
      require(
          !QFile::exists(ended),
          "A preview runner that has not read its stop command four seconds after Stop must have been killed");
  }
  answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
  require(wait_until([&] { return !dialog.isVisible(); }, 10000), "Starting-runner dialog did not close");
}

void exercise_completed_dependency_removal(const QString& game, const QString& root) {
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open dependency-removal store");
  std::vector<StoredStitchingExperiment> rows;
  for (int sequence = 1; sequence <= 4; ++sequence) {
    // Each retained session starts at sequence 1. Reopening must resolve the
    // durable workspace keys before computing the transitive removal scope.
    const auto workspace = CreateStitchingExperimentWorkspace(
        game.toStdString(), store->directory / "sessions" / std::to_string(sequence), {100, 1, "00:00:00"}, 1);
    require(workspace.ok(), "Cannot create completed dependency fixture");
    StoredStitchingExperiment record;
    record.workspace = *workspace;
    record.sequence = 1;
    record.state = "complete";
    record.artifact_generation_id = "generation-" + std::to_string(sequence);
    if (sequence == 2) {
      record.baseline_sequence = 1;
      record.baseline_workspace_key =
          rows.back().workspace.game_directory.lexically_relative(store->directory).string();
    } else if (sequence == 3) {
      record.selection_owner_sequence = 1;
      record.selection_owner_workspace_key =
          rows.back().workspace.game_directory.lexically_relative(store->directory).string();
    }
    require(SaveStitchingExperiment(*store, record).ok(), "Cannot persist completed dependency fixture");
    rows.push_back(record);
  }
  StitchingExperimentDialog dialog(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      100,
      1,
      "00:00:00");
  dialog.show();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(table->rowCount() == 4, "All completed dependency fixtures must restore");
  table->selectRow(0);
  const auto index_path = QString::fromStdString((store->directory / "index.yaml").string());
  const auto original_index = read(index_path);
  remove_completed_experiments(dialog, false, 2);
  require(table->rowCount() == 4 && read(index_path) == original_index, "Cancel must preserve dependent results");
  remove_completed_experiments(dialog, true, 2);
  const auto remaining = LoadStitchingExperimentStore(*store);
  require(
      table->rowCount() == 1 && remaining.ok() && remaining->experiments.size() == 1 &&
          remaining->experiments.front().workspace.game_directory == rows.back().workspace.game_directory,
      "Removal must cascade through both dependency types across sessions and preserve unrelated results");
  for (size_t index = 0; index < rows.size(); ++index)
    require(
        std::filesystem::exists(rows[index].workspace.game_directory) == (index == rows.size() - 1),
        "Only the unrelated completed workspace should survive");
  table->selectRow(0);
  remove_completed_experiments(dialog, true);
  dialog.reject();
}

void exercise_stale_completed_removal(const QString& game, const QString& root) {
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open stale-removal store");
  const auto workspace = CreateStitchingExperimentWorkspace(
      game.toStdString(), store->directory / "sessions" / "stale", {100, 1, "00:00:00"}, 1);
  require(workspace.ok(), "Cannot create stale-removal fixture");
  StoredStitchingExperiment record;
  record.workspace = *workspace;
  record.sequence = 1;
  record.state = "queued";
  require(SaveStitchingExperiment(*store, record).ok(), "Cannot persist queued stale-removal fixture");
  StitchingExperimentDialog dialog(
      game,
      "/bin/false",
      root,
      root + "/_hockeymon/config.yaml",
      QProcessEnvironment::systemEnvironment(),
      100,
      1,
      "00:00:00");
  dialog.show();
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  require(table->rowCount() == 1, "Stale dialog must retain the queued row");
  table->selectRow(0);
  // Simulate another dialog completing the row after this dialog restored it.
  record.state = "complete";
  record.artifact_generation_id = "newly-completed-generation";
  require(SaveStitchingExperiment(*store, record).ok(), "Cannot publish concurrent completed result");
  const auto index_path = QString::fromStdString((store->directory / "index.yaml").string());
  const auto completed_index = read(index_path);
  widget<QPushButton>(dialog, "removeStitchExperimentFromBatchButton")->click();
  require(
      table->rowCount() == 1 && read(index_path) == completed_index &&
          std::filesystem::exists(workspace->game_directory) &&
          widget<QLabel>(dialog, "stitchExperimentStatus")->text().contains("confirm removal"),
      "Stale queued deletion must preserve and reload newly completed results for confirmation");
  table->selectRow(0);
  remove_completed_experiments(dialog, false);
  require(read(index_path) == completed_index, "Cancel after stale-row refresh must preserve the completed result");
  remove_completed_experiments(dialog, true);
  require(
      table->rowCount() == 0 && !std::filesystem::exists(workspace->game_directory),
      "Refreshed completed results may be removed after confirmation");
  dialog.reject();
}

void write_browse_inspection(const QString& directory, const QString& invalidation_id, const QString& game) {
  require(QDir().mkpath(directory), "Cannot create browse inspection directory");
  for (const char* name : {"left_0.jpg", "right_0.jpg"})
    require(
        cv::imwrite((directory + "/" + name).toStdString(), cv::Mat(24, 32, CV_8UC3, cv::Scalar(40, 90, 140))),
        "Cannot write browse thumbnail fixture");
  write(
      directory + "/frames.yaml",
      QString("version: 1\ninvalidation_id: %1\nexpected_pair_count: 1\npairs:\n  - index: 0\n"
              "    left: {path: %2/left.mp4, source_seconds: 0.5}\n"
              "    right: {path: %2/right.mp4, source_seconds: 0.5}\n")
          .arg(invalidation_id)
          .arg(game)
          .toUtf8());
}

// A running batch owns the GPU and the store, not the operator's attention.
// Finished candidates stay selectable, inspectable and readable throughout.
void exercise_inspection_during_batch(const QString& game, const QString& root) {
  const QString fixtures = root + "/browse-artifacts";
  require(QDir().mkpath(fixtures), "Cannot create browse artifacts");
  for (const char* name :
       {"mapping_0000.tif",
        "mapping_0000_x.tif",
        "mapping_0000_y.tif",
        "mapping_0001.tif",
        "mapping_0001_x.tif",
        "mapping_0001_y.tif"})
    require(
        cv::imwrite((fixtures + "/" + name).toStdString(), cv::Mat(8, 8, CV_16UC1, cv::Scalar(1))),
        "Cannot write browse TIFF fixture");
  require(
      cv::imwrite((fixtures + "/seam_file.png").toStdString(), cv::Mat(8, 8, CV_8UC1, cv::Scalar(255))),
      "Cannot write browse seam fixture");
  write(fixtures + "/hm_project.pto", "browse fixture geometry");
  write(fixtures + "/autooptimiser_out.pto", "browse fixture geometry");
  const QString runner = root + "/browse-runner.sh";
  const QString holding = root + "/browse-holding";
  const QString release = root + "/browse-release";
  const QString preview_started = root + "/browse-preview-started";
  const QString preview_release = root + "/browse-preview-release";
  // The middle candidate holds the batch open; the others complete at once.
  // A preview likewise holds until released, so its fences can be observed.
  write(
      runner,
      "#!/bin/sh\ncase \" $* \" in\n*' --enable-sinks=RENDER '*)\n"
      "printf '%s' \"$HM_MAX_CONTROL_POINTS\" > \"$HSTREAM_TEST_PREVIEW_STARTED\"\n"
      "while [ ! -f \"$HSTREAM_TEST_PREVIEW_RELEASE\" ]; do sleep 0.05; done\nexit 0;;\nesac\n"
      "echo \"solving with $HM_MAX_CONTROL_POINTS control points\"\n"
      "if [ \"$HM_MAX_CONTROL_POINTS\" = \"150\" ]; then\n"
      "  touch \"$HSTREAM_TEST_HOLDING\"\n"
      "  while [ ! -f \"$HSTREAM_TEST_RELEASE\" ]; do sleep 0.05; done\n"
      "fi\n"
      "cp \"$HSTREAM_TEST_ARTIFACTS\"/* \"$HM_GAME_DIR/$2/_hockeymon/\"\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot make browse runner executable");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/browse-output");
  environment.insert("HSTREAM_TEST_ARTIFACTS", fixtures);
  environment.insert("HSTREAM_TEST_HOLDING", holding);
  environment.insert("HSTREAM_TEST_RELEASE", release);
  environment.insert("HSTREAM_TEST_PREVIEW_STARTED", preview_started);
  environment.insert("HSTREAM_TEST_PREVIEW_RELEASE", preview_release);
  // A completed main calibration gives the matrix a row that is complete and
  // has both inspection data and a still, yet must stay fenced for the whole
  // batch: its workspace is the selected game itself.
  const QString main_inspection = game + "/_hockeymon/calibration-frame-inspection/fixture-main";
  write_browse_inspection(main_inspection, "fixture-main", game);
  QImage main_still(320, 180, QImage::Format_RGB32);
  main_still.fill(Qt::cyan);
  require(main_still.save(game + "/_hockeymon/s.png"), "Cannot write browse main still fixture");
  {
    auto config = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
    auto calibration = config["hstream_ui"]["stitching_calibration"];
    calibration["status"] = "complete";
    calibration["invalidation_id"] = "fixture-main";
    calibration["control_points"] = 100;
    calibration["frame_count"] = 1;
    write(game + "/_hockeymon/config.yaml", QByteArray::fromStdString(YAML::Dump(config)));
  }
  StitchingExperimentDialog dialog(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 1, "00:00:00");
  dialog.show();
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("100,150,200");
  add_options(dialog);
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  auto* inspect = widget<QPushButton>(dialog, "inspectStitchExperimentFramesButton");
  auto* view_log = widget<QPushButton>(dialog, "viewStitchExperimentRunnerLogButton");
  auto* still = widget<QWidget>(dialog, "stitchExperimentStillPreview");
  require(
      table->rowCount() == 4 && table->item(0, 0)->text() == "Main calibration",
      "Browse fixture must offer the main calibration and three candidates");
  widget<QPushButton>(dialog, "startStitchExperimentBatchButton")->click();
  require(
      wait_until([&] { return QFile::exists(holding) && table->item(1, 5)->text() == "Ready"; }, 30000),
      "The first candidate did not finish before the second held the batch");

  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot open the running batch's history");
  const auto catalog = LoadStitchingExperimentStore(*store);
  require(catalog.ok(), "Cannot read the running batch's history");
  require(catalog->experiments.size() == 3, "The running batch must have three catalog rows");
  // Every row gets inspection data and a still, so a disabled Inspect button or
  // a hidden still can only mean the fence caught it, never missing data.
  QImage saved_still(320, 180, QImage::Format_RGB32);
  saved_still.fill(Qt::magenta);
  bool wrote_finished = false;
  for (const auto& row : catalog->experiments) {
    const QString directory = QString::fromStdString(row.workspace.game_directory.string());
    write_browse_inspection(
        directory + "/_hockeymon/calibration-frame-inspection/" + QString::fromStdString(row.workspace.invalidation_id),
        QString::fromStdString(row.workspace.invalidation_id),
        game);
    require(saved_still.save(directory + "/_hockeymon/s.png"), "Cannot write browse still fixture");
    wrote_finished |= row.workspace.settings.control_points == 100;
  }
  require(wrote_finished, "The finished candidate is missing from the catalog");

  const auto shows_still = [&]() {
    if (!still->isVisible())
      return false;
    const auto image = still->grab().toImage();
    return !image.isNull() && image.pixelColor(image.width() / 2, image.height() / 2) == QColor(Qt::magenta);
  };
  table->selectRow(1);
  QCoreApplication::processEvents();
  const QString screenshot_dir = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  if (!screenshot_dir.isEmpty()) {
    dialog.resize(1800, 1000);
    widget<QSplitter>(dialog, "stitchExperimentSplitter")->setSizes({1000, 760});
    (void)wait_until(shows_still, 5000);
    require(dialog.grab().save(screenshot_dir + "/qt-batch-browse.png"), "Cannot capture batch browsing");
  }
  require(table->isEnabled(), "A running batch must leave the candidate table selectable");
  require(
      table->currentRow() == 1 && table->item(2, 5)->text() == "Calibrating…",
      "Selecting a finished candidate must hold while another one calibrates");
  require(inspect->isEnabled(), "A finished candidate's frames must stay inspectable during a batch");
  require(view_log->isEnabled(), "A finished candidate's retained runner log must stay readable during a batch");
  require(
      inspect->toolTip().startsWith("Show the exact camera pairs"),
      "An inspectable row must not claim its workspace is in use");
  for (const char* name :
       {"addStitchExperimentsToBatchButton",
        "startStitchExperimentBatchButton",
        "removeStitchExperimentFromBatchButton",
        "clearStitchExperimentBatchButton",
        "previewStitchExperimentButton",
        "applyStitchExperimentButton"})
    require(!widget<QPushButton>(dialog, name)->isEnabled(), "Browsing during a batch must not unlock its actions");

  bool inspected = false;
  QTimer::singleShot(0, &dialog, [&]() {
    if (auto* viewer = dialog.findChild<QDialog*>("stitchExperimentFrameInspector")) {
      auto* frames = viewer->findChild<QTableWidget*>("stitchExperimentSelectedFrames");
      auto* edit = viewer->findChild<QPushButton*>("stitchExperimentEditMatches");
      inspected = frames && frames->rowCount() == 1 && edit && !edit->isEnabled();
      viewer->accept();
    }
  });
  inspect->click();
  require(inspected, "The inspector must open during a batch with matching editing still disabled");

  // Row 2 is calibrating and row 3 is queued; row 0 is the main calibration,
  // which is complete and has its own frames and still, so only its own branch
  // of the fence can be hiding them.
  for (const int busy_row : {2, 3, 0}) {
    table->selectRow(busy_row);
    QCoreApplication::processEvents();
    require(
        !inspect->isEnabled() && inspect->toolTip().startsWith("This candidate's workspace is in use"),
        "A calibrating, queued or main row must not be inspectable during a batch, and must say why");
  }
  // Only the main row carries the still half of this: rows 2 and 3 are not
  // complete, so their stills stay hidden whatever the fence decides.
  table->selectRow(0);
  require(
      !wait_until([&] { return still->isVisible(); }, 1500),
      "The main calibration must not show its saved still during a batch");
  // The still is a native child on X11. Its previous size can come back
  // while it is hidden between candidates, without a resize of the host.
  auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
  const QSize previous_size = video->size() / 2;
  table->selectRow(1);
  still->resize(previous_size);
  require(wait_until(shows_still, 10000), "A finished candidate's saved still must appear during a batch");
  if (!screenshot_dir.isEmpty())
    require(dialog.grab().save(screenshot_dir + "/selected-still.png"), "Cannot capture the selected candidate");
  const auto fills_preview = [&] {
    return still->geometry() == video->rect() &&
        (!still->windowHandle() || still->windowHandle()->size() == video->size());
  };
  require(fills_preview(), "A selected still must fill its host on first show without resizing the dialog");
  // A delayed native resize can also arrive just after the image is shown.
  still->resize(previous_size);
  require(wait_until(fills_preview, 1000) && shows_still(), "A late resize must not leave a small corner preview");

  const QPoint center = table->visualItemRect(table->item(1, 0)).center();
  require(table->indexAt(center).row() == 1, "The ready row must be hit-testable for the double-click check");
  const auto double_click_ready_row = [&]() {
    for (const auto type :
         {QEvent::MouseButtonPress,
          QEvent::MouseButtonRelease,
          QEvent::MouseButtonDblClick,
          QEvent::MouseButtonRelease}) {
      QMouseEvent click(
          type,
          center,
          table->viewport()->mapToGlobal(center),
          Qt::LeftButton,
          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
          Qt::NoModifier);
      QApplication::sendEvent(table->viewport(), &click);
    }
    QCoreApplication::processEvents();
  };
  const QString batch_status = status->text();
  double_click_ready_row();
  // The status is the discriminator, not the missing process:
  // claim_local_operation() would refuse mid-batch anyway, but only after
  // start_preview had reported that it was validating artifacts.
  require(
      !wait_until([&] { return QFile::exists(preview_started); }, 1000) && shows_still() &&
          status->text() == batch_status,
      "Double-clicking a finished row during a batch must not start playback or disturb the dialog");

  write(release, "go");
  require(wait_until([&] { return status->text().startsWith("Batch complete."); }, 30000), "Held batch did not finish");
  // This is the assertion that carries the removed selectRow(): candidate 3
  // launched while row 1 was selected, and must have left it alone.
  require(
      table->currentRow() == 1 && table->item(3, 5)->text() == "Ready",
      "Later candidates must run without taking the operator's selection");

  // A live preview fences inspection and the still for every row, not just the
  // one playing: the inspector offers match editing, which claims this
  // dialog's operation and would then save nothing.
  auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
  auto* stop = widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton");
  require(wait_until([&] { return play->isEnabled(); }, 10000), "Play did not return after the batch");
  play->click();
  // Artifact validation runs on a worker and the table is live, so the
  // selection can move before it finishes. Moving it in this same main-thread
  // turn lands strictly before the worker's completion slot.
  table->selectRow(3);
  QCoreApplication::processEvents();
  // The fixture truncates before it writes, so read the value inside the wait.
  require(
      wait_until([&] { return read_if_present(preview_started) == "100" && stop->isEnabled(); }, 20000),
      "Playback must replay the candidate whose artifacts were validated, not the row selected meanwhile");
  // A finished row that is not the one playing: only a whole-dialog fence
  // disables it, and it has to be disabled, because the inspector offers
  // match editing and saving that would start a batch over the live preview.
  table->selectRow(3);
  QCoreApplication::processEvents();
  require(
      !inspect->isEnabled() && !still->isVisible(),
      "A live preview must fence inspection and the saved still on every row");
  write(preview_release, "go");
  require(wait_until([&] { return play->isEnabled(); }, 20000), "Preview did not release the dialog");
  require(wait_until([&] { return inspect->isEnabled(); }, 10000), "Inspection did not return after playback");

  answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
  require(wait_until([&] { return !dialog.isVisible(); }, 10000), "Browse dialog did not close");
}

void exercise_player_cancellation(const QString& game, const QString& root) {
  // A shell fixture remains running without interpreting the runner arguments.
  const QString runner = root + "/waiting-runner.sh";
  write(runner, "#!/bin/sh\nexec sleep 30\n");
  require(
      QFile::setPermissions(runner, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner),
      "Cannot make waiting runner executable");
  auto environment = QProcessEnvironment::systemEnvironment();
  environment.insert("HM_OUTPUT_WORK_DIR", root + "/cancellation-output");
  StitchingExperimentDialog waiting(
      game, runner, root, root + "/_hockeymon/config.yaml", environment, 100, 2, "00:00:00");
  waiting.show();
  widget<QCheckBox>(waiting, "stitchExperimentPreferPlayerFrames")->setChecked(true);
  add_options(waiting);
  widget<QPushButton>(waiting, "startStitchExperimentBatchButton")->click();
  auto* cancel = widget<QPushButton>(waiting, "cancelStitchExperimentsButton");
  require(wait_until([&] { return cancel->isEnabled(); }, 1000), "Bootstrap never became cancellable");
  cancel->click();
  auto* status = widget<QLabel>(waiting, "stitchExperimentStatus");
  require(
      wait_until([&] { return status->text().startsWith("Batch cancelled."); }, 10000),
      "Cancellation did not stop the owned process session");
  auto* table = widget<QTableWidget>(waiting, "stitchExperimentCandidates");
  require(
      table->item(0, 5)->text() == "Cancelled" && table->item(1, 5)->text() == "Cancelled",
      "Cancelled bootstrap must never advance its automatic candidate");
  waiting.reject();
  require(wait_until([&] { return !waiting.isVisible(); }, 1000), "Cancelled player dialog did not close");
}

// Use a real saved panorama and open both modal readers while the next
// calibration is running. Selection and the saved image must survive idle.
QImage inspect_finished_candidate(StitchingExperimentDialog& dialog, int row, bool idle) {
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  auto* inspect = widget<QPushButton>(dialog, "inspectStitchExperimentFramesButton");
  auto* view_log = widget<QPushButton>(dialog, "viewStitchExperimentRunnerLogButton");
  auto* still = widget<QWidget>(dialog, "stitchExperimentStillPreview");
  if (!idle)
    table->selectRow(row);
  require(
      wait_until([&] { return still->isVisible() && inspect->isEnabled() && view_log->isEnabled(); }, 10000),
      "Selected result did not expose a panorama, frames and runner log");
  require(table->currentRow() == row, "Completed candidate lost the selection");
  const auto candidate = table->item(row, 0)->text();
  const auto image = still->grab().toImage();
  require(!image.isNull() && image.width() > 0 && image.height() > 0, "Could not capture the selected panorama");
  bool varied = false;
  for (int y = 0; y < image.height() && !varied; y += 8)
    for (int x = 0; x < image.width(); x += 8)
      if (image.pixel(x, y) != image.pixel(0, 0)) {
        varied = true;
        break;
      }
  require(varied, "Selected panorama is blank");
  const auto directory = qEnvironmentVariable("HSTREAM_TEST_SCREENSHOT_DIR");
  if (!directory.isEmpty())
    require(image.save(directory + (idle ? "/idle.png" : "/busy.png")), "Could not save panorama capture");
  bool inspected = false;
  QTimer::singleShot(0, &dialog, [&] {
    if (auto* viewer = dialog.findChild<QDialog*>("stitchExperimentFrameInspector")) {
      auto* frames = viewer->findChild<QTableWidget*>("stitchExperimentSelectedFrames");
      auto* edit = viewer->findChild<QPushButton*>("stitchExperimentEditMatches");
      const auto loaded = [&](const char* name) {
        auto* view = static_cast<CalibrationFrameView*>(viewer->findChild<QGraphicsView*>(name));
        return view && !view->pixmap().isNull();
      };
      inspected = viewer->windowTitle() == "Calibration frames — " + candidate && frames && frames->rowCount() == 1 &&
          loaded("stitchExperimentSelectedLeft") && loaded("stitchExperimentSelectedRight") && edit &&
          edit->text() == "Edit matches…" && edit->isEnabled() == idle;
      viewer->accept();
    }
  });
  inspect->click();
  require(inspected, "Expected one frame pair and match editing only after completion");
  bool solved = false;
  QTimer::singleShot(0, &dialog, [&] {
    if (auto* viewer = dialog.findChild<QDialog*>("stitchExperimentRunnerLogViewer")) {
      auto* text = viewer->findChild<QPlainTextEdit*>("stitchExperimentRetainedRunnerLog");
      solved = viewer->windowTitle() == "Runner output — " + candidate && text &&
          text->toPlainText().contains("HSTREAM_CALIBRATION");
      viewer->accept();
    }
  });
  view_log->click();
  require(solved, "Selected candidate did not retain the calibration log");
  require(table->currentRow() == row, "Inspection changed the selected candidate");
  if (!idle)
    require(table->item(row + 1, 5)->text() == "Calibrating…", "Sibling finished before inspection");
  std::cout << "Inspected " << (idle ? "idle" : "busy") << " panorama, calibration log and frames" << std::endl;
  return image;
}

// The real modes read two facts from the runner's output, which each backend's runner states in
// its own words. The NVIDIA application ends a run with "App run successful"; the AMD application
// ends one with the number of frames every output took.
bool runner_completed(const QString& output) {
  static const QRegularExpression amd("HSTREAM_AMD_COMPLETE frames=[1-9]");
  return output.contains("App run successful") || amd.match(output).hasMatch();
}

// The Stitched channel's first picture. The message begins with a capital on AMD.
bool preview_presented(const QString& output) {
  static const QRegularExpression ready(
      "HSTREAM_PREVIEW channel=stitched status=ready generation=\\d+ message=[Ff]irst GPU frame presented");
  return ready.match(output).hasMatch();
}

// A passage the dialog showed: its runner reported the first picture and ended the run itself.
// A progress record is no evidence of a picture. The AMD runner prints one for every frame its
// outputs take, whether or not a window showed it.
bool preview_passage_presented(const QString& passage) {
  return preview_presented(passage) && runner_completed(passage);
}

// The dialog's log keeps its last 4,000 lines and drops the oldest. An offset into its text is
// where a passage began only while it has dropped none. Past that the checks of a passage would
// start at some later line, so they stop here with a reason of their own.
QString log_since(const QPlainTextEdit* log, qsizetype offset) {
  if (log->maximumBlockCount() > 0 && log->blockCount() >= log->maximumBlockCount())
    throw std::runtime_error(
        "The dialog's log is at its " + std::to_string(log->maximumBlockCount()) +
        " lines, where it drops the oldest; the text since a passage began can no longer be told");
  return log->toPlainText().mid(offset);
}

// How a cancelled candidate's runner ended, by the dialog's line for it: "Candidate N: Cancelled;
// Runner exited S", with " (crashed)" after it when the process the dialog started died itself. The
// row reads Cancelled for a runner that ended by the interrupt, and also for one that ignored it, was
// killed and was then confirmed stopped. A runner that ended by the interrupt left with a status of
// its own, which is this build's runner's: 130 from the AMD application, 0 from the NVIDIA one. A
// killed runner has 128 plus its signal. A batch's first such line is its solving candidate's: a
// queued row is cancelled without one.
#ifdef HSTREAM_USE_HIP
constexpr const char* kInterruptedRunnerStatus = "130";
#else
constexpr const char* kInterruptedRunnerStatus = "0";
#endif

struct CancelledRunner {
  QString line;
  bool by_interrupt{false};
};

CancelledRunner cancelled_runner(const QString& log) {
  static const QRegularExpression cancelled_line(
      "^Candidate \\d+: Cancelled; Runner exited (\\d+)( \\(crashed\\))?$", QRegularExpression::MultilineOption);
  const auto ending = cancelled_line.match(log);
  return {
      ending.captured(0),
      ending.hasMatch() && ending.captured(2).isEmpty() && ending.captured(1) == kInterruptedRunnerStatus};
}

// A reading of the dialog's log that goes on across its 4,000 lines. The log drops its oldest lines
// in an edit of its own, at its start. This counts the characters dropped, so a place in the log is
// the number of characters written before it, and the text since a place is whole until the log has
// dropped part of it. A batch with a player scan and three shown passages writes more than 4,000
// lines through the AMD runner, which prints a record for every frame.
class LogReader {
 public:
  explicit LogReader(const QPlainTextEdit* log) : log_(log) {
    connection_ = QObject::connect(
        log->document(), &QTextDocument::contentsChange, log, [this](int from, int removed, int added) {
          if (from == 0 && removed > added)
            dropped_ += removed - added;
        });
  }
  ~LogReader() {
    QObject::disconnect(connection_);
  }
  LogReader(const LogReader&) = delete;
  LogReader& operator=(const LogReader&) = delete;

  // Where the log ends now.
  qsizetype place() const {
    return dropped_ + log_->toPlainText().size();
  }
  // Whether the log still holds everything written since `place`.
  bool holds(qsizetype place) const {
    return place >= dropped_;
  }
  QString since(qsizetype place) const {
    if (!holds(place))
      throw std::runtime_error(
          "The dialog's log has dropped lines written since a passage began: one passage wrote more than its " +
          std::to_string(log_->maximumBlockCount()) + " lines");
    return log_->toPlainText().mid(place - dropped_);
  }

 private:
  const QPlainTextEdit* log_;
  qsizetype dropped_ = 0;
  QMetaObject::Connection connection_;
};

// The reader on a log of three lines. The case appends whole lines where the dialog writes with a
// cursor; the log drops its oldest lines, and reports that, the same way for both.
void exercise_log_reader() {
  QPlainTextEdit log;
  log.setMaximumBlockCount(3);
  const LogReader reader(&log);
  log.appendPlainText("one");
  log.appendPlainText("two");
  const qsizetype after_two = reader.place();
  require(reader.since(after_two).isEmpty(), "Nothing was written since the place just taken");
  log.appendPlainText("three");
  require(reader.since(after_two) == "\nthree", "The text since a place is what was written after it");
  // The log now drops a line for each one written. A place after the dropped lines still reads whole.
  log.appendPlainText("four");
  require(
      log.toPlainText() == "two\nthree\nfour" && reader.holds(after_two) && reader.since(after_two) == "\nthree\nfour",
      "The text since a place is whole after the log dropped an older line");
  log.appendPlainText("five\nsix");
  require(
      log.toPlainText() == "four\nfive\nsix" && !reader.holds(after_two),
      "A place the log has dropped is no longer held");
  const qsizetype after_six = reader.place();
  log.appendPlainText("seven");
  log.appendPlainText("eight");
  require(
      reader.holds(after_six) && reader.since(after_six) == "\nseven\neight",
      "The text since a place survives the log dropping older lines");
  log.appendPlainText("nine");
  log.appendPlainText("ten");
  log.appendPlainText("eleven");
  bool refused = false;
  try {
    reader.since(after_six);
  } catch (const std::runtime_error&) {
    refused = true;
  }
  require(!reader.holds(after_six) && refused, "A passage longer than the log must be refused");
  log.clear();
  log.appendPlainText("twelve");
  require(reader.since(reader.place()).isEmpty() && reader.place() > after_six, "A cleared log keeps counting");
}

// The real modes need a GPU and run by hand, so what they read from a runner is held here on each
// runner's own lines.
void exercise_runner_records() {
  const QString amd_progress =
      "HSTREAM_PROGRESS processed_ns=399354171 total_ns=5000000000 remaining_ns=4600645829 eta_ns=9773269880 "
      "speed_x=0.470738 fps=28.216041 fps_avg=21.038588 fraction=0.079871 stage=0 instance=aggregate instances=1 "
      "generation=0\n";
  const QString amd_picture =
      "HSTREAM_PREVIEW channel=stitched status=ready generation=1 message=First GPU frame presented "
      "resolution=1904x624\n";
  const QString amd_end = "HSTREAM_AMD_COMPLETE frames=300 track-observations=0\n";
  const QString nvidia_picture =
      "HSTREAM_PREVIEW channel=stitched status=ready generation=1 message=first GPU frame presented "
      "resolution=1920x628\n";
  const QString nvidia_progress = "**PERF:  59.94 (59.90)\t\n";
  const QString nvidia_end = "App run successful\n";
  require(
      preview_passage_presented(amd_picture + amd_progress + amd_end) &&
          preview_passage_presented(nvidia_picture + nvidia_progress + nvidia_end),
      "A passage with its first picture and its runner's end record must read as presented");
  require(
      !preview_passage_presented(amd_progress + amd_end) && !preview_passage_presented(nvidia_progress + nvidia_end),
      "A passage whose runner reported no first picture must not read as presented");
  require(
      !preview_passage_presented(amd_picture + amd_progress) &&
          !preview_passage_presented(nvidia_picture + nvidia_progress),
      "A passage whose runner printed no end record must not read as presented");
  require(
      !preview_presented(QString(amd_picture).replace("channel=stitched", "channel=program")) &&
          !preview_presented(QString(amd_picture).replace("status=ready", "status=activated")),
      "Only the Stitched channel's ready record is a candidate's first picture");
  require(
      !runner_completed("HSTREAM_AMD_COMPLETE frames=0 track-observations=0\n"),
      "An AMD run that took no frame must not read as complete");
  QPlainTextEdit log;
  log.setMaximumBlockCount(3);
  log.appendPlainText("one");
  log.appendPlainText("two");
  require(log_since(&log, 4) == "two", "The text since an offset starts there while the log has dropped no line");
  log.appendPlainText("three");
  log.appendPlainText("four");
  bool refused = false;
  try {
    log_since(&log, 4);
  } catch (const std::runtime_error&) {
    refused = true;
  }
  require(refused, "The text since an offset must be refused once the log drops lines");
  const auto cancelled = [](const QString& status) -> QString {
    return "HSTREAM_CALIBRATION stage=features status=started\nCandidate 2: Cancelled; Runner exited " + status +
        "\nBatch cancelled.\n";
  };
  const QString own = kInterruptedRunnerStatus;
  const QString other = own == "130" ? "0" : "130";
  require(
      cancelled_runner(cancelled(own)).by_interrupt &&
          cancelled_runner(cancelled(own)).line == "Candidate 2: Cancelled; Runner exited " + own,
      "A cancelled runner that left with this build's interrupt status ended by the interrupt");
  require(
      !cancelled_runner(cancelled(other)).by_interrupt,
      "The other backend's interrupt status is not this build's runner's");
  require(
      !cancelled_runner(cancelled("137")).by_interrupt && !cancelled_runner(cancelled("143")).by_interrupt &&
          cancelled_runner(cancelled("137")).line == "Candidate 2: Cancelled; Runner exited 137",
      "A cancelled runner that was killed did not end by the interrupt");
  require(
      !cancelled_runner(cancelled(own + " (crashed)")).by_interrupt,
      "A process that died itself did not end by the interrupt");
  require(
      !cancelled_runner("Batch cancelled.\n").by_interrupt && cancelled_runner("Batch cancelled.\n").line.isEmpty() &&
          !cancelled_runner("Candidate 1: Process group still active; workspace retained; Runner exited " + own + "\n")
               .by_interrupt &&
          !cancelled_runner("note Candidate 1: Cancelled; Runner exited " + own + "\n").by_interrupt,
      "Only the dialog's own line for a cancelled candidate says how its runner ended");
  require(
      cancelled_runner(cancelled("137") + cancelled(own)).line == "Candidate 2: Cancelled; Runner exited 137" &&
          !cancelled_runner(cancelled("137") + cancelled(own)).by_interrupt,
      "The first line for a cancelled candidate is the solving one's");
}

// After a cancelled batch: no candidate's private game and not the selected game is claimed; with
// `processes`, no candidate records a process owner either.
bool experiment_games_released(const QString& game, bool processes) {
  const auto store = OpenStitchingExperimentStore(game.toStdString());
  require(store.ok(), "Cannot read the cancelled workspace");
  const auto saved = LoadStitchingExperimentStore(*store);
  if (!saved.ok())
    return false;
  for (const auto& candidate : saved->experiments) {
    const auto owner = hm::game_operation::Inspect(candidate.workspace.game_directory);
    if (!owner.ok() || owner->has_value())
      return false;
    if (processes && (candidate.process_session_id != 0 || !candidate.process_token.empty()))
      return false;
  }
  const auto selected = hm::game_operation::Inspect(game.toStdString());
  return selected.ok() && !selected->has_value();
}

void exercise(
    const QString& game,
    const QString& runner,
    const QString& repo,
    bool gpu,
    const QString& log_path,
    bool player_selection = false,
    bool browse = false,
    bool preview_recovery = false,
    bool cancel_solve = false,
    bool accept_retained_cancel = false,
    bool cancel_scan = false) {
  const QString anchor = player_selection ? qEnvironmentVariable("HSTREAM_TEST_PLAYER_ANCHOR", "00:00:00") : "00:00:00";
  const QByteArray original_config = read(game + "/_hockeymon/config.yaml");
  const QStringList original_files = QDir(game).entryList(QDir::Files);
  bool selected = false;
  QTemporaryDir experiment_cache;
  require(experiment_cache.isValid(), "Cannot create isolated experiment output for test");
  auto experiment_environment = QProcessEnvironment::systemEnvironment();
  experiment_environment.insert("HM_OUTPUT_WORK_DIR", experiment_cache.path());
  QMainWindow main_window;
  main_window.setWindowTitle("Stitching experiment test owner");
  main_window.resize(800, 600);
  main_window.show();
  StitchingExperimentDialog dialog(
      game,
      runner,
      repo,
      repo + "/configs/ds_hockey_app_config.yaml",
      experiment_environment,
      100,
      1,
      anchor,
      &main_window,
      [&] { selected = true; },
      qEnvironmentVariable("HSTREAM_TEST_PLAYBACK_START", "00:00:00"));
  dialog.setWindowModality(Qt::WindowModal);
  auto* log = widget<QPlainTextEdit>(dialog, "stitchExperimentLog");
  struct SaveLog {
    QPlainTextEdit* log;
    QString path;
    void save() const {
      if (!path.isEmpty()) {
        QFile file(path);
        if (file.open(QIODevice::WriteOnly))
          file.write(log->toPlainText().toUtf8());
      }
    }
    ~SaveLog() {
      save();
    }
  } save_log{log, log_path};
  // Declared after the dialog and before any runner writes: it counts what the log drops from here on.
  const LogReader log_reader(log);
  QTimer log_timer;
  QObject::connect(&log_timer, &QTimer::timeout, &dialog, [&] { save_log.save(); });
  if (!log_path.isEmpty())
    log_timer.start(2000);
  dialog.show();
  dialog.raise();
  QCoreApplication::processEvents();
  if (!gpu) {
    exercise_layout(dialog);
    const int rows_before = widget<QTableWidget>(dialog, "stitchExperimentCandidates")->rowCount();
    widget<QLineEdit>(dialog, "stitchExperimentControlPoints")->setText("9");
    add_options(dialog);
    require(
        widget<QTableWidget>(dialog, "stitchExperimentCandidates")->rowCount() == rows_before,
        "Nine control points must fail validation");
  }
  widget<QLineEdit>(dialog, "stitchExperimentControlPoints")
      ->setText(gpu ? qEnvironmentVariable("HSTREAM_TEST_STITCHING_CONTROL_POINTS", "100,150") : "10,150");
  widget<QLineEdit>(dialog, "stitchExperimentFrameCounts")->setText(player_selection ? "2" : "1");
  widget<QLineEdit>(dialog, "stitchExperimentStartFrames")->setText(anchor);
  if (player_selection) {
    widget<QCheckBox>(dialog, "stitchExperimentPreferPlayerFrames")->setChecked(true);
    bool parsed_duration = false;
    const int scan_seconds = qEnvironmentVariable("HSTREAM_TEST_PLAYER_SCAN_SECONDS", "10").toInt(&parsed_duration);
    require(parsed_duration && scan_seconds >= 1 && scan_seconds <= 300, "Invalid test player scan duration");
    widget<QSpinBox>(dialog, "stitchExperimentPlayerScanDuration")->setValue(scan_seconds);
  }
  auto* start = widget<QPushButton>(dialog, "startStitchExperimentBatchButton");
  auto* table = widget<QTableWidget>(dialog, "stitchExperimentCandidates");
  const int initial_rows = table->rowCount();
  add_options(dialog);
  add_options(dialog);
  const int expected_rows = initial_rows + (player_selection ? 3 : 2);
  require(table->rowCount() == expected_rows && start->isEnabled(), "Queue must deduplicate without running");
  require(read(game + "/_hockeymon/config.yaml") == original_config, "Queue changed source config");
  start->click();
  auto* status = widget<QLabel>(dialog, "stitchExperimentStatus");
  if (cancel_scan) {
    // Stop the batch while the player scan's runner holds the baseline's private game and the
    // GPU, then start the batch again: a cancelled scan reports no selection and writes no report,
    // its baseline stays ready, and nothing stays claimed or blocks a retry.
    require(player_selection, "Only a batch that prefers player-rich frames scans");
    auto* cancel = widget<QPushButton>(dialog, "cancelStitchExperimentsButton");
    const int scanning_row = initial_rows + 1;
    const qsizetype batch_began = log_reader.place();
    qsizetype scan_began = -1;
    require(
        wait_until(
            [&] {
              if (scan_began < 0 && table->item(scanning_row, 5)->text() == "Scanning players…")
                scan_began = log_reader.place();
              // The stitcher names itself once it has loaded the baseline's maps: the scan's graph
              // is then built.
              return scan_began >= 0 && cancel->isEnabled() &&
                  log_reader.since(scan_began).contains("HSTREAM_STITCHER class=");
            },
            900000),
        "The player scan never began");
    // Two seconds on, the graph has left its preroll and the recording is being read through it.
    wait_until([] { return false; }, 2000);
    require(
        !log_reader.since(scan_began).contains("HSTREAM_PLAYER_FRAME_SCAN observations="),
        "The player scan finished before it could be cancelled: give it a longer search");
    cancel->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch cancelled."); }, 120000),
        "Cancellation did not stop the scan's runner");
    const auto reports = [&] {
      QStringList found;
      QDirIterator walk(
          game + "/_hockeymon/stitching-experiments", QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
      while (walk.hasNext()) {
        walk.next();
        // A report, or the temporary file one is written to: the same name with a suffix.
        if (walk.fileName().startsWith("player-scan-"))
          found << walk.filePath();
      }
      return found;
    };
    require(
        !log_reader.since(batch_began).contains("HSTREAM_PLAYER_FRAME_SCAN observations=") && reports().isEmpty(),
        "A cancelled scan must report no selection and leave no report, whole or partial");
    require(
        table->item(initial_rows, 5)->text() == "Ready" && table->item(initial_rows + 2, 5)->text() == "Cancelled",
        "A cancelled scan must keep its baseline ready and cancel the candidate that was queued behind it");
    const auto released = [&](bool processes) { return experiment_games_released(game, processes); };
    // A runner that is still alive three seconds after the interrupt is killed. Where the dialog
    // cannot then confirm that its whole process group stopped, it keeps the workspace and says so
    // in the row. That outcome passes only for a caller that said it expects it.
    const QString scanned = table->item(scanning_row, 5)->text();
    if (scanned.startsWith("Process group still active")) {
      require(
          accept_retained_cancel,
          "The scan's runner outlived the dialog's stop and was killed, and its workspace is retained. "
          "--gpu-player-cancel-accept-retained accepts that outcome");
      require(
          wait_until([&] { return released(false); }, 60000),
          "A scan that was killed left the baseline's game or the selected game claimed");
      require(read(game + "/_hockeymon/config.yaml") == original_config, "Cancellation changed source config");
      std::cout << "The scan's runner outlived the dialog's stop and was killed; its workspace is retained and "
                   "no game stays claimed"
                << std::endl;
      return;
    }
    require(scanned == "Cancelled", "A cancelled batch must cancel the candidate whose scan was running");
    require(
        wait_until([&] { return released(true); }, 60000), "A cancelled scan left a process owner or a claimed game");
    require(read(game + "/_hockeymon/config.yaml") == original_config, "Cancellation changed source config");
    std::cout << "Cancelled the player scan; no report, no process owner and no claim remain" << std::endl;
    require(start->isEnabled(), "Cancelled candidates must be retryable");
    start->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch complete."); }, 900000),
        "The retried batch did not finish");
    for (int row = initial_rows; row < expected_rows; ++row)
      require(table->item(row, 5)->text() == "Ready", "A cancelled scan's candidates must solve on the retry");
    require(
        log_reader.since(batch_began).count("HSTREAM_PLAYER_FRAME_SCAN observations=") == 1 && reports().size() == 1,
        "The retried batch must scan once and keep that scan's report");
    require(
        wait_until([&] { return released(true); }, 60000), "The retried batch left a process owner or a claimed game");
    require(read(game + "/_hockeymon/config.yaml") == original_config, "The retried batch changed source config");
    std::cout << "Scanned once and solved both Players candidates on the retry" << std::endl;
    answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
    require(wait_until([&] { return !dialog.isVisible(); }, 10000), "Keeping the retried results did not close");
    return;
  }
  if (cancel_solve) {
    // Stop the batch while the first candidate's runner holds its private game and the GPU, then
    // start the batch again: a cancelled solve leaves nothing claimed and nothing that blocks a
    // retry.
    auto* cancel = widget<QPushButton>(dialog, "cancelStitchExperimentsButton");
    require(
        wait_until(
            [&] {
              return cancel->isEnabled() && table->item(initial_rows, 5)->text() == "Calibrating…" &&
                  log->toPlainText().contains("HSTREAM_CALIBRATION stage=features status=started");
            },
            900000),
        "The first solve never began");
    cancel->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch cancelled."); }, 120000),
        "Cancellation did not stop the runner");
    const auto released = [&](bool processes) { return experiment_games_released(game, processes); };
    const auto unowned = [&] { return released(true); };
    // A runner that is still alive three seconds after the interrupt is killed. Where the dialog
    // cannot then confirm that its whole process group stopped, it keeps the candidate's workspace
    // and says so in the row, instead of marking the candidate cancelled. That outcome passes only
    // for a caller that said it expects it.
    const QString first = table->item(initial_rows, 5)->text();
    const bool retained = first.startsWith("Process group still active");
    require(table->item(initial_rows + 1, 5)->text() == "Cancelled", "A cancelled batch must cancel its queued row");
    if (retained) {
      require(
          accept_retained_cancel,
          "The first runner outlived the dialog's stop and was killed, and its workspace is retained. "
          "--gpu-cancel-accept-retained accepts that outcome");
      require(
          wait_until([&] { return released(false); }, 60000),
          "A solve that was killed left its private game or the selected game claimed");
      require(read(game + "/_hockeymon/config.yaml") == original_config, "Cancellation changed source config");
      std::cout << "The first runner outlived the dialog's stop and was killed; its workspace is retained "
                   "and no game stays claimed"
                << std::endl;
      return;
    }
    require(first == "Cancelled", "A cancelled batch must cancel the candidate that was solving");
    // The row reads Cancelled for a killed runner too; the dialog's line for the candidate says how
    // this one ended.
    const auto ending = cancelled_runner(log->toPlainText());
    const std::string killed = "The first runner did not end by the interrupt: the dialog says \"" +
        ending.line.toStdString() + "\", where this build's runner leaves \"Candidate N: Cancelled; Runner exited " +
        kInterruptedRunnerStatus +
        "\" when it does. --gpu-cancel-accept-retained accepts a runner the dialog had to kill";
    require(ending.by_interrupt || accept_retained_cancel, killed.c_str());
    require(wait_until(unowned, 60000), "A cancelled solve left a process owner or a claimed game");
    require(read(game + "/_hockeymon/config.yaml") == original_config, "Cancellation changed source config");
    std::cout << "Cancelled the first solve (" << ending.line.toStdString() << "); "
              << (ending.by_interrupt ? "the runner ended by the interrupt" : "the runner did not end by the interrupt")
              << "; no process owner and no claim remain" << std::endl;
    require(start->isEnabled(), "Cancelled candidates must be retryable");
    start->click();
    require(
        wait_until([&] { return status->text().startsWith("Batch complete."); }, 900000),
        "The retried batch did not finish");
    require(
        table->item(initial_rows, 5)->text() == "Ready" && table->item(initial_rows + 1, 5)->text() == "Ready",
        "Cancelled candidates must solve when the batch starts again");
    require(wait_until(unowned, 60000), "The retried batch left a process owner or a claimed game");
    require(read(game + "/_hockeymon/config.yaml") == original_config, "The retried batch changed source config");
    std::cout << "Solved both cancelled candidates on the retry" << std::endl;
    answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
    require(wait_until([&] { return !dialog.isVisible(); }, 10000), "Keeping the retried results did not close");
    return;
  }
  QImage busy_panorama;
  if (browse) {
    require(
        wait_until(
            [&] {
              return (table->item(initial_rows, 5)->text() == "Ready" &&
                      table->item(initial_rows + 1, 5)->text() == "Calibrating…") ||
                  status->text().startsWith("Batch complete.");
            },
            900000) &&
            !status->text().startsWith("Batch complete."),
        "No finished candidate during the second solve");
    busy_panorama = inspect_finished_candidate(dialog, initial_rows, false);
  }
  require(
      wait_until([&] { return status->text().startsWith("Batch complete."); }, gpu ? 900000 : 10000),
      "Batch did not finish");
  require(read(game + "/_hockeymon/config.yaml") == original_config, "Calibration changed source config");
  if (browse) {
    require(table->item(initial_rows + 1, 5)->text() == "Ready", "Second solve failed");
    require(
        inspect_finished_candidate(dialog, initial_rows, true) == busy_panorama, "Selected panorama changed at idle");
    answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
    require(wait_until([&] { return !dialog.isVisible(); }, 1000), "Keeping results did not close the dialog");
    return;
  }
  if (preview_recovery) {
    const auto store = OpenStitchingExperimentStore(game.toStdString());
    require(store.ok(), "Cannot read the preview workspace");
    auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
    auto* stop = widget<QPushButton>(dialog, "stopStitchExperimentPreviewButton");
    auto* loop = widget<QCheckBox>(dialog, "stitchExperimentLoop");
    widget<QTimeEdit>(dialog, "stitchExperimentPreviewStart")->setTime(QTime(0, 0, 5));
    const auto token = [&](int row) -> std::string {
      const auto current = LoadStitchingExperimentStore(*store);
      if (!current.ok())
        return {};
      std::string owner;
      const int points = table->item(row, 1)->text().toInt();
      for (const auto& candidate : current->experiments) {
        if (candidate.process_session_id == 0 && candidate.process_token.empty())
          continue;
        if (!owner.empty() || candidate.workspace.settings.control_points != points ||
            candidate.process_session_id <= 0 || candidate.process_token.empty())
          return {};
        owner = candidate.process_token;
      }
      return owner;
    };
    for (int pass = 0; pass < 2; ++pass) {
      const int row = initial_rows + pass;
      require(table->item(row, 5)->text() == "Ready", "Missing completed candidate");
      table->selectRow(row);
      loop->setChecked(pass == 1);
      widget<QSpinBox>(dialog, "stitchExperimentPreviewDuration")->setValue(pass ? 5 : 25);
      const auto offset = log->toPlainText().size();
      require(play->isEnabled(), "Cannot start the next preview");
      play->click();
      require(
          wait_until([&] { return stop->isEnabled() && preview_presented(log_since(log, offset)); }, 120000),
          "No GPU preview presentation");
      const auto first = token(row);
      require(!first.empty(), "Preview lacks a process owner");
      if (pass == 0) {
        table->selectRow(row + 1);
        require(
            table->currentRow() == row + 1 && !play->isEnabled() && token(row) == first,
            "Selection replaced a running preview");
      } else {
        require(
            wait_until(
                [&] {
                  const auto next = token(row);
                  return stop->isEnabled() && !next.empty() && next != first;
                },
                120000),
            "Loop did not restart with a fresh owner");
        // Stop a passage that is playing, as in the first pass. A runner that is still starting
        // takes the command when its command loop begins. The AMD one then ends with frames=0,
        // which is no end record here, and a runner more than three seconds from that loop is
        // killed first.
        const auto restarted_at = log->toPlainText().size();
        require(
            wait_until([&] { return stop->isEnabled() && preview_presented(log_since(log, restarted_at)); }, 120000),
            "The restarted passage presented no picture");
      }
      // Stop asks the runner to end and kills it three seconds later. A runner that took the
      // command lets its outputs finish and prints the record it ends every run with: "App run
      // successful" from the NVIDIA application, HSTREAM_AMD_COMPLETE from the AMD one. A runner
      // that was killed prints neither, and the dialog reads Ready all the same.
      const auto stopped_at = log->toPlainText().size();
      QElapsedTimer stopping;
      stopping.start();
      stop->click();
      require(
          wait_until([&] { return play->isEnabled() && !stop->isEnabled(); }, 60000),
          "Preview did not stop");
      const qint64 stopped_ms = stopping.elapsed();
      require(
          runner_completed(log_since(log, stopped_at)),
          "Stop did not end the preview's runner: it printed no end record of its own after the command");
      require(stopped_ms < 3000, "Stop ended the preview only after the dialog's forced stop");
      const auto saved = LoadStitchingExperimentStore(*store);
      require(
          saved.ok() &&
              std::all_of(saved->experiments.begin(), saved->experiments.end(), [](const auto& candidate) {
                return candidate.process_session_id == 0 && candidate.process_token.empty();
              }),
          "Stop retained a preview owner");
      std::cout << "Stopped " << (pass ? "restarted loop" : "first passage after selection change") << " in "
                << stopped_ms << " ms; the runner printed its end record" << std::endl;
    }
    answer_close_guard(dialog, "stitchExperimentCloseDiscard", true);
    require(wait_until([&] { return !dialog.isVisible(); }, 10000), "Keeping previews did not close the dialog");
    const auto idle = hm::game_operation::Inspect(game.toStdString());
    require(idle.ok() && !idle->has_value(), "Dialog retained game ownership after Close");
    require(read(game + "/_hockeymon/config.yaml") == original_config, "Preview replaced Main");
    return;
  }
  if (gpu) {
    if (player_selection)
      require(
          log_reader.since(0).count("HSTREAM_PLAYER_FRAME_SCAN observations=") == 1,
          "Control-point variants must perform exactly one player scan for their shared frame count");
    widget<QCheckBox>(dialog, "stitchExperimentLoop")->setChecked(false);
    widget<QSpinBox>(dialog, "stitchExperimentPreviewDuration")->setValue(5);
    auto* play = widget<QPushButton>(dialog, "previewStitchExperimentButton");
    for (int row = initial_rows; row < expected_rows; ++row) {
      if (table->item(row, 5)->text() != "Ready")
        throw std::runtime_error(
            QString("Candidate %1 failed: %2").arg(row + 1).arg(table->item(row, 5)->text()).toStdString());
      table->selectRow(row);
      // Permit real-media calibration/scan/promotion checks without opening
      // windows on an operator's active desktop. GPU presentation needs X11.
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_HEADLESS") != 0)
        continue;
      QCoreApplication::processEvents();
      require(play->isEnabled(), "Ready candidate cannot preview");
      const qsizetype passage_began = log_reader.place();
      QElapsedTimer playback;
      playback.start();
      play->click();
      bool captured = false;
      QElapsedTimer first_presented;
      require(
          wait_until(
              [&] {
                // One bounded display capture per passage is test evidence only; the
                // production preview never reads video surfaces back to the CPU.
                if (!captured && preview_presented(log_reader.since(passage_began)) &&
                    QGuiApplication::primaryScreen()) {
                  if (!first_presented.isValid())
                    first_presented.start();
                  if (first_presented.elapsed() >= 200) {
                    auto* video = widget<QWidget>(dialog, "stitchExperimentVideo");
                    const QPoint position = video->mapToGlobal(QPoint(0, 0));
                    captured = QGuiApplication::primaryScreen()
                                   ->grabWindow(0, position.x(), position.y(), video->width(), video->height())
                                   .save(log_path + QString(".candidate-%1.png").arg(row + 1));
                  }
                }
                return play->isEnabled();
              },
              120000),
          "Preview did not finish");
      require(playback.elapsed() >= 4250, "Five-second preview was not clock paced");
      const QString passage_log = log_reader.since(passage_began);
      require(
          !passage_log.contains("HSTREAM_CALIBRATION stage=features status=started") &&
              !passage_log.contains("HSTREAM_CALIBRATION stage=canvas status=started") &&
              !passage_log.contains("Removed "),
          "Preview regenerated the selected calibration");
      require(preview_passage_presented(passage_log), "Preview did not present frames");
    }
    require(read(game + "/_hockeymon/config.yaml") == original_config, "Preview changed source config");
    require(
        QDir(game).entryList(QDir::Files) == original_files, "Experiments published source artifacts before selection");
    if (player_selection) {
      auto* inspect = widget<QPushButton>(dialog, "inspectStitchExperimentFramesButton");
      QString first_player_identity;
      for (int row = initial_rows; row < expected_rows; ++row) {
        table->selectRow(row);
        require(inspect->isEnabled(), "Frame inspection must be available for the highlighted baseline or Players row");
        bool inspected = false;
        QString inspected_identity;
        QTimer::singleShot(0, &dialog, [&] {
          auto* viewer = dialog.findChild<QDialog*>("stitchExperimentFrameInspector");
          if (!viewer)
            return;
          auto* frames = viewer->findChild<QTableWidget*>("stitchExperimentSelectedFrames");
          auto* identity = viewer->findChild<QPlainTextEdit*>("stitchExperimentSelectedFrameIdentity");
          auto* left =
              static_cast<CalibrationFrameView*>(viewer->findChild<QGraphicsView*>("stitchExperimentSelectedLeft"));
          auto* right =
              static_cast<CalibrationFrameView*>(viewer->findChild<QGraphicsView*>("stitchExperimentSelectedRight"));
          if (frames && frames->rowCount() == 2)
            frames->selectRow(1);
          const auto thumbnail_has_tones = [](const CalibrationFrameView* label) {
            if (!label)
              return false;
            const QPixmap pixmap = label->pixmap();
            if (pixmap.isNull())
              return false;
            const QImage sample = pixmap.scaled(64, 36).toImage();
            size_t midtones = 0;
            for (int y = 0; y < sample.height(); ++y) {
              for (int x = 0; x < sample.width(); ++x) {
                const int gray = qGray(sample.pixel(x, y));
                midtones += gray >= 16 && gray <= 239;
              }
            }
            // This real hockey fixture has gray ice and players. A 16-bit still
            // written directly to JPEG clips almost every pixel to white/cyan.
            return midtones * 10 >= static_cast<size_t>(sample.width() * sample.height());
          };
          inspected_identity = identity ? identity->toPlainText() : QString();
          inspected = frames && frames->rowCount() == 2 && identity && thumbnail_has_tones(left) &&
              thumbnail_has_tones(right) &&
              (row == initial_rows ? inspected_identity.contains("Source time:") &&
                       !inspected_identity.contains("Selection fingerprint:")
                                   : inspected_identity.contains("Source PTS:") &&
                       inspected_identity.contains("Selection fingerprint:"));
          if (!log_path.isEmpty())
            viewer->grab().save(log_path + QString(".candidate-%1-frames.png").arg(row + 1));
          viewer->accept();
        });
        inspect->click();
        require(
            inspected, "Frame inspection must show exact identities and both thumbnails with preserved image tones");
        if (row == initial_rows + 1)
          first_player_identity = inspected_identity;
        else if (row > initial_rows + 1)
          require(
              inspected_identity == first_player_identity,
              "Both Players solves must use identical physical pairs and selection fingerprint");
      }
    }
    auto* apply = widget<QPushButton>(dialog, "applyStitchExperimentButton");
    require(apply->isEnabled(), "Ready candidate cannot be selected");
    // A row is named for its sequence number, which is how the saved history knows it.
    const int promoted_sequence = table->item(table->currentRow(), 0)->text().section(' ', -1).toInt();
    QElapsedTimer promotion;
    promotion.start();
    answer_close_guard(dialog, "stitchExperimentCloseUse", true);
    // Promotion copies and identifies the candidate's generation and, for a player selection, the
    // selected stills it retained: several hundred megabytes, and more than a minute where the game
    // is on a network file system and the host is slow.
    require(wait_until([&] { return selected || apply->isEnabled(); }, 300000), "Candidate promotion timed out");
    std::cout << "Promotion took " << promotion.elapsed() << " ms" << std::endl;
    if (!selected)
      throw std::runtime_error("Candidate promotion failed: " + status->text().toStdString());
    require(read(game + "/_hockeymon/config.yaml") != original_config, "Explicit selection did not publish config");
    require(
        wait_until([&] { return !dialog.isVisible(); }, 1000) && dialog.result() == QDialog::Accepted,
        "Successful publication must close the dialog and accept the selection");
    {
      // Promotion gives the selected candidate's generation a new identity in the game. Every
      // other artifact the game now holds is that candidate's file, byte for byte.
      const auto store = OpenStitchingExperimentStore(game.toStdString());
      require(store.ok(), "Cannot open the promoted history");
      const auto history = LoadStitchingExperimentStore(*store);
      require(history.ok(), "Cannot read the promoted history");
      // A history appends: the newest row of that number is this batch's.
      const auto source =
          std::find_if(history->experiments.rbegin(), history->experiments.rend(), [&](const auto& candidate) {
            return candidate.sequence == promoted_sequence && candidate.state == "complete";
          });
      require(source != history->experiments.rend(), "The promoted row is not in the saved history");
      const QString candidate_state = QString::fromStdString(
          (ResolvedStitchingExperimentWorkspace(*source).game_directory / "_hockeymon").string());
      int compared = 0;
      for (const std::string& artifact : hm::stitching::stitch_artifact_names()) {
        if (artifact == hm::stitching::kStitchGenerationArtifact)
          continue;
        const QString name = QString::fromStdString(artifact);
        const bool published = QFile::exists(game + "/_hockeymon/" + name);
        if (published != QFile::exists(candidate_state + "/" + name) ||
            (published && read(game + "/_hockeymon/" + name) != read(candidate_state + "/" + name)))
          throw std::runtime_error("Promotion published another " + artifact + " than the selected candidate's");
        compared += published;
      }
      require(compared > 0, "Promotion published no stitching artifact");
      std::cout << "Promotion published " << compared << " artifacts, each the selected candidate's own" << std::endl;
    }
    const QByteArray promoted_provenance = read(game + "/_hockeymon/stitching_canvas_provenance");
    QProcess program;
    QProcessEnvironment program_environment = QProcessEnvironment::systemEnvironment();
    program_environment.insert("HM_GAME_DIR", QFileInfo(game).absolutePath());
    program_environment.insert("HSTREAM_UI_PARENT_PID", QString::number(QCoreApplication::applicationPid()));
    program.setProcessEnvironment(program_environment);
    program.setWorkingDirectory(repo);
    program.setProcessChannelMode(QProcess::MergedChannels);
    QString program_output;
    QObject::connect(&program, &QProcess::readyReadStandardOutput, &program, [&] {
      const QString chunk = QString::fromLocal8Bit(program.readAllStandardOutput());
      program_output += chunk;
      log->appendPlainText(chunk);
    });
    program.start(
        runner,
        {"-g",
         QFileInfo(game).fileName(),
         "--enable-sources=URI-MULTIPLE",
         "--enable-sinks=FAKE",
         "-c",
         repo + "/configs/ds_hockey_app_config.yaml",
         "--start-time=" + qEnvironmentVariable("HSTREAM_TEST_PLAYBACK_START", "00:00:00"),
         "--stitch-frame-time=" + anchor,
         "--options=pipeline.hmaudio.enable=0,pipeline.hmplaycropper.show-scoreboard=0",
         "-t=5"});
    require(
        wait_until([&] { return program.state() == QProcess::NotRunning; }, 180000), "Main Program startup timed out");
    program_output += QString::fromLocal8Bit(program.readAllStandardOutput());
    require(
        program.exitStatus() == QProcess::NormalExit && program.exitCode() == 0 && runner_completed(program_output) &&
            QRegularExpression("\\bfps(?:_avg)?=[1-9][0-9]*(?:\\.[0-9]+)?").match(program_output).hasMatch(),
        "Main Program must process video after promotion");
    require(
        !program_output.contains("stage=features status=started") &&
            !program_output.contains("captured stitching calibration frame pair") &&
            read(game + "/_hockeymon/stitching_canvas_provenance") == promoted_provenance,
        "Main Program must reuse the promoted calibration without selecting or solving new frames");
    if (player_selection) {
      using namespace hm::stitching;
      const YAML::Node promoted = YAML::Load(read(game + "/_hockeymon/config.yaml").toStdString());
      auto plan = ParsePlayerFrameSelectionPlan(promoted["stitching"]["calibration_frame_selection"]);
      require(
          plan.ok() &&
              promoted["stitching"]["calibration_frame_inputs_fingerprint"].as<std::string>("") == plan->fingerprint,
          "Promotion must publish the full-input marker with the exact selected plan");
      auto inputs = LoadPlayerFrameInputs(game.toStdString(), *plan);
      require(inputs.ok() && inputs->has_value(), "Promotion must retain every full-resolution selected PNG");
      const auto digests = [](const PlayerFrameInputSet& bundle) {
        std::vector<QByteArray> result;
        for (const auto& pair : bundle.images)
          for (const auto& path : pair)
            result.push_back(
                QCryptographicHash::hash(read(QString::fromStdString(path.string())), QCryptographicHash::Sha256));
        return result;
      };
      const auto selected_digests = digests(**inputs);
      StitchingExperimentDialog reopened(
          game,
          runner,
          repo,
          repo + "/configs/ds_hockey_app_config.yaml",
          experiment_environment,
          250,
          static_cast<int>(plan->selected.size()),
          anchor);
      reopened.show();
      auto* history = widget<QTableWidget>(reopened, "stitchExperimentCandidates");
      auto* reopened_log = widget<QPlainTextEdit>(reopened, "stitchExperimentLog");
      SaveLog reopened_save{reopened_log, log_path.isEmpty() ? QString() : log_path + ".reopen.log"};
      require(
          history->rowCount() >= expected_rows && history->item(0, 0)->text() == "Main calibration",
          "Reopened GPU dialog must show Main and all retained experiment rows");
      history->selectRow(0);
      bool main_inspected = false;
      QTimer::singleShot(0, &reopened, [&]() {
        if (auto* viewer = reopened.findChild<QDialog*>("stitchExperimentFrameInspector")) {
          auto* frames = viewer->findChild<QTableWidget*>("stitchExperimentSelectedFrames");
          auto* identity = viewer->findChild<QPlainTextEdit*>("stitchExperimentSelectedFrameIdentity");
          main_inspected = frames && frames->rowCount() == static_cast<int>(plan->selected.size()) && identity &&
              identity->toPlainText().contains(QString::fromStdString(plan->fingerprint));
          viewer->accept();
        }
      });
      widget<QPushButton>(reopened, "inspectStitchExperimentFramesButton")->click();
      require(
          main_inspected && reopened_log->toPlainText().isEmpty(),
          "Reopened Main inspection must not run any pipeline");
      const int before_add = history->rowCount();
      add_options(reopened);
      require(history->rowCount() == before_add + 1, "A reopened same-count variant must queue only one solve");
      const int log_offset = reopened_log->toPlainText().size();
      widget<QPushButton>(reopened, "startStitchExperimentBatchButton")->click();
      require(
          wait_until(
              [&] { return widget<QLabel>(reopened, "stitchExperimentStatus")->text().startsWith("Batch complete."); },
              600000),
          "Reopened GPU solve did not finish");
      require(
          history->item(before_add, 5)->text() == "Ready",
          "Retained full-resolution inputs must support another solve");
      const QString added_log = reopened_log->toPlainText().mid(log_offset);
      require(
          added_log.contains("retained calibration frame pairs") && added_log.contains("without recapture") &&
              !added_log.contains("captured stitching calibration frame pair") &&
              !added_log.contains("HSTREAM_PLAYER_SCAN"),
          "Reopened CP variant must reuse retained PNGs without baseline, scan or selected-frame extraction");
      const auto opened = OpenStitchingExperimentStore(game.toStdString());
      require(opened.ok(), "Reopened experiment catalog is unavailable");
      const auto catalog = LoadStitchingExperimentStore(*opened);
      require(catalog.ok(), "Reopened experiment catalog cannot be read");
      const auto last =
          std::find_if(catalog->experiments.rbegin(), catalog->experiments.rend(), [](const auto& candidate) {
            return candidate.workspace.settings.control_points == 250;
          });
      require(
          last != catalog->experiments.rend() && last->selection_fingerprint == plan->fingerprint,
          "New solve must retain the exact promoted fingerprint");
      const auto reused = LoadPlayerFrameInputs(last->workspace.game_directory, *plan);
      require(
          reused.ok() && reused->has_value() && digests(**reused) == selected_digests,
          "Every reused full-resolution PNG must match its promoted content digest");
      require(
          read(game + "/_hockeymon/stitching_canvas_provenance") == promoted_provenance,
          "A retained-frame experiment must leave the promoted main geometry unchanged");
      history->selectRow(before_add);
      answer_close_guard(reopened, "stitchExperimentCloseDiscard", true);
      require(wait_until([&] { return !reopened.isVisible(); }, 1000), "Keeping reopened GPU results did not close");
    }
  } else {
    require(
        table->item(0, 5)->text() == "Runner exited 1" && table->item(1, 5)->text() == "Runner exited 1",
        "Failed candidate must not prevent the next queued run");
    dialog.reject();
    require(
        wait_until([&] { return !dialog.isVisible(); }, 1000),
        "Completed dialog must close without a forced-stop delay");
  }
}

} // namespace

int main(int argc, char** argv) {
#ifdef Q_OS_LINUX
  if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--owned-preview-child") {
    try {
      return owned_preview_child(QString::fromLocal8Bit(argv[2]));
    } catch (const std::exception& error) {
      std::cerr << "Preview admission fixture: " << error.what() << '\n';
      return 2;
    }
  }
  if (argc == 4 && QString::fromLocal8Bit(argv[1]) == "--preview-cleanup-child") {
    // Model a descendant whose ownership cannot be inspected until cleanup
    // finishes. A separate process keeps this permission change out of Qt.
    if (::prctl(PR_SET_DUMPABLE, 0) != 0)
      return 2;
    // The process guard retires what a finished runner leaves with SIGTERM.
    // Outlive that, so that only the release below ends this process.
    std::signal(SIGTERM, SIG_IGN);
    write(QString::fromLocal8Bit(argv[2]), "ready");
    for (int attempt = 0; attempt < 3000 && ::access(argv[3], F_OK) != 0; ++attempt)
      ::usleep(10000);
    ::prctl(PR_SET_DUMPABLE, 1);
    return 0;
  }
#endif
  if (argc == 3 && QString::fromLocal8Bit(argv[1]) == "--publish-fixture-rink-mask")
    return publish_fixture_rink_mask(QString::fromLocal8Bit(argv[2]));
  QApplication application(argc, argv);
  install_button_icon_style();
  try {
    if (argc == 3 && QString(argv[1]) == "--open-only") {
      const QString game = QString::fromLocal8Bit(argv[2]);
      StitchingExperimentDialog dialog(
          game,
          "/bin/false",
          game,
          game + "/_hockeymon/config.yaml",
          QProcessEnvironment::systemEnvironment(),
          100,
          1,
          "00:00:00");
      dialog.show();
      QCoreApplication::processEvents();
      require(dialog.isVisible(), "Experiment dialog must open");
      const auto screenshot = qEnvironmentVariable("HSTREAM_EXPERIMENT_SCREENSHOT");
      if (!screenshot.isEmpty())
        require(dialog.grab().save(screenshot), "Could not capture experiment dialog");
      std::cout << "Stitching experiment open check passed\n";
      return 0;
    }
    // Real mode requires a disposable game copy: explicit selection changes it.
    if (argc == 4 && QString(argv[1]) == "--gpu-late-selection") {
      const QString repo = QString::fromLocal8Bit(argv[3]);
      QTemporaryDir experiment_cache;
      require(experiment_cache.isValid(), "Cannot create isolated experiment output for test");
      auto environment = QProcessEnvironment::systemEnvironment();
      environment.insert("HM_OUTPUT_WORK_DIR", experiment_cache.path());
      exercise_selection_after_saved_changes(
          QString::fromLocal8Bit(argv[2]),
          repo + "/bazel-bin/src/apps/hstream-cli/hstream-cli",
          repo,
          repo + "/configs/ds_hockey_app_config.yaml",
          environment,
          900000);
      std::cout << "Stitching selection after saved changes passed\n";
      return 0;
    }
    if (argc == 5 &&
        (QString(argv[1]) == "--gpu-smoke" || QString(argv[1]) == "--gpu-player-smoke" ||
         QString(argv[1]) == "--gpu-browse" || QString(argv[1]) == "--gpu-preview-recovery" ||
         QString(argv[1]) == "--gpu-cancel" || QString(argv[1]) == "--gpu-cancel-accept-retained" ||
         QString(argv[1]) == "--gpu-player-cancel" || QString(argv[1]) == "--gpu-player-cancel-accept-retained")) {
      const QString repo = QString::fromLocal8Bit(argv[3]);
      exercise(
          QString::fromLocal8Bit(argv[2]),
          repo + "/bazel-bin/src/apps/hstream-cli/hstream-cli",
          repo,
          true,
          QString::fromLocal8Bit(argv[4]),
          QString(argv[1]).startsWith("--gpu-player-"),
          QString(argv[1]) == "--gpu-browse",
          QString(argv[1]) == "--gpu-preview-recovery",
          QString(argv[1]).startsWith("--gpu-cancel"),
          QString(argv[1]).endsWith("-accept-retained"),
          QString(argv[1]).startsWith("--gpu-player-cancel"));
    } else {
      QTemporaryDir fixture;
      require(fixture.isValid(), "Cannot create test workspace");
      // Direct runs must be as isolated as Bazel: real user defaults can enable
      // a controller that the temporary fixture does not provide.
      qputenv("HOME", fixture.path().toLocal8Bit());
      qputenv("HM_GAME_DIR", fixture.path().toLocal8Bit());
      const auto make_game = [&](const char* name) {
        const QString game = fixture.path() + "/" + name;
        require(QDir().mkpath(game), "Cannot create fixture game");
        write(game + "/_hockeymon/config.yaml", "game:\n  videos:\n    left: [left.mp4]\n    right: [right.mp4]\n");
        write(game + "/left.mp4", "left");
        write(game + "/right.mp4", "right");
        return game;
      };
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_REFERENCE_DEFAULTS_ONLY") != 0) {
        exercise_reference_defaults(make_game("reference-defaults"), fixture.path());
        std::cout << "Stitching reference defaults passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_PREVIEW_OWNERSHIP_ONLY") != 0) {
        exercise_completed_workflow_preview(make_game("workflow-preview"), fixture.path());
        std::cout << "Stitching workflow preview admission and promotion checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_LATE_SELECTION_ONLY") != 0) {
        exercise_selection_after_saved_changes(make_game("late-selection"), fixture.path());
        std::cout << "Stitching selection after saved changes passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_LAYOUT_ONLY") != 0) {
        QMainWindow main_window;
        main_window.setWindowTitle("Stitching experiment test owner");
        main_window.resize(800, 600);
        main_window.show();
        StitchingExperimentDialog dialog(
            make_game("layout"),
            "/bin/false",
            fixture.path(),
            fixture.path() + "/_hockeymon/config.yaml",
            QProcessEnvironment::systemEnvironment(),
            100,
            1,
            "00:00:00",
            &main_window);
        dialog.setWindowModality(Qt::WindowModal);
        dialog.show();
        dialog.raise();
        QCoreApplication::processEvents();
        exercise_layout(dialog);
        std::cout << "Stitching experiment layout checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_SHARED_QUEUE_ONLY") != 0) {
        exercise_shared_queue_capacity(make_game("queue-capacity"), fixture.path());
        std::cout << "Stitching shared queue availability checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_BLEND_ONLY") != 0) {
        exercise_preview_and_promotion_failure(make_game("promotion"), fixture.path());
        exercise_completed_workflow_preview(make_game("workflow-preview"), fixture.path());
        exercise_blend_preview(make_game("blend-preview"), fixture.path());
        exercise_line_command_stop(make_game("line-command-stop"), fixture.path());
        exercise_starting_runner_stop(make_game("starting-runner-stop"), fixture.path());
        exercise_runner_records();
        std::cout << "Stitching experiment blend checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_SCAN_LAUNCH_ONLY") != 0) {
        exercise_player_scan_launch(make_game("scan-launch"), fixture.path());
        exercise_log_reader();
        std::cout << "Stitching player scan launch checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_WORKFLOW_SELECTION_ONLY") != 0) {
        exercise_workflow_frame_selection(make_game("workflow-selection"), fixture.path());
        std::cout << "Stitching workflow saved-frame status checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_BATCH_RESTART_ONLY") != 0) {
        exercise_player_queue(make_game("queue"), fixture.path());
        exercise_restart_remaining_failures(make_game("restart"), fixture.path());
        exercise_frozen_selection_recovery(make_game("scan"), fixture.path(), "scan");
        exercise_frozen_selection_recovery(make_game("failed"), fixture.path(), "failed");
        exercise_baseline_retry(make_game("mixed-unchanged"), fixture.path(), "unchanged");
        exercise_baseline_retry(make_game("mixed-reference"), fixture.path(), "reference");
        exercise_baseline_retry(make_game("mixed-source"), fixture.path(), "source");
        std::cout << "Stitching batch restart and retained frame checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_BATCH_BROWSE_ONLY") != 0) {
        exercise_inspection_during_batch(make_game("batch-browse"), fixture.path());
        std::cout << "Stitching batch browsing checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_SOURCE_CHANGE_ONLY") != 0) {
        exercise_queued_source_change(make_game("queued-source-change"), fixture.path(), false);
        exercise_queued_source_change(make_game("queued-source-copy-race"), fixture.path(), true);
        std::cout << "Stitching experiment source-change checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_IMPORTED_RECORDINGS_ONLY") != 0) {
        exercise_imported_recordings(fixture.path());
        std::cout << "Stitching imported-recording checks passed\n";
        return 0;
      }
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_MOVED_HISTORY_ONLY") != 0) {
        exercise_moved_history(make_game("moved-history"), fixture.path());
        exercise_moved_history_with_main(make_game("moved-main-history"), fixture.path());
        std::cout << "Stitching renamed-game history checks passed\n";
        return 0;
      }
      exercise_match_selection_queue(make_game("match-selection"), fixture.path());
      if (qEnvironmentVariableIntValue("HSTREAM_TEST_MATCH_SELECTION_ONLY") != 0)
        return 0;
      exercise_frame_navigation(fixture.path());
      exercise_resolution_queue(make_game("resolutions"), fixture.path());
      exercise_reference_defaults(make_game("reference-defaults"), fixture.path());
      exercise_filtering_queue(make_game("filtering"), fixture.path());
      exercise_matcher_queue(make_game("matchers"), fixture.path());
      exercise_input_lens_queue(make_game("input-lens"), fixture.path());
      exercise_generated_matcher(make_game("generated-matcher"), fixture.path());
      exercise_player_queue(make_game("queue"), fixture.path());
      exercise_queued_reopen(make_game("queued-reopen"), fixture.path());
      exercise_imported_recordings(fixture.path());
      exercise_moved_history(make_game("moved-history"), fixture.path());
      exercise_moved_history_with_main(make_game("moved-main-history"), fixture.path());
      exercise_restart_remaining_failures(make_game("restart-failures"), fixture.path());
      exercise_baseline_retry(make_game("baseline-reference-retry"), fixture.path(), "reference");
      exercise_baseline_retry(make_game("baseline-source-retry"), fixture.path(), "source");
      exercise_baseline_retry(make_game("baseline-legacy-retry"), fixture.path(), "legacy");
      exercise_baseline_retry(make_game("baseline-unchanged-retry"), fixture.path(), "unchanged");
      exercise_queued_source_change(make_game("queued-source-change"), fixture.path(), false);
      exercise_queued_source_change(make_game("queued-source-copy-race"), fixture.path(), true);
      exercise_preparation_failure(make_game("partial-preparation"), fixture.path());
      exercise_pre_run_cancellation(make_game("pre-run-cancel"), fixture.path());
      exercise_unexpected_pre_run_selection(make_game("unexpected-pre-run-plan"), fixture.path());
      exercise_frozen_selection_recovery(make_game("scan-recovery"), fixture.path(), "scan");
      exercise_frozen_selection_recovery(make_game("failed-recovery"), fixture.path(), "failed");
      exercise_frozen_selection_recovery(make_game("corrupt-recovery"), fixture.path(), "corrupt");
      exercise_frozen_selection_recovery(make_game("malformed-recovery"), fixture.path(), "malformed");
      exercise_frozen_selection_recovery(make_game("unconfirmed-recovery"), fixture.path(), "unconfirmed");
      exercise_actual_workspace_selection(make_game("ordinary-copy-race"), fixture.path(), false);
      exercise_actual_workspace_selection(make_game("group-copy-race"), fixture.path(), true);
      exercise_known_selection_copy_race(make_game("known-selection-copy-race"), fixture.path());
      exercise_failed_ordinary_selection_recovery(make_game("ordinary-failed-recovery"), fixture.path());
      exercise_failed_ordinary_selection_recovery(make_game("remove-recovered-failure"), fixture.path(), true);
      exercise_saved_selection(make_game("saved"), fixture.path());
      exercise_match_save_retry(make_game("match-save-retry"), fixture.path());
      exercise_preview_and_promotion_failure(make_game("promotion"), fixture.path());
      exercise_completed_workflow_preview(make_game("workflow-preview"), fixture.path());
      exercise_selection_after_saved_changes(make_game("late-selection"), fixture.path());
      exercise_workflow_frame_selection(make_game("workflow-selection"), fixture.path());
      exercise_blend_preview(make_game("blend-preview"), fixture.path());
      exercise_line_command_stop(make_game("line-command-stop"), fixture.path());
      exercise_starting_runner_stop(make_game("starting-runner-stop"), fixture.path());
      exercise_runner_records();
      exercise_player_scan_launch(make_game("scan-launch"), fixture.path());
      exercise_log_reader();
      exercise_completed_dependency_removal(make_game("completed-dependencies"), fixture.path());
      exercise_shared_queue_capacity(make_game("queue-capacity"), fixture.path());
      exercise_stale_completed_removal(make_game("stale-completed"), fixture.path());
      exercise_inspection_during_batch(make_game("batch-browse"), fixture.path());
      exercise_player_cancellation(make_game("cancel"), fixture.path());
      exercise(make_game("ordinary"), "/bin/false", fixture.path(), false, {});
    }
    std::cout << "Stitching experiment workflow passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "FAIL: " << error.what() << '\n';
    return 1;
  }
}
